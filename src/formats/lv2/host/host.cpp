/**
 * @file host.cpp
 * @brief LV2 for reverb-minihost: the plugin's lifecycle, its ports and its
 * state (the ABI is in abi.hpp, the features in features.cpp)
 *
 * The binary says little: lv2_descriptor() gives URIs and functions only.
 * Which plugins it holds, their ports and their ranges come from the
 * bundle's Turtle (bundle/manifest.hpp), next to the binary.
 */
#include "formats/host.hpp"
#include "abi.hpp"
#include "features.hpp"
#include "events.hpp"
#include "state.hpp"
#include "ui.hpp"
#include "minihost/gui/editor.hpp"
#include "minihost/gui/gui.hpp"
#include "formats/lv2/bundle/manifest.hpp"
#include "formats/lv2/bundle/uris.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace rv::lv2 {
namespace {

using namespace abi;

/// Samplerate for the initial instantiation, activate()
/// instantiates again when the engine runs otherwise
constexpr double LOAD_RATE = 48000;
constexpr uint32_t LOAD_BLOCK = 4096;
/// Bytes of an atom port's buffer, unless the port asks for more
constexpr uint32_t ATOM_SIZE = 8192;
/// Bytes of atoms waiting for the plugin, and for the UI
constexpr size_t UI_QUEUE_SIZE = 1 << 20;
/// ui:floatProtocol, the write function's protocol 0
constexpr uint32_t FLOAT_PROTOCOL = 0;

size_t last_sep(const std::string& p) { return p.find_last_of("/\\"); }

/// A port and what it is connected to
struct Port {
	const port_t* info = nullptr;
	float value = 0; ///< Control ports, as the plugin reads it
	/// Control inputs: the host's value, on the main thread. value follows
	/// it with the next block when active
	float target = 0;
	float sent = NAN;			  ///< Control ports: the last told the UI
	float* signal = nullptr;	  ///< Audio and CV ports, in a Channels
	std::vector<uint64_t> buffer; ///< Atom and other ports, 8-byte aligned
};

const char* kind_name(port_t::kind_t k) {
	switch (k) {
	case port_t::AUDIO:	  return "audio";
	case port_t::CONTROL: return "control";
	case port_t::CV:	  return "CV";
	case port_t::ATOM:	  return "atom";
	case port_t::EVENT:	  return "event";
	default:			  return "other";
	}
}

/// A control port's range: its minimum and maximum, 0..1 when not given
void range_of(const port_t& p, float* lo, float* hi) {
	*lo = std::isnan(p.min) ? 0.f : p.min;
	*hi = std::isnan(p.max) ? 1.f : p.max;
	if (*hi < *lo) std::swap(*lo, *hi);
}

class Lv2Host final : public host::PluginHost {
public:
	Interface format() const override { return Interface::LV2; }

	bool load(host::SharedLib& lib, const host::LoadOptions& opts) override {

		std::error_code ec;
		const std::filesystem::path abs = std::filesystem::absolute(
			std::filesystem::u8path(opts.binary_path), ec);
		const std::string bin =
			ec ? opts.binary_path : abs.lexically_normal().u8string();
		const size_t sep = last_sep(bin);

		bundle_ = sep == std::string::npos ? "./" : bin.substr(0, sep + 1);
		const std::string file =
			sep == std::string::npos ? bin : bin.substr(sep + 1);

		if (!read_bundle(file)) return false;

		// A UI's binary: its plugin is loaded, and opens this UI
		host::SharedLib* entry = &lib;
		std::vector<const subject_t*> plugins = this_binary();
		if (plugins.empty()) {
			if (!load_ui_plugin(file)) return false;
			entry = &plugin_lib_;
			plugins = this_binary();
		}

		for (size_t i = 0; i < plugins.size(); i++) {
			rv_host_log("  plugin %zu: %s (%s)", i, plugins[i]->name.c_str(),
				plugins[i]->uri.c_str());
		}

		if (opts.class_index < 0 ||
			size_t(opts.class_index) >= plugins.size()) {
			rv_host_log("no plugin #%d", opts.class_index);
			return false;
		}

		plugin_ = plugins[size_t(opts.class_index)];

		// Its ports would stay unconnected, and run() would crash on them
		if (plugin_->ports.empty()) {
			rv_host_log("the Turtle gives %s no ports: not instantiated",
				plugin_->uri.c_str());
			return false;
		}

		host::step("entry");
		if (!find_descriptor(*entry)) return false;

		for (const std::string& f : plugin_->required)
			if (!features_.provides(f))
				rv_host_log("requires %s: not provided", f.c_str());

		// What it implements, before there is an instance
		std::string exts;
		for (const uri_type_t& e : EXTENSIONS) {
			if (desc_->extension_data(e.uri) != nullptr)
				exts += std::string(exts.empty() ? "" : ", ") + e.type;
		}

		rv_host_log("extension_data: %s", exts.empty() ? "none" : exts.c_str());
		state_ =
			(const LV2_State_Interface*)desc_->extension_data(kStateInterface);
		make_ports();
		route_audio();
		events_ = std::make_unique<Events>(features_);
		log_event_ports();

		sequence_ = features_.map(kAtomSequence);
		chunk_ = features_.map(kAtomChunk);
		ui_ = std::make_unique<Ui>(features_,
			[this](uint32_t index, uint32_t size, uint32_t protocol,
				const void* buf) { on_ui_write(index, size, protocol, buf); });
		ui_->find(bundle_info_, *plugin_, bundle_, ui_uri_);

		return instantiate(LOAD_RATE, LOAD_BLOCK);
	}

