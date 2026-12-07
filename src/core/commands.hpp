#pragma once

/**
 * @file commands.hpp
 * @brief The minihost's commands, shared by the minihost (help, usage
 * messages, --help) and the plugin (the REverb command line's completion)
 *
 * A command is still handled in handle_command() (src/minihost/main.cpp);
 * this says what it is and how it's written.
 */
#include <cstddef>
#include <cstring>

namespace rv::cmd {

/// A keyword and what it does
struct word_t {
	const char* text;
	const char* hint;
};

struct command_t {
	const char* name;
	const char* group;	 ///< A heading in 'help'
	const char* syntax;	 ///< How it's written
	const char* what;	 ///< One line
	const char* details; ///< More lines for 'help NAME', or null
	const word_t* words; ///< Keywords its first argument may be, or null
	size_t word_count;
};

inline constexpr word_t TARGETS[] = {
	{ "main", "the main input" },
	{ "side", "the sidechain" },
};

inline constexpr word_t SIGNALS[] = {
	{ "sine", "sine[:LEN_MS[:HZ[:DBFS]]], default sine:1000:440:-12" },
	{ "impulse", "impulse[:LEN_MS[:DBFS]], default impulse:1000:0" },
	{ "noise", "noise[:LEN_MS[:DBFS]], default noise:1000:-12" },
	{ "silence", "stop at once" },
};

inline constexpr word_t NOTE_WORDS[] = { { "off", "stop the note" } };
inline constexpr word_t GUI_WORDS[] = { { "close", "close the editor" } };
inline constexpr word_t MUTE_WORDS[] = { { "toggle", "mute or unmute" } };

#define RV_WORDS(a) a, sizeof(a) / sizeof(a[0])

inline constexpr command_t COMMANDS[] = {
	{ "info", "Running", "info",
		"the plugin, the engine, the input and the "
		"audio output",
		nullptr, nullptr, 0 },
	{ "play", "Running", "play", "run blocks until paused (ends step mode)",
		nullptr, nullptr, 0 },
	{ "pause", "Running", "pause", "stop running blocks", nullptr, nullptr, 0 },
	{ "blocks", "Running", "blocks N", "run N blocks and pause", nullptr,
		nullptr, 0 },
	{ "next", "Running", "next",
		"go on to the next lifecycle phase (step mode)",
		"The phases: load, entry, create, init, (controller, state,) "
		"activate, start, process, editor, stop, deactivate, unload",
		nullptr, 0 },
	{ "run", "Running", "run", "end step mode", nullptr, nullptr, 0 },
	{ "quit", "Running", "quit", "unload the plugin and end the minihost",
		nullptr, nullptr, 0 },
	{ "params", "The plugin", "params [PART OF A NAME]",
		"list the parameters, or those whose name has the text", nullptr,
		nullptr, 0 },
	{ "set", "The plugin", "set <INDEX|#ID|NAME> <0..1>",
		"set a parameter (normalized)",
		"By its index in 'params', its id after #, or its name (spaces "
		"allowed)",
		nullptr, 0 },
	{ "save", "The plugin", "save FILE", "save the plugin's state blob",
		"On the target machine for a remote debugger", nullptr, 0 },
	{ "load", "The plugin", "load FILE", "load a state blob into the plugin",
		"On the target machine for a remote debugger", nullptr, 0 },
	{ "gui", "The plugin", "gui [close]",
		"open or close the plugin's GUI editor", nullptr, RV_WORDS(GUI_WORDS) },

	{ "mute", "Audio output", "mute [toggle]",
		"mute the audio output (or toggle)", nullptr, RV_WORDS(MUTE_WORDS) },
	{ "unmute", "Audio output", "unmute", "unmute the audio output", nullptr,
		nullptr, 0 },
	{ "volume", "Audio output", "volume [DB]",
		"show or set the output volume, -90 to 0 dB", nullptr, nullptr, 0 },

	{ "signal", "Input", "signal [main|side] SPEC",
		"play a signal or a WAV file into an input once",
		"SPEC (fields after a colon are optional):\n"
		"  sine[:LEN_MS[:HZ[:DBFS]]]   default sine:1000:440:-12\n"
		"  impulse[:LEN_MS[:DBFS]]     default impulse:1000:0\n"
		"  noise[:LEN_MS[:DBFS]]       default noise:1000:-12\n"
		"  silence                     no signal (stops other signals)\n"
		"  FILE.wav[:GAIN_DB]          PCM or float, mono or stereo, not\n"
		"                              resampled, gain -120 to +24 dB\n"
		"main is the default. side is every input bus after the first\n"
		"(VST2: channels 3 and up; LV2: the ports marked as sidechain).\n",
		RV_WORDS(TARGETS) },
	{ "note", "Input", "note KEY[:LEN_MS[:VELOCITY]] | note off",
		"play a note, held for half its length",
		"KEY is 0..127 or a name, C4 = 60 (F#3, Bb2, H3 for B3) the default "
		"is C4:1000:0.8",
		RV_WORDS(NOTE_WORDS) },
	{ "loop", "Input", "loop N",
		"play the last signal or note N times in all (0: until endloop)",
		nullptr, nullptr, 0 },
	{ "endloop", "Input", "endloop", "end every loop after its current pass",
		nullptr, nullptr, 0 },

	{ "crash", "Testing", "crash",
		"perform an example plugin crashing behaviour",
		"Asks the plugin for a text through a null pointer", nullptr, 0 },

	{ "help", "Help", "help [COMMAND]", "list the commands, or explain one",
		nullptr, nullptr, 0 },
};

#undef RV_WORDS

/// The command named @p name, or null
inline const command_t* find(const char* name) {
	for (const command_t& c : COMMANDS)
		if (std::strcmp(c.name, name) == 0) return &c;
	return nullptr;
}

} // namespace rv::cmd
