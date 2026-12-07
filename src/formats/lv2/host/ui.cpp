/**
 * @file ui.cpp
 * @brief The LV2 UI: found in the bundle, loaded, embedded and idled
 */
#include "ui.hpp"
#include "features.hpp"
#include "formats/lv2/bundle/manifest.hpp"
#include <algorithm>
#include "minihost/gui/editor.hpp"
#include "minihost/gui/gui.hpp"
#include "minihost/host.hpp"
#include <cstring>

namespace rv::lv2 {

using namespace abi;

namespace {

/// The toolkit class of the UIs the minihost embeds on this OS
#if defined(__APPLE__)
constexpr const char* kUiClass = "CocoaUI";
#elif defined(_WIN32)
constexpr const char* kUiClass = "WindowsUI";
#else
constexpr const char* kUiClass = "X11UI";
#endif

constexpr uint32_t kInvalidPortIndex = UINT32_MAX;

size_t words(size_t bytes) { return (bytes + 7) / 8; }

} // namespace

// A record: a word of the port index (low) and the size (high), then the atom
// padded to 8 bytes
bool AtomQueue::push(uint32_t index, const void* atom, uint32_t size) {
	const size_t n = 1 + words(size);

	std::lock_guard<std::mutex> lock(mutex_);
	if ((records_.size() + n) * 8 > capacity_) return false;

	const size_t at = records_.size();
	records_.resize(at + n, 0);
	records_[at] = uint64_t(index) | uint64_t(size) << 32;
	std::memcpy(&records_[at + 1], atom, size);
	return true;
}

void AtomQueue::take(std::vector<uint64_t>* out) {
	out->clear();
	std::lock_guard<std::mutex> lock(mutex_);
	out->swap(records_);
}

Ui::Ui(Features& features, WriteFn on_write)
	: features_(features), on_write_(std::move(on_write)) {
	resize_ = { this, &Ui::resize };
	port_map_ = { this, &Ui::port_index };
	touch_ = { this, &Ui::touch };
	data_access_ = { nullptr };
	event_transfer_ = features_.map(kAtomEventTransfer);
	atom_transfer_ = features_.map(kAtomAtomTransfer);
}

Ui::~Ui() { unload(); }

bool Ui::find(const bundle_t& bu, const subject_t& plugin,
	const std::string& bundle_dir, const std::string& prefer) {
	plugin_ = &plugin;
	bundle_dir_ = bundle_dir;

	std::vector<std::string> uis = plugin.uis;
	auto it = std::find(uis.begin(), uis.end(), prefer);
	if (it != uis.end()) std::rotate(uis.begin(), it, it + 1);
	else if (!prefer.empty())
		rv_host_log("UI %s: not a ui:ui of the plugin", prefer.c_str());

	for (const std::string& uri : uis) {
		const subject_t* s = nullptr;
		for (const subject_t& c : bu.subjects)
			if (c.is_ui && c.uri == uri) s = &c;

		if (s == nullptr) {
			rv_host_log("UI %s: not in the manifest, skipped", uri.c_str());
			continue;
		}
		if (s->ui_class != kUiClass) {
			rv_host_log("UI %s: a %s, not embeddable here (%s only)",
				uri.c_str(),
				s->ui_class.empty() ? "UI of no known class"
									: s->ui_class.c_str(),
				kUiClass);
			continue;
		}

		ui_ = s;

		// Its features are in its own Turtle
		subject_t ui = *s;
		read_ui_features(bundle_dir + "manifest.ttl", ui);
		auto has = [&ui](const char* f) {
			const std::string uri = std::string(kUiNs) + f;
			return std::count(ui.required.begin(), ui.required.end(), uri) +
					   std::count(
						   ui.optional.begin(), ui.optional.end(), uri) !=
				   0;
		};
		resizable_ = !has("noUserResize") && !has("fixedSize");

		rv_host_log("UI %s: %s in %s, %s", uri.c_str(), kUiClass,
			s->binary.c_str(),
			resizable_ ? "resizable" : "of a fixed size (by its Turtle)");
		return true;
	}

	if (plugin.uis.empty()) rv_host_log("the plugin has no UI");
	return false;
}

bool Ui::load_binary() {
	if (desc_ != nullptr) return true;

	std::string err;
	const std::string path = bundle_dir_ + ui_->binary;
	if (!lib_.open(path, err)) {
		rv_host_log("UI binary %s: %s", path.c_str(), err.c_str());
		return false;
	}

	auto fn = (LV2UI_DescriptorFunction)lib_.sym("lv2ui_descriptor");
	if (fn == nullptr) {
		rv_host_log("UI binary %s has no lv2ui_descriptor", path.c_str());
		lib_.close();
		return false;
	}

	for (uint32_t i = 0;; i++) {
		const LV2UI_Descriptor* d = fn(i);
		if (d == nullptr) break;
		if (d->URI != nullptr && ui_->uri == d->URI) {
			desc_ = d;
			return true;
		}
	}

	rv_host_log("lv2ui_descriptor() doesn't give %s", ui_->uri.c_str());
	lib_.close();
	return false;
}

bool Ui::open(const host::gui::Parent& parent, const LV2_Descriptor* desc,
	LV2_Handle instance, int* width, int* height) {
	if (ui_ == nullptr || handle_ != nullptr) return false;
	if (!load_binary()) return false;

	// The host's own features, then the UI's
	size_t n = 0;
	for (const char* uri : { kUridMap, kUridUnmap, kLog })
		if (const LV2_Feature* f = features_.find(uri)) feats_[n++] = *f;

	make_options(parent.scale);
	feats_[n++] = { kOptions, options_ };

	data_access_.data_access = desc->extension_data;
	feats_[n++] = { kUiParent, parent.handle };
	feats_[n++] = { kUiResize, &resize_ };
	feats_[n++] = { kUiPortMap, &port_map_ };
	feats_[n++] = { kUiTouch, &touch_ };
	feats_[n++] = { kUiIdleInterface, nullptr };
	feats_[n++] = { kInstanceAccess, instance };
	feats_[n++] = { kDataAccess, &data_access_ };
	for (size_t i = 0; i < n; i++)
		list_[i] = &feats_[i];
	list_[n] = nullptr;

	LV2UI_Widget widget = nullptr;
	parent_ = parent;
	handle_ = desc_->instantiate(desc_, plugin_->uri.c_str(),
		bundle_dir_.c_str(), &Ui::write, this, &widget, list_);
	rv_host_log("UI instantiate -> %p, widget %p", handle_, widget);
	if (handle_ == nullptr) return false;

	idle_ =
		(const LV2UI_Idle_Interface*)desc_->extension_data(kUiIdleInterface);
	show_ =
		(const LV2UI_Show_Interface*)desc_->extension_data(kUiShowInterface);
	rv_host_log("UI extensions: idle %s, show %s", idle_ ? "yes" : "no",
		show_ ? "yes" : "no");

	if (widget == nullptr) {
		rv_host_log("the UI gave no widget to embed");
		close();
		return false;
	}

	host::gui::embed_child(parent, widget, width, height);
	widget_ = widget;
	return true;
}

void Ui::make_options(double scale) {
	constexpr size_t kOwn = 2; // scale and update rate
	size_t n = 0;

	if (const LV2_Feature* f = features_.find(kOptions)) {
		for (auto* o = (const LV2_Options_Option*)f->data;
			o != nullptr && o->key != 0 &&
			n + kOwn + 1 < sizeof options_ / sizeof *options_;
			o++)
			options_[n++] = *o;
	}

	scale_ = float(scale > 0 ? scale : 1);
	const LV2_URID f = features_.map(kAtomFloat);
	options_[n++] = { LV2_OPTIONS_INSTANCE, 0, features_.map(kUiScaleFactor),
		sizeof(float), f, &scale_ };
	options_[n++] = { LV2_OPTIONS_INSTANCE, 0, features_.map(kUiUpdateRate),
		sizeof(float), f, &update_rate_ };
	options_[n] = {};
}

void Ui::set_scale(double scale) {
	if (handle_ == nullptr) return;

	auto* oi =
		(const LV2_Options_Interface*)desc_->extension_data(kOptionsInterface);
	if (oi == nullptr || oi->set == nullptr) {
		rv_host_log("UI: no options interface, the scale (%.2f) applies when "
					"it opens again",
			scale);
		return;
	}

	scale_ = float(scale);
	const LV2_Options_Option o[2] = {
		{ LV2_OPTIONS_INSTANCE, 0, features_.map(kUiScaleFactor), sizeof(float),
			features_.map(kAtomFloat), &scale_ },
		{}
	};
	const uint32_t status = oi->set(handle_, o);
	rv_host_log("UI options.set(scaleFactor %.2f) -> %u", scale, status);
}

bool Ui::resize(int width, int height) {
	if (handle_ == nullptr || widget_ == nullptr) return false;

	host::gui::resize_child(parent_, widget_, width, height);

	// The UI's own ui:resize, the host's way of telling it
	auto* r = (const LV2UI_Resize*)desc_->extension_data(kUiResize);
	if (r != nullptr && r->ui_resize != nullptr &&
		r->ui_resize(handle_, width, height) != 0) {
		rv_host_log("UI ui_resize(%dx%d) failed", width, height);
		return false;
	}
	return true;
}

void Ui::port_event(
	uint32_t index, uint32_t size, uint32_t protocol, const void* buffer) {
	if (handle_ != nullptr && desc_->port_event != nullptr)
		desc_->port_event(handle_, index, size, protocol, buffer);
}

bool Ui::idle() {
	if (handle_ == nullptr || idle_ == nullptr) return true;
	return idle_->idle(handle_) == 0;
}

void Ui::close() {
	if (handle_ == nullptr) return;
	if (desc_->cleanup != nullptr) desc_->cleanup(handle_);
	handle_ = nullptr;
	widget_ = nullptr;
	idle_ = nullptr;
	show_ = nullptr;
	rv_host_log("UI cleanup");
}

void Ui::unload() {
	close();
	desc_ = nullptr;
	lib_.close();
}

void Ui::write(LV2UI_Controller controller, uint32_t port_index,
	uint32_t buffer_size, uint32_t port_protocol, const void* buffer) {
	Ui* ui = (Ui*)controller;
	if (ui->on_write_)
		ui->on_write_(port_index, buffer_size, port_protocol, buffer);
}

int Ui::resize(LV2UI_Feature_Handle, int width, int height) {
	return host::resize_editor_window(width, height) ? 0 : 1;
}

uint32_t Ui::port_index(LV2UI_Feature_Handle handle, const char* symbol) {
	const Ui* ui = (const Ui*)handle;
	if (symbol == nullptr || ui->plugin_ == nullptr) return kInvalidPortIndex;

	for (const port_t& p : ui->plugin_->ports)
		if (p.symbol == symbol) return p.index;
	return kInvalidPortIndex;
}

void Ui::touch(LV2UI_Feature_Handle handle, uint32_t port_index, bool grabbed) {
	const Ui* ui = (const Ui*)handle;
	for (const port_t& p : ui->plugin_->ports) {
		if (p.index != port_index) continue;

		// A gesture on a parameter, as VST3 beginEdit/endEdit
		if (p.kind == port_t::CONTROL && p.dir == port_t::IN) {
			host::report_edit(
				grabbed ? host::Edit::Begin : host::Edit::End, port_index);
			return;
		}
	}
	rv_host_log("UI %s port %u (not a control input)",
		grabbed ? "grabs" : "releases", port_index);
}

} // namespace rv::lv2