	void idle() override {
		features_.worker().work();
		if (!ui_ || !ui_->is_open()) return;

		send_to_ui();

		// The UI asked to be closed
		if (!ui_->idle()) {
			rv_host_log("the UI asks to close");
			host::close_editor_window(*this);
		}
	}

	void describe() const override {
		if (plugin_ == nullptr) return;

		size_t n[6][3] = {}; // kind, direction
		for (const Port& p : ports_)
			n[p.info->kind][p.info->dir]++;

		std::string s;
		for (int k = port_t::AUDIO; k <= port_t::EVENT; k++) {
			for (int d = port_t::IN; d <= port_t::OUT; d++) {

				if (n[k][d] != 0) {
					s += (s.empty() ? "" : ", ") + std::to_string(n[k][d]) +
						 " " + kind_name(port_t::kind_t(k)) +
						 (d == port_t::IN ? " in" : " out");
				}
			}
		}

		rv_host_log("LV2 \"%s\" %s: %s", plugin_->name.c_str(),
			plugin_->uri.c_str(), s.empty() ? "no ports" : s.c_str());
	}

	bool activate(const host::ProcessSetup& s) override {
		if (handle_ == nullptr) return false;

		if (s.sample_rate != rate_ || s.block_size > max_block_) {
			rv_host_log("instantiating again at %g Hz, %u frames",
				s.sample_rate, s.block_size);

			// It may hold the instance (instance-access)
			if (ui_open_) {
				rv_host_log("the UI closes with the instance");
				host::close_editor_window(*this);
			}

			// The control values are the host's, the properties carried over
			State st;
			const bool saved =
				state_ != nullptr && st.save(state_, handle_, features_);
			cleanup();
			if (!instantiate(s.sample_rate, std::max(s.block_size, LOAD_BLOCK)))
				return false;
			if (saved) st.restore(state_, handle_, features_);
		}

		// Changes queued while it was inactive, and the host's values
		pending_.take(&changes_);
		for (size_t c : controls_)
			ports_[c].value = ports_[c].target;

		if (desc_->activate != nullptr) desc_->activate(handle_);
		rv_host_log("activate");
		active_ = true;

		return true;
	}

	float process(const host::Block& b) override {
		// load_state() is restoring: this block stays silent
		std::unique_lock<std::mutex> lock(run_mutex_, std::try_to_lock);
		if (!lock.owns_lock()) return 0.f;

		pending_.take(&changes_);
		for (const host::ParamQueue::Change& c : changes_)
			if (Port* p = control_in(c.id)) p->value = float(c.value);

		// The main input, then the sidechain; the other inputs stay silent
		ins_.clear(b.frames);
		ins_.fill(b.main_in, b.frames, 0, n_main_in_);
		ins_.fill(b.side_in, b.frames, n_main_in_, n_main_in_ + n_side_in_);
		outs_.clear(b.frames);
		cv_.clear(b.frames);
		reset_atoms();
		write_ui_atoms();
		write_events(b);

		desc_->run(handle_, b.frames);
		features_.worker().respond();
		if (ui_open_) collect_for_ui();

		copy_main_out(b);
		return outs_.peak(b.frames);
	}

	void deactivate() override {
		if (active_ && desc_->deactivate != nullptr) desc_->deactivate(handle_);
		if (active_) rv_host_log("deactivate");
		active_ = false;
	}

