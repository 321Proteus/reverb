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

/// One IDA completion
struct completion_t {
	qstring text, hint, doc;
};

/// The completions of a line and the part of it they replace
struct completions_t {
	qvector<completion_t> entries;
	size_t max = 0;
	int match_start = -1, match_end = -1;

	bool full() const { return entries.size() >= max; }
	completion_t& add() { return entries.push_back(); }
};

void add_matches(completions_t* out, const word_t* list, size_t count,
	const qstring& prefix) {

	for (size_t i = 0; i < count; i++) {
		if (out->full()) return;
		const word_t& w = list[i];
		if (qstrncmp(w.text, prefix.c_str(), prefix.length()) != 0) continue;
		completion_t& c = out->add();
		c.text = w.text;
		c.hint = w.hint;
	}
}

template <size_t N>
void add_matches(
	completions_t* out, const word_t (&list)[N], const qstring& prefix) {
	add_matches(out, list, N, prefix);
}

/// The command names: the syntax and what it does as the hint
void add_commands(completions_t* out, const qstring& prefix) {
	for (const cmd::command_t& c : cmd::COMMANDS) {
		if (out->full()) return;
		if (qstrncmp(c.name, prefix.c_str(), prefix.length()) != 0) continue;
		completion_t& e = out->add();
		e.text = c.name;
		e.hint.sprnt("%s: %s", c.syntax, c.what);
		if (c.details) e.doc = c.details;
	}
}

/// The completions of @p line at @p x (a code point index: the commands are
/// ASCII)
void complete(completions_t* out, const char* line, int x) {
	const qstring all(line);
	const qstring before = all.substr(0, size_t(x));
	const size_t sp = before.rfind(' ');
	const size_t start = sp == qstring::npos ? 0 : sp + 1;
	const qstring prefix = before.substr(start);
	const qstrvec_t prev = words(before.substr(0, start));

	out->match_start = int(start);
	out->match_end = x;

	if (prev.empty()) {
		add_commands(out, prefix);

	} else if (prev[0] == "signal") {
		if (prev.size() == 1) add_matches(out, cmd::TARGETS, prefix);
		if (prev.size() == 1 ||
			(prev.size() == 2 && (prev[1] == "main" || prev[1] == "side")))
			add_matches(out, cmd::SIGNALS, prefix);

	} else if (prev.size() == 1) {
		if (prev[0] == "help") add_commands(out, prefix);
		else if (const cmd::command_t* c = cmd::find(prev[0].c_str());
			c != nullptr && c->words != nullptr)
			add_matches(out, c->words, c->word_count, prefix);
	}
}

#if IDA_SDK_VERSION >= 940
bool idaapi find_completions_ex(
	cli_completions_t* out, const char* line, int x, size_t max_results) {
	completions_t c;
	c.max = max_results;
	complete(&c, line, x);

	out->clear();
	out->match_start = c.match_start;
	out->match_end = c.match_end;
	for (completion_t& e : c.entries) {
		cli_completion_t& o = out->entries.push_back();
		o.text.swap(e.text);
		o.hint.swap(e.hint);
		o.doc.swap(e.doc);
	}

	return !out->empty();
}
#else
bool idaapi find_completions(qstrvec_t* out_completions, qstrvec_t* out_hints,
	qstrvec_t* out_docs, int* out_match_start, int* out_match_end,
	const char* line, int x) {
	completions_t c;
	c.max = 256;
	complete(&c, line, x);

	out_completions->clear();
	out_hints->clear();
	out_docs->clear();
	for (completion_t& e : c.entries) {
		out_completions->push_back().swap(e.text);
		out_hints->push_back().swap(e.hint);
		out_docs->push_back().swap(e.doc);
	}
	*out_match_start = c.match_start;
	*out_match_end = c.match_end;
	return !out_completions->empty();
}
#endif

const cli_t kCli = {
	sizeof(cli_t),
	0,
	"REverb",
	"REverb - reverb-minihost commands",
	"Enter a reverb-minihost command ('help' lists them, Tab completes)",
	execute_line,
	nullptr, // keydown
#if IDA_SDK_VERSION >= 940
	nullptr, // find_completions, deprecated
	find_completions_ex,
#else
	find_completions,
#endif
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
