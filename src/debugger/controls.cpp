// channel.hpp first: winsock2.h must come before windows.h
#include "channel.hpp"
#include "controls.hpp"
#include "core/log.hpp"
#include "launch.hpp"
#include "settings.hpp"
#include "ui/controller/controller.hpp"
#include <kernwin.hpp>
#include <loader.hpp>
#include <pro.h>

// The icons, from assets/minihost (mid-tone, for light and dark themes)
#include "mh_blocks_svg_embed.h"
#include "mh_gui_svg_embed.h"
#include "mh_info_svg_embed.h"
#include "mh_mute_svg_embed.h"
#include "mh_pause_svg_embed.h"
#include "mh_piano_svg_embed.h"
#include "mh_play_svg_embed.h"
#include "mh_quit_svg_embed.h"
#include "mh_settings_svg_embed.h"
#include "mh_step_svg_embed.h"

namespace rv::debug {
namespace {

const char kMenu[] = "ReverbMinihostMenu";
const char kMenuLabel[] = "REverb minihost";
const char kMenuPath[] = "Debugger/REverb minihost/";
const char kToolbar[] = "ReverbMinihostToolbar";

// An embedded icon; -1 if it can't be loaded
int load_icon(const char* src) {
	// The embedded text starts with a newline
	const char* svg = strchr(src, '<');
	if (svg == nullptr) return -1;
	const int id = load_custom_icon(svg, unsigned(strlen(svg)), "svg");
	return id > 0 ? id : -1;
}

// Sends a fixed command; enabled while a minihost is connected
struct command_ah_t : public action_handler_t {
	const char* command;
	explicit command_ah_t(const char* c) : command(c) {}

	int idaapi activate(action_activation_ctx_t*) override {
		if (!send_command(command)) rv_log("reverb-minihost is not connected");
		return 0;
	}
	action_state_t idaapi update(action_update_ctx_t*) override {
		return minihost_connected() ? AST_ENABLE : AST_DISABLE;
	}
};

//"blocks N", asking for N
struct blocks_ah_t : public command_ah_t {
	blocks_ah_t() : command_ah_t(nullptr) {}

	int idaapi activate(action_activation_ctx_t*) override {
		static sval_t last = 16;
		sval_t n = last;
		if (!ask_long(&n, "Blocks to run, then pause") || n <= 0) return 0;
		last = n;
		qstring cmd;
		cmd.sprnt("blocks %lld", (long long)n);
		if (!send_command(cmd.c_str()))
			rv_log("reverb-minihost is not connected");
		return 0;
	}
};

// Any command, typed in
struct typed_ah_t : public command_ah_t {
	typed_ah_t() : command_ah_t(nullptr) {}