	size_t param_count() const override { return controls_.size(); }

	bool param(size_t index, host::Param* out) const override {
		if (index >= controls_.size()) return false;

		const Port& p = ports_[controls_[index]];
		const port_t& i = *p.info;

		float lo, hi;
		range_of(i, &lo, &hi);

		out->id = i.index;
		out->name = i.name.empty() ? i.symbol : i.name;
		out->stepped = i.has(port_t::INTEGER) || i.has(port_t::TOGGLED) ||
					   i.has(port_t::ENUMERATION);
		out->value = normalize(i, p.target);

		char text[64];
		if (i.has(port_t::TOGGLED))
			std::snprintf(text, sizeof text, "%s", p.target > 0 ? "on" : "off");
		else if (out->stepped)
			std::snprintf(text, sizeof text, "%d", int(std::lround(p.target)));
		else
			std::snprintf(text, sizeof text, "%g", p.target);
		out->text = text;

		return true;
	}

	bool set_param(uint32_t id, double value) override {
		Port* p = control_in(id);
		if (p == nullptr) {
			rv_host_log("port %u is not a control input", id);
			return false;
		}

		set_control(*p, denormalize(*p->info, value));
		if (active_) rv_host_log("queued: applies with the next block");
		return true;
	}

	bool save_state(std::vector<uint8_t>* out) override {
		State st;
		for (size_t c : controls_)
			st.ports.emplace_back(ports_[c].info->symbol, ports_[c].target);

		if (state_ == nullptr)
			rv_host_log("no state:interface: the control values only");
		else if (!st.save(state_, handle_, features_))
			return false;

		st.encode(out);
		rv_host_log("state: %zu control values, %zu properties, %zu bytes",
			st.ports.size(), st.props.size(), out->size());
		return true;
	}

	bool load_state(const std::vector<uint8_t>& data) override {
		State st;
		if (!st.decode(data)) {
			rv_host_log("not an LV2 state saved by the minihost");
			return false;
		}

		// process() skips blocks when restore() runs with run()
		std::lock_guard<std::mutex> lock(run_mutex_);
		for (const auto& [symbol, value] : st.ports) {
			Port* p = control_in(symbol);
			if (p != nullptr) p->value = p->target = value;
			else
				rv_host_log("state: no control input %s", symbol.c_str());
		}

		if (st.props.empty()) return true;
		if (state_ == nullptr) {
			rv_host_log("state: %zu properties, but no state:interface",
				st.props.size());
			return false;
		}
		return st.restore(state_, handle_, features_);
	}

	bool crash() override {
		if (desc_ == nullptr) {
			rv_host_log("no descriptor to call");
			return false;
		}
		rv_host_log("calling extension_data(NULL)");
		desc_->extension_data(nullptr);
		return true;
	}

	bool has_editor() const override { return ui_ && ui_->found(); }

	bool open_editor(
		const host::gui::Parent& parent, int* width, int* height) override {
		if (!ui_ || handle_ == nullptr) return false;

		if (!ui_->open(parent, desc_, handle_, width, height)) return false;

		// Every value is told the new UI, and only what follows the plugin
		// sends from now
		std::vector<uint64_t> stale;
		to_ui_.take(&stale);
		{
			std::lock_guard<std::mutex> lock(outs_mutex_);
			for (size_t k = 0; k < ports_.size(); k++)
				out_values_[k] = ports_[k].value;
		}
		for (Port& p : ports_)
			p.sent = NAN;
		ui_open_ = true;

		send_to_ui();
		return true;
	}

	bool editor_resizable() const override {
		return ui_ && ui_->is_open() && ui_->resizable();
	}

	bool resize_editor(int* width, int* height) override {
		return ui_ && ui_->resize(*width, *height);
	}

	void close_editor() override {
		ui_open_ = false;
		if (ui_) ui_->close();
	}

	bool set_editor_scale(double scale, int*, int*) override {
		if (ui_ && ui_->is_open()) ui_->set_scale(scale);
		return false;
	}

