/**
 * @file settings.cpp
 * @brief The minihost settings, in a netnode of the database
 */
#include "settings.hpp"
#include <netnode.hpp>
#include <random>

namespace rv::debug {

static const char kSettingsNode[] = "$ reverb minihost";
enum : nodeidx_t { // altvals; supstrs share the indices
	SET_SAVED,	   // 1 once saved
	SET_FORMAT,	   // the Interface + 1, 0 for the best detected
	SET_CLASS,
	SET_RATE,
	SET_BLOCK,
	SET_FLAGS,			 // FLAG_*
	SET_SIGNAL,			 // unused
	SET_EXTRA,			 // supstr
	SET_REMOTE_MINIHOST, // supstr
	SET_REMOTE_PLUGIN,	 // supstr
	SET_REMOTE_PORT,
	SET_TOKEN,		  // supstr, made once per database
	SET_STATE,		  // supstr
	SET_HOST_NAME,	  // supstr
	SET_HOST_VENDOR,  // supstr
	SET_HOST_VERSION, // supstr
	SET_HOST_EXE,	  // supstr
	SET_LAST_APP,	  // supstr, what configure_minihost() last set
};

// Where each host identity value is kept
static const nodeidx_t kIdentityIdx[] = { SET_HOST_NAME, SET_HOST_VENDOR,
	SET_HOST_VERSION, SET_HOST_EXE };
static_assert(qnumber(kIdentityIdx) == spoof::COUNT,
	"a netnode index for each host identity value");

enum : nodeidx_t {
	FLAG_NOTES = 1, // unused
	FLAG_PAUSED = 2,
	FLAG_FAST = 4,
	FLAG_NO_PROCESS = 8,
	FLAG_STEP = 16,
	FLAG_NO_GUI = 32,	// set when off. Ssaved before it existed means on
	FLAG_NO_AUDIO = 64, // likewise
};

host_settings_t load_settings() {

	host_settings_t s;
	netnode n(kSettingsNode);
	if (n == BADNODE || n.altval(SET_SAVED) != 1) return s;

	s.format = int(n.altval(SET_FORMAT)) - 1;
	s.class_index = int(n.altval(SET_CLASS));
	s.sample_rate = int(n.altval(SET_RATE));
	s.block_size = int(n.altval(SET_BLOCK));
	const nodeidx_t f = n.altval(SET_FLAGS);

	s.paused = (f & FLAG_PAUSED) != 0;
	s.realtime = (f & FLAG_FAST) == 0;
	s.process = (f & FLAG_NO_PROCESS) == 0;
	s.step = (f & FLAG_STEP) != 0;
	s.gui = (f & FLAG_NO_GUI) == 0;
	s.audio = (f & FLAG_NO_AUDIO) == 0;
	n.supstr(&s.extra, SET_EXTRA);
	n.supstr(&s.remote_minihost, SET_REMOTE_MINIHOST);
	n.supstr(&s.remote_plugin, SET_REMOTE_PLUGIN);
	n.supstr(&s.state_file, SET_STATE);
	for (int f = 0; f < spoof::COUNT; f++)
		n.supstr(&s.identity[f], kIdentityIdx[f]);
	if (const nodeidx_t port = n.altval(SET_REMOTE_PORT)) // 0 before it existed
		s.remote_port = int(port);
	return s;
}

void save_settings(const host_settings_t& s) {
	netnode n(kSettingsNode, 0, true);
	n.altset(SET_FORMAT, nodeidx_t(s.format + 1));
	n.altset(SET_CLASS, nodeidx_t(s.class_index));
	n.altset(SET_RATE, nodeidx_t(s.sample_rate));
	n.altset(SET_BLOCK, nodeidx_t(s.block_size));
	n.altset(SET_FLAGS,
		(s.paused ? FLAG_PAUSED : 0) | (s.realtime ? 0 : FLAG_FAST) |
			(s.process ? 0 : FLAG_NO_PROCESS) | (s.step ? FLAG_STEP : 0) |
			(s.gui ? 0 : FLAG_NO_GUI) | (s.audio ? 0 : FLAG_NO_AUDIO));
	n.supset(SET_EXTRA, s.extra.c_str());
	n.supset(SET_REMOTE_MINIHOST, s.remote_minihost.c_str());
	n.supset(SET_REMOTE_PLUGIN, s.remote_plugin.c_str());
	n.supset(SET_STATE, s.state_file.c_str());
	for (int f = 0; f < spoof::COUNT; f++)
		n.supset(kIdentityIdx[f], s.identity[f].c_str());
	n.altset(SET_REMOTE_PORT, nodeidx_t(s.remote_port));
	n.altset(SET_SAVED, 1);
}

qstring last_minihost_app() {
	netnode n(kSettingsNode);
	qstring app;
	if (n != BADNODE) n.supstr(&app, SET_LAST_APP);
	return app;
}

void set_last_minihost_app(const qstring& app) {
	netnode n(kSettingsNode, 0, true);
	n.supset(SET_LAST_APP, app.c_str());
}

qstring channel_token() {
	netnode n(kSettingsNode, 0, true);
	qstring token;
	if (n.supstr(&token, SET_TOKEN) > 0 && !token.empty()) return token;

	std::random_device rd;
	for (int i = 0; i < 4; i++)
		token.cat_sprnt("%08x", unsigned(rd()));
	n.supset(SET_TOKEN, token.c_str());
	return token;
}

} // namespace rv::debug