	int idaapi activate(action_activation_ctx_t*) override {
		static qstring last = "info";
		qstring cmd = last;

		if (!ask_str(&cmd, HIST_CMD,
				"Minihost command (info, play, pause, blocks N, gui, mute, "
				"volume dB, signal [side] sine:1000:440:-12, note C4, loop N, "
				"endloop, quit)"))
			return 0;

		cmd.trim2();
		if (cmd.empty()) return 0;

		last = cmd;
		rv_host_echo("%s", cmd.c_str());
		if (!send_command(cmd.c_str()))
			rv_log("reverb-minihost is not connected");

		return 0;
	}
};

// The host identity fields: their IDs, and what they show when unset
constexpr int IDENTITY_FIELD = 100; ///< + spoof::Field

qstring identity_default(int f) {
	return f == spoof::EXECUTABLE ? qstring(target_host_name())
								  : qstring(spoof::FIELDS[f].fallback);
}

int idaapi reset_identity(int, form_actions_t& fa) {
	for (int f = 0; f < spoof::COUNT; f++) {
		qstring v = identity_default(f);
		fa.set_string_value(IDENTITY_FIELD + f, &v);
	}
	return 0;
}

// The settings form; true if they were changed
bool edit_settings() {
	const std::vector<Interface> hostable = hostable_formats();
	if (hostable.empty()) {
		rv_log("No format reverb-minihost can host was detected");
		return false;
	}
	host_settings_t s = load_settings();

	qstrvec_t formats;
	int format_sel = 0;
	for (size_t i = 0; i < hostable.size(); i++) {
		formats.push_back(get_interface_name(hostable[i]));
		if (int(hostable[i]) == s.format) format_sel = int(i);
	}

	sval_t cls = s.class_index, rate = s.sample_rate, block = s.block_size;
	ushort checks = (s.paused ? 1 : 0) | (s.realtime ? 2 : 0) |
					(s.process ? 4 : 0) | (s.step ? 8 : 0);
	ushort output = (s.gui ? 1 : 0) | (s.audio ? 2 : 0);
	qstring extra = s.extra, state = s.state_file;
	qstring id[spoof::COUNT];
	for (int f = 0; f < spoof::COUNT; f++)
		id[f] = s.identity[f];
	qstring rminihost = s.remote_minihost, rplugin = s.remote_plugin;
	sval_t rport = s.remote_port;

	// Tabs: what runs, who the host says it is, and the remote target's
	qstring form =
		"REverb minihost settings\n"
		"\n"
		"\n"
		"Used the next time the debugger starts reverb-minihost.\n"
		"\n"
		"<~F~ormat              :b:0:12::>\n"
		"<#The class or plugin of a module with several#"
		"Plugin ~i~ndex        :D:8:12::>\n"
		"\n"
		"<#0 for the audio device's rate (48000 without a device)#"
		"Sample ~r~ate (Hz)    :D:8:12::>\n"
		"<~B~lock size (frames) :D:8:12::>\n"
		"\n"
		"<#Activated, but no blocks run until Play#Engine#How the blocks are "
		"run#Start ~p~aused:C>\n"
		"<#Blocks paced like an audio device would#Real ~t~ime:C>\n"
		"<#When off, the plugin is only created#Pr~o~cess audio:C>\n"
		"<#Wait before each lifecycle phase for Next step#Step throug~h~ "
		"phases:C>>\n"
		"\n"
		"<#Opened once processing runs; Show plugin GUI opens it later#"
		"Output#The plugin's own window, and its sound#Show the plugin's "
		"~G~UI:C>\n"
		"<#The main output on the default audio device, at -12 dB; Mute "
		"audio silences it#Play a~u~dio:C>>\n"
		"\n"
		"<#A state blob, loaded after init and before activation (on the "
		"target for a remote debugger)#"
		"State to loa~d~       :q:1024:40::>\n"
		"<#Passed as typed, before the plugin path#"
		"~E~xtra arguments     :q:1024:40::>\n"
		"<=:General>\n"
		"Who the host says it is to the plugin\n"
		"\n";
	for (int f = 0; f < spoof::COUNT; f++) // a field each
		form.cat_sprnt("<#%s#%-21s:q%d:%d:40::>\n", spoof::FIELDS[f].hint,
			spoof::FIELDS[f].label, IDENTITY_FIELD + f, spoof::FIELDS[f].max);
	form += "\n"
			"<#The minihost's own values#Reset to defaults:B:1:::>\n"
			"<=:Host identity>\n"
			"With a remote debugger, on the target machine\n"
			"\n"
			"<#Empty for the target OS's reverb-minihost next to the plugin "
			"bundle#"
			"Minihost p~a~th       :q:1024:40::>\n"
			"<#Empty for the input file path of this database#"
			"P~l~ugin path         :q:1024:40::>\n"
			"<#The minihost listens there, and IDA connects to it#"
			"~C~hannel port        :D:8:12::>\n"
			"<=:Remote target>>\n";
	static_assert(spoof::COUNT == 4, "a form argument for each identity value");

	for (;;) {
		for (qstring& v : id) // unset: shown as the default
			if (v.empty()) v = identity_default(int(&v - id));

		if (ask_form(form.c_str(), &formats, &format_sel, &cls, &rate, &block,
				&checks, &output, &state, &extra, &id[0], &id[1], &id[2],
				&id[3], reset_identity, &rminihost, &rplugin, &rport) != 1)
			return false;

		// The defaults are kept as unset: nothing passed, no link made
		for (int f = 0; f < spoof::COUNT; f++) {
			id[f].trim2();
			if (id[f] == identity_default(f)) id[f].clear();
		}

		qstring rel, why;
		if (!id[spoof::EXECUTABLE].empty() &&
			!spoof_relpath(id[spoof::EXECUTABLE], &rel, &why)) {
			warning("Executable path: %s", why.c_str());
			continue;
		}

		if (cls < 0 || (rate != 0 && (rate < 1000 || rate > 768000)) ||
			block < 1 || block > 65536 || rport < 1 || rport > 65535) {
			warning("Expected a plugin index from 0, a sample rate of 1000 to "
					"768000 Hz, a block size of 1 to 65536 frames and a port "
					"of 1 to 65535 (a sample rate of 0 is the audio device's)");
			continue;
		}

		break;
	}

	s.format = int(hostable[size_t(format_sel)]);
	s.class_index = int(cls);
	s.sample_rate = int(rate);
	s.block_size = int(block);
	s.paused = (checks & 1) != 0;
	s.realtime = (checks & 2) != 0;
	s.process = (checks & 4) != 0;
	s.step = (checks & 8) != 0;
	s.gui = (output & 1) != 0;
	s.audio = (output & 2) != 0;
	s.extra = extra;
	s.extra.trim2();
	s.state_file = state;
	s.state_file.trim2();
	for (int f = 0; f < spoof::COUNT; f++) {
		s.identity[f] = id[f];
		s.identity[f].trim2();
	}

	s.remote_minihost = rminihost;
	s.remote_minihost.trim2();
	s.remote_plugin = rplugin;
	s.remote_plugin.trim2();
	s.remote_port = int(rport);

	save_settings(s);
	if (reconfigure_minihost())
		rv_log("Minihost settings saved: they apply the next time it starts");
	return true;
}

// Opens or closes the controller (doesn't require the minihost)
struct controller_ah_t : public action_handler_t {
	int idaapi activate(action_activation_ctx_t*) override {
		controller::toggle();
		return 0;
	}
	action_state_t idaapi update(action_update_ctx_t*) override {
		return AST_ENABLE_ALWAYS;
	}
};

struct settings_ah_t : public action_handler_t {
	int idaapi activate(action_activation_ctx_t*) override {
		edit_settings();
		return 0;
	}
	action_state_t idaapi update(action_update_ctx_t*) override {
		return hostable_formats().empty() ? AST_DISABLE : AST_ENABLE;
	}
};

command_ah_t g_params("params"), g_next("next"), g_play("play"),
	g_pause("pause"), g_info("info"), g_quit("quit"), g_gui("gui"),
	g_gui_close("gui close"), g_mute("mute toggle");
blocks_ah_t g_blocks;
typed_ah_t g_typed;
settings_ah_t g_settings;
controller_ah_t g_controller;

struct control_t {
	const char* name;
	const char* label;
	const char* tooltip;
	action_handler_t* handler;
	const char* svg; ///< Icon, or null
	bool toolbar;	 ///< Also on the toolbar
	bool needs_host; ///< Enabled only while a minihost is connected
	int icon;
};

control_t g_controls[] = {
	{ "reverb:mh_play", "Play", "Run blocks until paused; ends step mode",
		&g_play, RV_MH_PLAY_SVG, true, true, -1 },
	{ "reverb:mh_pause", "Pause", "Stop running blocks", &g_pause,
		RV_MH_PAUSE_SVG, true, true, -1 },
	{ "reverb:mh_blocks", "Run blocks...", "Run some blocks, then pause",
		&g_blocks, RV_MH_BLOCKS_SVG, true, true, -1 },
	{ "reverb:mh_next", "Next step", "Go on to the next lifecycle phase",
		&g_next, RV_MH_STEP_SVG, true, true, -1 },
	{ "reverb:mh_info", "Info", "Print the plugin and engine state", &g_info,
		RV_MH_INFO_SVG, true, true, -1 },
	{ "reverb:mh_gui", "Show plugin GUI",
		"Open the plugin's editor in a window of its own", &g_gui,
		RV_MH_GUI_SVG, true, true, -1 },
	{ "reverb:mh_mute", "Mute audio", "Mute or unmute the audio output",
		&g_mute, RV_MH_MUTE_SVG, true, true, -1 },
	{ "reverb:mh_controller", "Controller",
		"A piano that plays notes or signals into the plugin", &g_controller,
		RV_MH_PIANO_SVG, true, false, -1 },
	{ "reverb:mh_quit", "Quit", "Unload the plugin and end the minihost",
		&g_quit, RV_MH_QUIT_SVG, true, true, -1 },
	{ "reverb:mh_gui_close", "Close plugin GUI", "Close the plugin's editor",
		&g_gui_close, nullptr, false, true, -1 },
	{ "reverb:mh_params", "List parameters", "Print the plugin's parameters",
		&g_params, nullptr, false, true, -1 },
	{ "reverb:mh_command", "Send command...", "Send a typed command", &g_typed,
		nullptr, false, true, -1 },
	{ "reverb:mh_settings", "Settings...", "What the minihost is started with",
		&g_settings, RV_MH_SETTINGS_SVG, true, false, -1 },
};

} // namespace

void init_controls() {
	const bool gui = is_idaq();
	if (gui) {
		create_menu(kMenu, kMenuLabel, "Debugger/");
		create_toolbar(kToolbar, kMenuLabel);
	}

	for (control_t& c : g_controls) {
		if (c.svg != nullptr && gui) c.icon = load_icon(c.svg);
		const action_desc_t desc = ACTION_DESC_LITERAL_OWNER(c.name, c.label,
			c.handler, &PLUGIN, nullptr, c.tooltip, c.icon, ADF_OT_PLUGIN);
		if (!register_action(desc)) continue;
		if (!gui) continue;
		attach_action_to_menu(kMenuPath, c.name, SETMENU_APP);
		if (c.toolbar) attach_action_to_toolbar(kToolbar, c.name);
	}
}

void refresh_controls() {
	const bool connected = minihost_connected();
	for (const control_t& c : g_controls)
		if (c.needs_host)
			update_action_state(c.name, connected ? AST_ENABLE : AST_DISABLE);
}

void term_controls() {
	controller::close();
	for (control_t& c : g_controls) {
		if (c.toolbar) detach_action_from_toolbar(kToolbar, c.name);
		detach_action_from_menu(kMenuPath, c.name);
		unregister_action(c.name);
		if (c.icon > 0) free_custom_icon(c.icon);
		c.icon = -1;
	}
	delete_toolbar(kToolbar);
	delete_menu(kMenu);
}

} // namespace rv::debug