	void unload() override {
		if (ui_) ui_->unload();
		cleanup();
		state_ = nullptr;
		if (lib_desc_ != nullptr && lib_desc_->cleanup != nullptr)
			lib_desc_->cleanup(lib_desc_->handle);
		lib_desc_ = nullptr;
		desc_ = nullptr;
		plugin_lib_.close();
	}

private:
	bool read_bundle(const std::string& file) {
		const std::string manifest = bundle_ + "manifest.ttl";
		const bool ok = read_manifest(manifest, file, {}, bundle_info_);
		for (const std::string& n : bundle_info_.notes)
			rv_host_log("bundle: %s", n.c_str());
		for (const std::string& w : bundle_info_.warnings)
			rv_host_log("bundle: %s", w.c_str());

		if (!ok) {
			rv_host_log("can't read %s: LV2 plugins are described there",
				manifest.c_str());
			return false;
		}
		return true;
	}

	/**
	 * @brief @p file holds no plugin: if it is a UI's binary, reads the
	 * bundle again for the UI's plugin and loads the plugin's binary
	 * (into plugin_lib_). The UI is the one opened (ui_uri_)
	 */
	bool load_ui_plugin(const std::string& file) {
		const subject_t* ui = nullptr;
		for (const subject_t& s : bundle_info_.subjects)
			if (s.ours && s.is_ui && !s.plugin.empty()) ui = &s;

		const subject_t* plugin = nullptr;
		if (ui != nullptr)
			for (const subject_t& s : bundle_info_.subjects)
				if (!s.is_ui && s.uri == ui->plugin) plugin = &s;

		if (plugin == nullptr) {
			rv_host_log("manifest.ttl names no plugin in %s%s", file.c_str(),
				ui != nullptr ? ", and not the plugin of its UI" : "");
			return false;
		}

		ui_uri_ = ui->uri;
		const std::string binary = plugin->binary;
		rv_host_log("%s is the binary of the UI %s: loading its plugin, "
					"%s, from %s",
			file.c_str(), ui_uri_.c_str(), plugin->uri.c_str(), binary.c_str());

		bundle_info_ = {};
		if (!read_bundle(binary)) return false;

		std::string err;
		if (!plugin_lib_.open(bundle_ + binary, err)) {
			rv_host_log("can't load %s: %s", binary.c_str(), err.c_str());
			return false;
		}
		return true;
	}

	/// The plugins the manifest says are in this binary, in its order
	std::vector<const subject_t*> this_binary() const {
		std::vector<const subject_t*> out;
		for (const subject_t& s : bundle_info_.subjects)
			if (s.ours && !s.is_ui) out.push_back(&s);
		return out;
	}

	/// The descriptor of plugin_, from lv2_descriptor or lv2_lib_descriptor
	bool find_descriptor(host::SharedLib& lib) {
		auto fn = (LV2_Descriptor_Function)lib.sym("lv2_descriptor");
		auto lib_fn =
			(LV2_Lib_Descriptor_Function)lib.sym("lv2_lib_descriptor");

		// lv2_lib_descriptor first, as lilv
		if (lib_fn != nullptr) {
			lib_desc_ = lib_fn(bundle_.c_str(),
				features_.get(LOAD_RATE, LOAD_BLOCK, ATOM_SIZE));
			rv_host_log("entry point: lv2_lib_descriptor @ %p -> %p%s",
				(void*)lib_fn, (const void*)lib_desc_,
				fn != nullptr ? " (lv2_descriptor is exported too)" : "");
			if (lib_desc_ != nullptr) fn = nullptr;
			else if (fn != nullptr)
				rv_host_log("entry point: lv2_descriptor @ %p", (void*)fn);
		} else if (fn != nullptr)
			rv_host_log("entry point: lv2_descriptor @ %p", (void*)fn);
		else {
			rv_host_log("neither lv2_descriptor nor lv2_lib_descriptor is "
						"exported");
			return false;
		}

		for (uint32_t i = 0; i < 1024; i++) {
			const LV2_Descriptor* d =
				fn != nullptr ? fn(i)
				: lib_desc_	  ? lib_desc_->get_plugin(lib_desc_->handle, i)
							  : nullptr;
			if (d == nullptr) break;
			if (d->URI == nullptr || plugin_->uri != d->URI) continue;

			desc_ = d;
			rv_host_log("descriptor %u @ %p: instantiate=%p run=%p", i,
				(const void*)d, (void*)d->instantiate, (void*)d->run);
			return true;
		}

		rv_host_log("no descriptor for %s", plugin_->uri.c_str());
		return false;
	}

