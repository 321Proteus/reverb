/**
 * @file registry.cpp
 * @brief Table of the available format modules.
 */
#include "format.hpp"
#include "formats/vst2/vst2.hpp"
#include "formats/vst3/vst3.hpp"
#include "formats/clap/clap.hpp"
#include "formats/lv2/lv2.hpp"
#include "core/reverb.hpp"
#include <iterator>

namespace rv {

/**
 * Breakpoints, by the names the rxports and label() give.
 * Lifecycle functions are on, per-call ones (dispatch, processing, state) are
 * added off.
 */
static const bpt_spec_t kVst3Bpts[] = {
	{ "*InitDll", true },
	{ "*ModuleEntry", true },
	{ "*bundleEntry", true },
	{ "*GetPluginFactory", true },
	{ "vst3_createInstance_*", true },
	{ "vst3_registerClass", false },
	{ "*::initialize", true },
	{ "*::terminate", true },
	{ "*::setupProcessing", true },
	{ "*::setActive", true },
	{ "*::setProcessing", false },
	{ "*::process", false },
	{ "*::setState", false },
	{ "*::getState", false },
	{ "*::createView", false },
	{ nullptr, false },
};
// clang-format off
/*
	AEffect callbacks (process, processReplacing, processDoubleReplacing):
	void f(AEffect *, float **inputs, float **outputs, VstInt32 sampleFrames)
	AudioEffect(X) virtuals of the same names take this in place of AEffect *.
	processVariableIo(AudioEffectX *, VstVariableIo *) carries both buffers
*/
static const taint::seed_spec_t kVst2Seeds[] = {
	{ "AEffect",      1, "float",         false, 4, "VST2 process inputs" },
	{ "AEffect",      2, "float",         true,  4, "VST2 process outputs" },
	{ "AEffect",      1, "double",        false, 8, "VST2 processDoubleReplacing inputs" },
	{ "AEffect",      2, "double",        true,  8, "VST2 processDoubleReplacing outputs" },
	{ "AudioEffect",  1, "float",         false, 4, "AudioEffect::process(Replacing) inputs" },
	{ "AudioEffect",  2, "float",         true,  4, "AudioEffect::process(Replacing) outputs" },
	{ "AudioEffect",  1, "double",        false, 8, "AudioEffect::processDoubleReplacing inputs" },
	{ "AudioEffect",  2, "double",        true,  8, "AudioEffect::processDoubleReplacing outputs" },
	{ "AudioEffectX", 1, "float",         false, 4, "AudioEffectX::process(Replacing) inputs" },
	{ "AudioEffectX", 2, "float",         true,  4, "AudioEffectX::process(Replacing) outputs" },
	{ "AudioEffectX", 1, "double",        false, 8, "AudioEffectX::processDoubleReplacing inputs" },
	{ "AudioEffectX", 2, "double",        true,  8, "AudioEffectX::processDoubleReplacing outputs" },
	{ "AudioEffectX", 1, "VstVariableIo", false, 4, "AudioEffectX::processVariableIo" },
};

// IAudioProcessor::process(this, ProcessData *data)
static const taint::seed_spec_t kVst3Seeds[] = {
	{ "IAudioProcessor", 1, "ProcessData", false, 0, "VST3 IAudioProcessor::process" },
};

// clap_plugin::process(const clap_plugin_t *, const clap_process_t *)
static const taint::seed_spec_t kClapSeeds[] = {
	{ "clap_plugin", 1, "clap_process", false, 0, "CLAP process" },
};
// clang-format on

// Members of the seed structs that hold the output buffers
static const taint::dir_spec_t kVst2Dirs[] = { { "VstVariableIo", "outputs" } };
static const taint::dir_spec_t kVst3Dirs[] = { { "ProcessData", "outputs" } };
static const taint::dir_spec_t kClapDirs[] = { { "clap_process",
	"audio_outputs" } };

// vst2_<AEffect field>, _<uniqueID> in shell plugins, _impl behind wrappers
static const bpt_spec_t kVst2Bpts[] = {
	{ "*VSTPluginMain", true },
	{ "*main_macho", true },
	{ "main", true },
	{ "_main", true },
	{ "vst2_dispatcher*", false },
	{ "vst2_processReplacing*", false },
	{ "vst2_processDoubleReplacing*", false },
	{ "vst2_process*", false },
	{ "vst2_setParameter*", false },
	{ "vst2_getParameter*", false },
	{ nullptr, false },
};

// <table>__<member>; instances are clap_plugin, or clap_plugin_<id> when the
// module has several
static const bpt_spec_t kClapBpts[] = {
	{ "clap_entry__init", true },
	{ "clap_entry__deinit", true },
	{ "clap_entry__get_factory", false },
	{ "clap_plugin_factory__create_plugin", true },
	{ "clap_plugin*__init", true },
	{ "clap_plugin*__destroy", true },
	{ "clap_plugin*__activate", true },
	{ "clap_plugin*__deactivate", true },
	{ "clap_plugin*__start_processing", true },
	{ "clap_plugin*__stop_processing", true },
	{ "clap_plugin*__process", false },
	{ "clap_plugin*__get_extension", false },
	{ "clap_plugin*__on_main_thread", false },
	{ "clap_plugin_state__*", false },
	{ "clap_plugin_params__*", false },
	{ nullptr, false },
};

// <table>__<member>: lv2_plugin (lv2_plugin_<uri> when the binary has several
// plugins), lv2_lib, lv2ui
static const bpt_spec_t kLv2Bpts[] = {
	{ "*lv2_descriptor", true },
	{ "*lv2_lib_descriptor", true },
	{ "*lv2ui_descriptor", true },
	{ "lv2_lib*__get_plugin*", true },
	{ "lv2_lib*__cleanup*", true },
	{ "lv2_plugin*__instantiate*", true },
	{ "lv2_plugin*__activate*", true },
	{ "lv2_plugin*__deactivate*", true },
	{ "lv2_plugin*__cleanup*", true },
	{ "lv2_plugin*__connect_port*", false },
	{ "lv2_plugin*__run*", false },
	{ "lv2_plugin*__extension_data*", false },
	{ "lv2_state_interface__*", false },
	{ "lv2_worker_interface__*", false },
	{ "lv2_options_interface__*", false },
	{ "lv2ui*__instantiate*", true },
	{ "lv2ui*__cleanup*", true },
	{ "lv2ui*__port_event*", false },
	{ "lv2ui*__extension_data*", false },
	{ "lv2ui_idle_interface__*", false },
	{ "lv2ui_show_interface__*", false },
	{ "lv2ui_resize__*", false },
	{ nullptr, false },
};

static const FormatModule kVst3 = { &vst3::scan, &vst3::label_factory,
	kVst3Bpts, kVst3Seeds, std::size(kVst3Seeds), kVst3Dirs,
	std::size(kVst3Dirs) };
static const FormatModule kVst2 = { &vst2::scan, &vst2::label_entry, kVst2Bpts,
	kVst2Seeds, std::size(kVst2Seeds), kVst2Dirs, std::size(kVst2Dirs) };
static const FormatModule kClap = { &clap::scan, &clap::label, kClapBpts,
	kClapSeeds, std::size(kClapSeeds), kClapDirs, std::size(kClapDirs) };
static const FormatModule kLv2 = { &lv2::scan, &lv2::label, kLv2Bpts, nullptr,
	0, nullptr, 0, &lv2::prepare, &lv2::extra_seeds };
/**
 * @brief Table of format modules for scanning, labelling, and type
 * access
 */
const FormatModule* get_format_module(Interface iface) {
	switch (iface) {
	case rv::Interface::VST3: return &kVst3;
	case rv::Interface::VST2: return &kVst2;
	case rv::Interface::CLAP: return &kClap;
	case rv::Interface::LV2:  return &kLv2;
	default:				  return nullptr;
	}
}

} // namespace rv