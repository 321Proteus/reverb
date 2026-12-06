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
#include <cmath>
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

size_t last_sep(const std::string& p) { return p.find_last_of("/\\"); }

/// A port and what it is connected to
struct Port {
	const port_t* info = nullptr;
	float value = 0;			  ///< Control ports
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

		const std::vector<const subject_t*> plugins = this_binary();
		if (plugins.empty()) {
			rv_host_log("manifest.ttl names no plugin in %s", file.c_str());
			return false;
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
		if (!find_descriptor(lib)) return false;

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

		ui_ = std::make_unique<Ui>(features_,
			[this](uint32_t index, uint32_t size, uint32_t protocol,
				const void*) { on_ui_write(index, size, protocol); });
		ui_->find(bundle_info_, *plugin_, bundle_);

		return instantiate(LOAD_RATE, LOAD_BLOCK);
	}

	void idle() override {
		features_.worker().work();

		// The UI asked to be closed
		if (ui_ && ui_->is_open() && !ui_->idle()) {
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
			if (ui_ && ui_->is_open()) {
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
		write_events(b);

		desc_->run(handle_, b.frames);
		features_.worker().respond();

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
		out->value = normalize(i, p.value);

		char text[64];
		if (i.has(port_t::TOGGLED))
			std::snprintf(text, sizeof text, "%s", p.value > 0 ? "on" : "off");
		else if (out->stepped)
			std::snprintf(text, sizeof text, "%d", int(std::lround(p.value)));
		else
			std::snprintf(text, sizeof text, "%g", p.value);
		out->text = text;

		return true;
	}

	bool set_param(uint32_t id, double value) override {
		Port* p = control_in(id);
		if (p == nullptr) {
			rv_host_log("port %u is not a control input", id);
			return false;
		}

		const float plain = denormalize(*p->info, value);

		// Active, the audio thread writes it before the next run()
		if (active_) {
			pending_.push(id, plain);
			rv_host_log("queued: applies with the next block");
		} else
			p->value = plain;
		return true;
	}

	bool save_state(std::vector<uint8_t>* out) override {
		State st;
		for (size_t c : controls_)
			st.ports.emplace_back(ports_[c].info->symbol, ports_[c].value);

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
			if (p != nullptr) p->value = value;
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

		return ui_->open(parent, desc_, handle_, width, height);
	}

	void close_editor() override {
		if (ui_) ui_->close();
	}

	void unload() override {
		if (ui_) ui_->unload();
		cleanup();
		state_ = nullptr;
		if (lib_desc_ != nullptr && lib_desc_->cleanup != nullptr)
			lib_desc_->cleanup(lib_desc_->handle);
		lib_desc_ = nullptr;
		desc_ = nullptr;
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

		if (fn == nullptr && lib_fn != nullptr) {
			lib_desc_ = lib_fn(bundle_.c_str(),
				features_.get(LOAD_RATE, LOAD_BLOCK, ATOM_SIZE));
			rv_host_log("entry point: lv2_lib_descriptor @ %p -> %p",
				(void*)lib_fn, (const void*)lib_desc_);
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

			ports_.push_back(std::move(port));
		}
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
		const LV2_URID seq = features_.map(kAtomSequence);
		const LV2_URID chunk = features_.map(kAtomChunk);

		for (Port& p : ports_) {
			if (p.info->kind != port_t::ATOM || p.buffer.empty()) continue;
			auto* a = (LV2_Atom_Sequence*)p.buffer.data();

			if (p.info->dir == port_t::OUT) {
				a->atom.size = uint32_t(p.buffer.size() * 8 - sizeof(LV2_Atom));
				a->atom.type = chunk;
			} else {
				a->atom.size = sizeof(LV2_Atom_Sequence_Body);
				a->atom.type = seq;
				a->body = {};
			}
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

	/// A port write from the UI: not passed on to the plugin yet
	void on_ui_write(uint32_t index, uint32_t size, uint32_t protocol) {
		if (ui_writes_logged_) return;

		rv_host_log("UI writes port %u (%u bytes, protocol %u): UI writes "
					"aren't passed on yet",
			index, size, protocol);
		ui_writes_logged_ = true;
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

	Features features_;
	std::unique_ptr<Events> events_;
	std::unique_ptr<Ui> ui_;
	bool ui_writes_logged_ = false;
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