	void make_ports() {
		for (const port_t& p : plugin_->ports) {
			Port port;
			port.info = &p;

			if (p.kind == port_t::CONTROL) {
				float lo, hi;
				range_of(p, &lo, &hi);
				port.value = std::isnan(p.def) ? lo : p.def;
				if (p.dir == port_t::IN) controls_.push_back(ports_.size());
			}

			port.target = port.value;
			ports_.push_back(std::move(port));
		}
		out_values_.assign(ports_.size(), 0.f);
	}

	/// Creates the instance and connects every port, with buffers for
	/// @p max_block frames
	bool instantiate(double rate, uint32_t max_block) {
		host::step("instantiate");
		const LV2_Feature* const* f = features_.get(rate, max_block, ATOM_SIZE);
		handle_ = desc_->instantiate(desc_, rate, bundle_.c_str(), f);

		rv_host_log(
			"instantiate(%g Hz, \"%s\") -> %p", rate, bundle_.c_str(), handle_);
		if (handle_ == nullptr) return false;

		rate_ = rate;
		max_block_ = max_block;
		connect(max_block);

		auto* w = (const LV2_Worker_Interface*)desc_->extension_data(
			kWorkerInterface);
		features_.worker().attach(handle_, w);

		return true;
	}

	void connect(uint32_t frames) {
		uint32_t n_cv = 0;
		for (const Port& p : ports_)
			if (p.info->kind == port_t::CV) n_cv++;

		ins_.resize(uint32_t(audio_ins_.size()), frames);
		outs_.resize(uint32_t(audio_outs_.size()), frames);
		cv_.resize(n_cv, frames);

		for (size_t k = 0; k < audio_ins_.size(); k++)
			ports_[audio_ins_[k]].signal = ins_.ptrs()[k];
		for (size_t k = 0; k < audio_outs_.size(); k++)
			ports_[audio_outs_[k]].signal = outs_.ptrs()[k];

		uint32_t i_cv = 0;
		for (Port& p : ports_) {
			const port_t& i = *p.info;
			void* data = nullptr;

			switch (i.kind) {

			case port_t::AUDIO: data = p.signal; break;

			case port_t::CV:
				p.signal = cv_.ptrs()[i_cv++];
				data = p.signal;
				break;

			case port_t::CONTROL: data = &p.value; break;

			default:
				if (i.has(port_t::CONNECTION_OPTIONAL) &&
					i.kind != port_t::ATOM)
					break;

				p.buffer.assign((std::max(i.min_size, ATOM_SIZE) + 7) / 8, 0);
				data = p.buffer.data();

				if (i.kind != port_t::ATOM)
					rv_host_log("port %u %s: %s ports are not supported, "
								"given a zeroed buffer",
						i.index, i.symbol.c_str(), kind_name(i.kind));
			}

			desc_->connect_port(handle_, i.index, data);
		}

		reset_atoms();
	}

	void reset_atoms() {
		for (Port& p : ports_) {
			if (p.info->kind != port_t::ATOM || p.buffer.empty()) continue;
			auto* a = (LV2_Atom_Sequence*)p.buffer.data();

			if (p.info->dir == port_t::OUT) {
				a->atom.size = uint32_t(p.buffer.size() * 8 - sizeof(LV2_Atom));
				a->atom.type = chunk_;
			} else
				Sequence::start(a, sequence_);
		}
	}

