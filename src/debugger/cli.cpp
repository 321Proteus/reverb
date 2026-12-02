/**
 * @file cli.cpp
 * @brief The "REverb" command line in the Output window, next to IDC and
 * Python. Lines go to the minihost over the channel, and its replies come back
 * through its log.
 */
#include "cli.hpp"
#include "channel.hpp"
#include "core/log.hpp"
#include <dbg.hpp>
#include <kernwin.hpp>

namespace rv::debug {

namespace {

struct word_t {
	const char* text;
	const char* hint;
};

// The minihost's commands (see handle_command in src/minihost/main.cpp)
const word_t kCommands[] = {
	{ "info", "the plugin, the engine, the input and the audio output" },
	{ "play", "run blocks until paused; ends step mode" },
	{ "pause", "stop running blocks" },
	{ "blocks", "blocks N: run N blocks, then pause" },
	{ "next", "go on to the next lifecycle phase (step mode)" },
	{ "run", "end step mode" },
	{ "params", "params [part of a name]: list the parameters" },
	{ "set", "set <index|#id|name> <0..1>: set a parameter" },
	{ "save", "save FILE: the plugin's state blob" },
	{ "load", "load FILE: the plugin's state blob" },
	{ "gui", "open the plugin's editor; gui close closes it" },
	{ "mute", "mute the audio output; mute toggle" },
	{ "unmute", "unmute the audio output" },
	{ "volume", "volume [dB]: -90 to 0" },
	{ "signal", "signal [main|side] SPEC|FILE.wav: play into an input" },
	{ "note", "note KEY[:LEN_MS[:VELOCITY]] or note off" },
	{ "loop", "loop N: play the last signal or note N times (0: forever)" },
	{ "endloop", "end every loop after its current pass" },
	{ "quit", "unload the plugin and end the minihost" },
};

const word_t kTargets[] = {
	{ "main", "the main input" },
	{ "side", "the sidechain (every input bus after the first)" },
};

const word_t kSignals[] = {
	{ "sine", "sine[:LEN_MS[:HZ[:DBFS]]], default sine:1000:440:-12" },
	{ "impulse", "impulse[:LEN_MS[:DBFS]], default impulse:1000:0" },
	{ "noise", "noise[:LEN_MS[:DBFS]], default noise:1000:-12" },
	{ "silence", "stop at once" },
};

const word_t kNoteOff[] = { { "off", "stop the note" } };
const word_t kGuiClose[] = { { "close", "close the plugin's editor" } };
const word_t kToggle[] = { { "toggle", "mute or unmute" } };

/// @p line split at spaces
qstrvec_t words(const qstring& line) {
	qstrvec_t out;
	line.split(&out, " ", SSF_DROP_EMPTY);
	return out;
}

bool idaapi execute_line(const char* line) {
	qstring cmd(line);
	cmd.trim2();
	if (cmd.empty()) return true;

	// IDA echoes the line itself ("REverb>...")
	if (!send_command(cmd.c_str())) {
		rv_log("reverb-minihost is not connected");
		return true;
	}

	// Suspended, waiting
	if (get_process_state() == DSTATE_SUSP)
		rv_log("the plugin is stopped in the debugger: '%s' runs when it "
			   "resumes",
			cmd.c_str());
	return true;
}

template <size_t N>
void add_matches(cli_completions_t* out, const word_t (&list)[N],
	const qstring& prefix, size_t max) {

	for (const word_t& w : list) {
		if (out->size() >= max) return;

		if (qstrncmp(w.text, prefix.c_str(), prefix.length()) != 0) continue;
		cli_completion_t& c = out->entries.push_back();
		c.text = w.text;
		c.hint = w.hint;
	}
}

bool idaapi find_completions(
	cli_completions_t* out, const char* line, int x, size_t max_results) {

	// Up to the cursor (x counts code points: the commands are ASCII)
	const qstring all(line);
	const qstring before = all.substr(0, size_t(x));
	const size_t sp = before.rfind(' ');
	const size_t start = sp == qstring::npos ? 0 : sp + 1;
	const qstring prefix = before.substr(start);
	const qstrvec_t prev = words(before.substr(0, start));

	out->clear();
	out->match_start = int(start);
	out->match_end = x;

	if (prev.empty()) {
		add_matches(out, kCommands, prefix, max_results);

	} else if (prev[0] == "signal") {
		if (prev.size() == 1) add_matches(out, kTargets, prefix, max_results);
		if (prev.size() == 1 ||
			(prev.size() == 2 && (prev[1] == "main" || prev[1] == "side")))
			add_matches(out, kSignals, prefix, max_results);

	} else if (prev.size() == 1) {
		if (prev[0] == "note") add_matches(out, kNoteOff, prefix, max_results);
		else if (prev[0] == "gui")
			add_matches(out, kGuiClose, prefix, max_results);
		else if (prev[0] == "mute")
			add_matches(out, kToggle, prefix, max_results);
	}

	return !out->empty();
}

const cli_t kCli = {
	sizeof(cli_t),
	0,
	"REverb",
	"REverb - reverb-minihost commands",
	"Enter a reverb-minihost command (Tab completes; info, signal, note, "
	"loop, ...)",
	execute_line,
	nullptr, // keydown
	nullptr, // find_completions, deprecated
	find_completions,
};

bool g_shown = false;

} // namespace

void show_cli(bool on) {
	if (on == g_shown) return;
	if (on) install_command_interpreter(&kCli);
	else
		remove_command_interpreter(&kCli);
	g_shown = on;
}

} // namespace rv::debug
