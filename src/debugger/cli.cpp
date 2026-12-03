/**
 * @file cli.cpp
 * @brief The "REverb" command line in the Output window, next to IDC and
 * Python. Lines go to the minihost over the channel, and its replies come back
 * through its log.
 */
#include "cli.hpp"
#include "channel.hpp"
#include "core/commands.hpp"
#include "core/log.hpp"
#include <dbg.hpp>
#include <kernwin.hpp>

namespace rv::debug {

namespace {

using cmd::word_t;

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

void add_matches(cli_completions_t* out, const word_t* list, size_t count,
	const qstring& prefix, size_t max) {

	for (size_t i = 0; i < count; i++) {
		if (out->size() >= max) return;
		const word_t& w = list[i];
		if (qstrncmp(w.text, prefix.c_str(), prefix.length()) != 0) continue;
		cli_completion_t& c = out->entries.push_back();
		c.text = w.text;
		c.hint = w.hint;
	}
}

template <size_t N>
void add_matches(cli_completions_t* out, const word_t (&list)[N],
	const qstring& prefix, size_t max) {
	add_matches(out, list, N, prefix, max);
}

/// The command names: the syntax and what it does as the hint
void add_commands(
	cli_completions_t* out, const qstring& prefix, size_t max) {
	for (const cmd::command_t& c : cmd::COMMANDS) {
		if (out->size() >= max) return;
		if (qstrncmp(c.name, prefix.c_str(), prefix.length()) != 0) continue;
		cli_completion_t& e = out->entries.push_back();
		e.text = c.name;
		e.hint.sprnt("%s: %s", c.syntax, c.what);
		if (c.details) e.doc = c.details;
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
		add_commands(out, prefix, max_results);

	} else if (prev[0] == "signal") {
		if (prev.size() == 1) add_matches(out, cmd::TARGETS, prefix, max_results);
		if (prev.size() == 1 ||
			(prev.size() == 2 && (prev[1] == "main" || prev[1] == "side")))
			add_matches(out, cmd::SIGNALS, prefix, max_results);

	} else if (prev.size() == 1) {
		if (prev[0] == "help") add_commands(out, prefix, max_results);
		else if (const cmd::command_t* c = cmd::find(prev[0].c_str());
				 c != nullptr && c->words != nullptr)
			add_matches(out, c->words, c->word_count, prefix, max_results);
	}

	return !out->empty();
}

const cli_t kCli = {
	sizeof(cli_t),
	0,
	"REverb",
	"REverb - reverb-minihost commands",
	"Enter a reverb-minihost command ('help' lists them, Tab completes)",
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