	/**
	 * @brief Orders the audio ports into channels: the inputs as main,
	 * sidechain, then the rest (silent)
	 */
	void route_audio() {
		std::vector<size_t> main_in, side_in, rest_in, main_out, rest_out;

		for (size_t k = 0; k < ports_.size(); k++) {
			const port_t& i = *ports_[k].info;
			if (i.kind != port_t::AUDIO) continue;

			const bool side = i.has(port_t::SIDE_CHAIN);
			if (i.dir == port_t::IN) {
				const std::string& m = plugin_->main_input;
				(side							? side_in
					: m.empty() || i.group == m ? main_in
												: rest_in)
					.push_back(k);
			} else if (i.dir == port_t::OUT) {
				const std::string& m = plugin_->main_output;
				(!side && (m.empty() || i.group == m) ? main_out : rest_out)
					.push_back(k);
			}
		}

		// A main group without ports
		auto fallback = [this](std::vector<size_t>& main,
							std::vector<size_t>& rest) {
			if (!main.empty()) return;

			for (size_t k : rest)
				if (!ports_[k].info->has(port_t::SIDE_CHAIN)) main.push_back(k);

			rest.erase(std::remove_if(rest.begin(), rest.end(),
						   [&](size_t k) {
							   return !ports_[k].info->has(port_t::SIDE_CHAIN);
						   }),
				rest.end());
		};

		fallback(main_in, rest_in);
		fallback(main_out, rest_out);

		auto by_channel = [this](std::vector<size_t>& v) {
			auto rank = [this](size_t k) {
				const port_t::channel_t c = ports_[k].info->channel;
				return c == port_t::LEFT ? 0 : c == port_t::RIGHT ? 1 : 2;
			};
			std::stable_sort(v.begin(), v.end(),
				[&](size_t a, size_t b) { return rank(a) < rank(b); });
		};

		by_channel(main_in);
		by_channel(side_in);
		by_channel(main_out);

		n_main_in_ = uint32_t(main_in.size());
		n_side_in_ = uint32_t(side_in.size());
		n_main_out_ = uint32_t(main_out.size());

		audio_ins_ = main_in;
		audio_ins_.insert(audio_ins_.end(), side_in.begin(), side_in.end());
		audio_ins_.insert(audio_ins_.end(), rest_in.begin(), rest_in.end());
		audio_outs_ = main_out;
		audio_outs_.insert(audio_outs_.end(), rest_out.begin(), rest_out.end());

		auto names = [this](const std::vector<size_t>& v) {
			std::string s;
			for (size_t k : v)
				s += (s.empty() ? "" : ", ") + ports_[k].info->symbol;
			return s.empty() ? std::string("none") : s;
		};
		rv_host_log("audio in: main %s; sidechain %s; silent %s",
			names(main_in).c_str(), names(side_in).c_str(),
			names(rest_in).c_str());
		rv_host_log("audio out: main %s; not heard %s", names(main_out).c_str(),
			names(rest_out).c_str());
	}

	/// Mono to both sides
	void copy_main_out(const host::Block& b) {
		if (n_main_out_ == 0) return;

		const float* l = outs_.ptrs()[0];
		const float* r = n_main_out_ > 1 ? outs_.ptrs()[1] : l;
		std::copy(l, l + b.frames, b.output[0]);
		std::copy(r, r + b.frames, b.output[1]);
	}

	/**
	 * @brief A port write from the UI: a control input's value (the float
	 * protocol), or an atom for an atom input (atom:eventTransfer or
	 * atom:atomTransfer)
	 */
	void on_ui_write(
		uint32_t index, uint32_t size, uint32_t protocol, const void* buf) {
		if (protocol == FLOAT_PROTOCOL && size == sizeof(float)) {
			if (Port* p = control_in(index)) {
				float v;
				std::memcpy(&v, buf, sizeof v);
				p->sent = v; // the UI shows it already
				set_control(*p, v);
				host::report_edit(host::Edit::Change, index);
				return;
			}
		}

		const Port* p = port_at(index);
		const bool atom = protocol == ui_->event_transfer() ||
						  protocol == ui_->atom_transfer();
		if (atom && p != nullptr && p->info->kind == port_t::ATOM &&
			p->info->dir == port_t::IN && !p->buffer.empty() &&
			size >= sizeof(LV2_Atom) &&
			sizeof(LV2_Atom) + ((const LV2_Atom*)buf)->size <= size) {
			if (!from_ui_.push(index, buf, size)) {
				log_once(ui_full_logged_,
					"the UI's atoms wait for a block that doesn't come: "
					"dropped (logged once)");
			}
			return;
		}

		const char* proto =
			protocol == FLOAT_PROTOCOL ? "float" : features_.unmap(protocol);
		rv_host_log("UI writes port %u (%u bytes, protocol %s): not a port "
					"that takes it, dropped",
			index, size, proto != nullptr ? proto : "?");
	}

	void write_ui_atoms() {
		from_ui_.take(&ui_atoms_);
		AtomQueue::each(
			ui_atoms_, [this](uint32_t index, uint32_t, const void* atom) {
				Port* p = port_at(index);
				if (p == nullptr || p->buffer.empty()) return;

				const auto* a = (const LV2_Atom*)atom;
				Sequence seq(p->buffer.data(), uint32_t(p->buffer.size() * 8));
				if (!seq.add(0, a->type, a + 1, a->size)) ui_dropped_++;
			});
	}
	void collect_for_ui() {
		{
			std::lock_guard<std::mutex> lock(outs_mutex_);
			for (size_t k = 0; k < ports_.size(); k++) {
				if (ports_[k].info->kind == port_t::CONTROL &&
					ports_[k].info->dir == port_t::OUT)
					out_values_[k] = ports_[k].value;
			}
		}

		for (const Port& p : ports_) {
			const port_t& i = *p.info;
			if (i.kind != port_t::ATOM || i.dir != port_t::OUT ||
				p.buffer.empty())
				continue;

			const auto* seq = (const LV2_Atom_Sequence*)p.buffer.data();
			if (seq->atom.type != sequence_) continue; // nothing written

			const uint32_t total = std::min<uint32_t>(seq->atom.size,
				uint32_t(p.buffer.size() * 8 - sizeof(LV2_Atom)));
			const uint8_t* body = (const uint8_t*)&seq->body;

			for (uint32_t at = sizeof(LV2_Atom_Sequence_Body);
				at + sizeof(LV2_Atom_Event) <= total;) {
				const auto* e = (const LV2_Atom_Event*)(body + at);
				const uint32_t size = sizeof(LV2_Atom) + e->body.size;
				if (at + sizeof(int64_t) + size > total) break;

				if (!to_ui_.push(i.index, &e->body, size)) ui_dropped_++;
				at +=
					(uint32_t(sizeof(LV2_Atom_Event)) + e->body.size + 7) & ~7u;
			}
		}
	}

	/// What changed since the last call, to the UI (main thread)
	void send_to_ui() {
		std::vector<float> outs;
		{
			std::lock_guard<std::mutex> lock(outs_mutex_);
			outs = out_values_;
		}

		for (size_t k = 0; k < ports_.size(); k++) {
			Port& p = ports_[k];
			if (p.info->kind != port_t::CONTROL) continue;

			float v = p.info->dir == port_t::IN ? p.target : outs[k];
			if (v == p.sent) continue;
			p.sent = v;
			ui_->port_event(p.info->index, sizeof v, FLOAT_PROTOCOL, &v);
		}

		to_ui_.take(&ui_out_);
		AtomQueue::each(
			ui_out_, [this](uint32_t index, uint32_t size, const void* atom) {
				ui_->port_event(index, size, ui_->event_transfer(), atom);
			});

		if (const uint32_t n = ui_dropped_.exchange(0))
			log_once(ui_drop_logged_,
				"%u atom(s) to or from the UI didn't fit (logged once)", n);
	}

	/// Sets the control input @p p: now when inactive, else with the next
	/// block
	void set_control(Port& p, float v) {
		p.target = v;
		if (active_) pending_.push(p.info->index, v);
		else
			p.value = v;
	}

	Port* port_at(uint32_t index) {
		for (Port& p : ports_)
			if (p.info->index == index) return &p;
		return nullptr;
	}

#if defined(__GNUC__) || defined(__clang__)
	__attribute__((format(printf, 2, 3)))
#endif
	static void log_once(bool& logged, const char* fmt, ...) {
		if (logged) return;
		logged = true;
		char line[256];
		va_list ap;
		va_start(ap, fmt);
		std::vsnprintf(line, sizeof line, fmt, ap);
		va_end(ap);
		rv_host_log("%s", line);
	}

	/// Which atom inputs get the transport and the notes
	void log_event_ports() {
		std::string time, midi;

		for (const Port& p : ports_) {
			const port_t& i = *p.info;
			if (i.kind != port_t::ATOM || i.dir != port_t::IN) continue;

			if (i.takes(port_t::TIME_POSITION))
				time += (time.empty() ? "" : ", ") + i.symbol;
			if (i.takes(port_t::MIDI_EVENTS))
				midi += (midi.empty() ? "" : ", ") + i.symbol;
		}

		rv_host_log("transport to: %s; notes to: %s",
			time.empty() ? "none" : time.c_str(),
			midi.empty() ? "none" : midi.c_str());

		takes_notes_ = !midi.empty();
	}

	/// The block's transport and notes, into the atom inputs that take them
	void write_events(const host::Block& b) {
		uint32_t dropped = 0;
		for (Port& p : ports_) {
			const port_t& i = *p.info;
			if (i.kind != port_t::ATOM || i.dir != port_t::IN ||
				p.buffer.empty())
				continue;

			const bool time = i.takes(port_t::TIME_POSITION);
			const bool midi = i.takes(port_t::MIDI_EVENTS);
			if (time || midi)
				dropped += events_->write(p.buffer.data(),
					uint32_t(p.buffer.size() * 8), b, time, midi);
		}

		if (dropped != 0 && !dropped_logged_) {
			rv_host_log(
				"%u event(s) didn't fit an atom input (logged once)", dropped);
			dropped_logged_ = true;
		}
		if (b.num_notes != 0 && !takes_notes_ && !dropped_logged_) {
			rv_host_log("notes dropped: no atom input supports "
						"midi:MidiEvent (logged once)");
			dropped_logged_ = true;
		}
	}

	Port* control_in(const std::string& symbol) {
		for (size_t c : controls_)
			if (ports_[c].info->symbol == symbol) return &ports_[c];
		return nullptr;
	}

	Port* control_in(uint32_t index) {
		for (size_t c : controls_)
			if (ports_[c].info->index == index) return &ports_[c];
		return nullptr;
	}

	static bool logarithmic(const port_t& p, float lo, float hi) {
		return p.has(port_t::LOGARITHMIC) && lo > 0 && hi > 0;
	}

	static double normalize(const port_t& p, float v) {
		float lo, hi;
		range_of(p, &lo, &hi);
		if (hi <= lo) return 0;

		const double n = logarithmic(p, lo, hi)
							 ? std::log(v / lo) / std::log(hi / lo)
							 : (v - lo) / double(hi - lo);
		return std::clamp(n, 0.0, 1.0);
	}

	static float denormalize(const port_t& p, double n) {
		float lo, hi;
		range_of(p, &lo, &hi);
		n = std::clamp(n, 0.0, 1.0);

		double v = logarithmic(p, lo, hi) ? lo * std::pow(hi / lo, n)
										  : lo + n * (hi - lo);
		if (p.has(port_t::INTEGER) || p.has(port_t::TOGGLED) ||
			p.has(port_t::ENUMERATION))
			v = std::round(v);
		if (p.has(port_t::TOGGLED)) v = v > 0 ? hi : lo;
		return float(v);
	}

	void cleanup() {
		deactivate();
		features_.worker().attach(nullptr, nullptr);

		if (handle_ != nullptr && desc_->cleanup != nullptr) {
			desc_->cleanup(handle_);
			rv_host_log("cleanup");
		}

		handle_ = nullptr;
	}

	std::string bundle_; ///< The directory, with its separator
	bundle_t bundle_info_;
	const subject_t* plugin_ = nullptr; ///< In bundle_info_

	host::SharedLib plugin_lib_; ///< The plugin's, when given its UI's
	std::string ui_uri_;		 ///< The UI of the binary given, if one

	Features features_;
	std::unique_ptr<Events> events_;
	std::unique_ptr<Ui> ui_;
	LV2_URID sequence_ = 0, chunk_ = 0;

	// Between the plugin and its UI
	std::atomic<bool> ui_open_{ false };
	AtomQueue from_ui_{ UI_QUEUE_SIZE }, to_ui_{ UI_QUEUE_SIZE };
	std::vector<uint64_t> ui_atoms_; ///< Taken from from_ui_, audio thread
	std::vector<uint64_t> ui_out_;	 ///< Taken from to_ui_, main thread
	std::mutex outs_mutex_;
	std::vector<float> out_values_; ///< Control outputs after run(), by ports_
	std::atomic<uint32_t> ui_dropped_{ 0 };
	bool ui_full_logged_ = false, ui_drop_logged_ = false;
	bool takes_notes_ = false;
	bool dropped_logged_ = false; ///< Events lost, logged once
	const LV2_Lib_Descriptor* lib_desc_ = nullptr;
	const LV2_Descriptor* desc_ = nullptr;
	LV2_Handle handle_ = nullptr;
	const LV2_State_Interface* state_ = nullptr;
	std::mutex run_mutex_; ///< Held by run() and state restore
	double rate_ = 0;
	uint32_t max_block_ = 0;
	bool active_ = false;

	std::vector<Port> ports_;	   ///< In the Turtle's index order
	std::vector<size_t> controls_; ///< ports_ that are control inputs
	host::Channels ins_, outs_, cv_;
	/// ports_ of the audio channels, in ins_ and outs_ order (route_audio)
	std::vector<size_t> audio_ins_, audio_outs_;
	uint32_t n_main_in_ = 0, n_side_in_ = 0, n_main_out_ = 0;
	host::ParamQueue pending_;
	std::vector<host::ParamQueue::Change> changes_;
};

std::unique_ptr<host::PluginHost> create() {
	return std::make_unique<Lv2Host>();
}

} // namespace

const HostModule host_module = { Interface::LV2, &create };

} // namespace rv::lv2
