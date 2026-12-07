#include "core/commands.hpp"
#include "audio/audio.hpp"
#include "crash.hpp"
#include "engine.hpp"
#include "formats/host.hpp"
#include "gui/editor.hpp"
#include "gui/gui.hpp"
#include "host.hpp"
#include "params.hpp"
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

using namespace rv;
using namespace rv::host;

static std::atomic<bool> g_quit{ false };
static std::atomic<bool> g_info{ false };
static std::atomic<Engine*> g_engine{ nullptr };
static std::string g_title; // the editor window's

// Commands that call into the plugin run on the main thread: queued by the
// command threads, run by the main loop
static std::mutex g_tasks_mutex;
static std::vector<std::function<void(PluginHost&)>> g_tasks;

static void post_task(std::function<void(PluginHost&)> task) {
	bool on_main = false;
	const char* phase = step_waiting(&on_main);
	if (on_main)
		rv_host_log("Queued: runs once the step before %s goes on", phase);
	std::lock_guard<std::mutex> lock(g_tasks_mutex);
	g_tasks.push_back(std::move(task));
}

static void run_tasks(PluginHost& host) {
	std::vector<std::function<void(PluginHost&)>> tasks;
	{
		std::lock_guard<std::mutex> lock(g_tasks_mutex);
		tasks.swap(g_tasks);
	}
	for (auto& t : tasks)
		t(host);
}

/**
 * @brief Tells the REverb plugin where the main and side clips are, for its
 * controller: "@clip main playing POS FRAMES SOURCE" while one plays (the
 * source last, a path may hold spaces), "@clip main stopped" once it ends.
 * Only what changed is sent, so a paused engine sends nothing.
 */
static void report_progress(const Engine* e) {
	static Engine::Progress last[2];
	for (int t = 0; t < 2; t++) {
		Engine::Progress p =
			e ? e->progress(Engine::Target(t)) : Engine::Progress{};
		Engine::Progress& l = last[t];
		if (p.playing == l.playing && p.pos == l.pos && p.source == l.source)
			continue;

		const char* name = t == Engine::MAIN ? "main" : "side";
		if (p.playing)
			rv_host_status("clip " + std::string(name) + " playing " +
						   std::to_string(p.pos) + " " +
						   std::to_string(p.frames) + " " + p.source);
		else
			rv_host_status("clip " + std::string(name) + " stopped");
		l = std::move(p);
	}
}

static void on_signal(int) { g_quit = true; }

/**
 * @brief The commands (core/commands.hpp): each in its group, or @p only in
 * detail. Empty if there's no such command.
 */
static std::string help_text(const std::string& only) {
	std::string out;
	char line[512];

	if (!only.empty()) {
		const cmd::command_t* c = cmd::find(only.c_str());
		if (c == nullptr) return out;
		std::snprintf(line, sizeof(line), "%s: %s\n", c->syntax, c->what);
		out = line;
		if (c->details) out += std::string(c->details) + "\n";
		return out;
	}

	const char* group = nullptr;
	for (const cmd::command_t& c : cmd::COMMANDS) {
		if (group == nullptr || std::strcmp(group, c.group) != 0) {
			group = c.group;
			out += std::string(group) + ":\n";
		}
		// A long syntax gets a line of its own
		if (std::strlen(c.syntax) > 28)
			std::snprintf(
				line, sizeof(line), "  %s\n  %-28s %s\n", c.syntax, "", c.what);
		else
			std::snprintf(line, sizeof(line), "  %-28s %s\n", c.syntax, c.what);
		out += line;
	}
	out += "'help COMMAND' explains one; quit also takes q or exit, next n, "
		   "info i\n";
	return out;
}

/// Logs @p text line by line
static void log_lines(const std::string& text) {
	for (size_t at = 0; at < text.size();) {
		size_t end = text.find('\n', at);
		if (end == std::string::npos) end = text.size();
		rv_host_log("%s", text.substr(at, end - at).c_str());
		at = end + 1;
	}
}

/// "usage: ..." for command @p name
static void log_usage(const char* name) {
	const cmd::command_t* c = cmd::find(name);
	rv_host_log(
		"usage: %s ('help %s' explains it)", c ? c->syntax : name, name);
}

// The format comes from the caller: the REverb plugin passes what it detected
// in the database (see src/debug/launch.cpp)
static void usage(const char* argv0) {
	std::printf(
		"usage: %s --format F [options] <plugin>\n"
		"  <plugin>     the plugin bundle, or the module itself\n"
		"               (the bundle is found from a binary inside one)\n"
		"  --format F   vst2 | vst3 | clap | lv2\n"
		"  --class N    which plugin of a multi-plugin module (default 0)\n"
		"  --exit       unload once loaded, or once --blocks are run (test)\n"
		"\n"
		"Processing (silent input until 'signal' or 'note', the main output\n"
		"to the default audio device at -12 dB):\n"
		"  --rate HZ        sample rate (default: the audio device's, else "
		"48000)\n"
		"  --block N        frames per block (default 512)\n"
		"  --blocks N       run N blocks, then pause (default: keep playing)\n"
		"  --paused         activate, but don't run blocks until 'play'\n"
		"  --fast           don't pace the blocks in real time (no audio)\n"
		"  --no-audio       don't play the output (the clock paces blocks)\n"
		"  --no-process     stop after creating the instance\n"
		"  --step           wait before each lifecycle phase for 'next': "
		"load,\n"
		"                   entry, create, init, (controller, state,) "
		"activate,\n"
		"                   start, process, editor, stop, deactivate, "
		"unload\n"
		"                   ('run' stops stepping)\n"
		"  --state FILE     load the plugin's state from FILE after init\n"
		"  --no-gui         don't open the plugin's editor ('gui' still does)\n"
		"\n"
		"The host data to show to the plugin:\n",
		argv0);

	for (const spoof::field_t& f : spoof::FIELDS) {
		if (f.flag == nullptr) continue; // IDA's: a link to the minihost
		char opt[32];
		std::snprintf(opt, sizeof(opt), "%s %s", f.flag, f.arg);
		std::printf("  %-16s default %s\n", opt, f.fallback);
	}
	std::printf(
		"  (VST2 gets 1000 for version 1.0, 12150 for 12.1.5; plugins "
		"that read\n"
		"  the executable's path see the one it was started by: run "
		"it through\n"
		"  a link, hard on Linux, to change that)\n"
		"\n"
		"  --connect A  connect to the REverb plugin at A (127.0.0.1:port):\n"
		"               the log goes to IDA, and IDA can send commands\n"
		"  --listen A   for a remote target: wait for the REverb plugin to\n"
		"               connect at A ([ip:]port, every interface by default)\n"
		"  --token T    what the plugin must say first when it connects\n"
		"  --log FILE   also write the log to FILE (the REverb plugin shows "
		"it in IDA's Output window)\n"
		"  -h, --help\n"
		"\n"
		"Commands while running (standard input, or IDA's REverb command "
		"line):\n");
	std::printf("%s", help_text("").c_str());
}

/** @brief Sets the host identity value @p a names; false if none does */
static bool identity_arg(const std::string& a, const char* value) {
	for (int f = 0; f < spoof::COUNT; f++) {
		const char* flag = spoof::FIELDS[f].flag;

		if (flag != nullptr && a == flag) {
			identity()[spoof::Field(f)] = value;
			return true;
		}
	}

	return false;
}

/** @brief mute, unmute, mute toggle and volume */
static void audio_command(Engine* e, const std::string& line) {
	audio::Stream* s = e ? e->stream() : nullptr;
	if (!s) {
		rv_host_log("no audio output (not processing in real time)");
		return;
	}

	if (line == "mute" || line == "unmute" || line == "mute toggle") {
		const bool m = line == "mute toggle" ? !s->muted() : line == "mute";
		s->set_muted(m);
		rv_host_log("audio output %s", m ? "muted" : "unmuted");
		return;
	}

	if (line.size() > 7) {
		char* end = nullptr;
		const double db = std::strtod(line.c_str() + 7, &end);
		if (end == line.c_str() + 7 || *end != 0) {
			log_usage("volume");
			return;
		}
		s->set_volume_db(db);
	}
	rv_host_log("volume %g dB%s", s->volume_db(), s->muted() ? ", muted" : "");
}

/** @brief signal, note, loop and endloop */
static void input_command(Engine* e, const std::string& line) {
	if (!e) {
		rv_host_log("not processing: no input to play");
		return;
	}

	// The command and arguments split at spaces
	std::vector<std::string> w;
	std::vector<size_t> at; // where each starts in line
	for (size_t i = 0; i < line.size();) {
		const size_t sp = line.find(' ', i);
		const size_t end = sp == std::string::npos ? line.size() : sp;
		if (end > i) {
			w.push_back(line.substr(i, end - i));
			at.push_back(i);
		}
		i = end + 1;
	}

	std::string err;
	if (w[0] == "signal") {
		if (w.size() == 1) {
			g_info = true;
			return;
		}

		// The spec is the rest of the line: a file path may hold spaces
		Engine::Target t = Engine::MAIN;
		std::string spec = line.substr(at[1]);
		if (w[1] == "main" || w[1] == "side") {
			t = w[1] == "main" ? Engine::MAIN : Engine::SIDE;
			spec = w.size() > 2 ? line.substr(at[2]) : "";
		}
		while (!spec.empty() && spec.back() == ' ')
			spec.pop_back();
		if (spec.size() >= 2 && spec.front() == '"' && spec.back() == '"')
			spec = spec.substr(1, spec.size() - 2);

		if (spec.empty()) {
			log_usage("signal");
			return;
		}

		if (spec == "silence") {
			e->play(t, nullptr);
			return;
		}

		// Anything but a basic signal is a file (C:\x.wav has a colon too)
		const std::string kind = spec.substr(0, spec.find(':'));
		const bool basic =
			kind == "sine" || kind == "impulse" || kind == "noise";
		if (basic) {
			if (auto c = audio::make_signal(spec, e->sample_rate(), &err))
				e->play(t, std::move(c));
			else
				rv_host_log("%s", err.c_str());
			return;
		}

		std::string path = spec;
		double gain = 0.0;

		const size_t colon = spec.rfind(':');
		const size_t dot = colon == std::string::npos || colon == 0
							   ? std::string::npos
							   : spec.rfind('.', colon - 1);

		const size_t sep = colon == std::string::npos
							   ? std::string::npos
							   : spec.find_last_of("/\\", colon);

		if (colon != std::string::npos && dot != std::string::npos &&
			(sep == std::string::npos || dot > sep)) {
			char* end = nullptr;
			const double g = std::strtod(spec.c_str() + colon + 1, &end);

			if (end != spec.c_str() + colon + 1 && *end == 0) {
				if (g < -120.0 || g > 24.0) {
					rv_host_log("a file's gain is -120 to +24 dB");
					return;
				}
				path = spec.substr(0, colon);
				gain = g;
			}
		}

		if (path.size() >= 2 && path.front() == '"' && path.back() == '"')
			path = path.substr(1, path.size() - 2); // "a b.wav":-6

		if (auto c = audio::load_wav(path, e->sample_rate(), &err, gain))
			e->play(t, std::move(c));
		else
			rv_host_log("%s", err.c_str());

	} else if (w[0] == "note") {
		if (w.size() != 2) {
			log_usage("note");
			return;
		}

		if (w[1] == "off") {
			e->play(Engine::NOTE, nullptr);
			return;
		}

		if (auto c = audio::make_note(w[1], e->sample_rate(), &err))
			e->play(Engine::NOTE, std::move(c));

		else
			rv_host_log("%s", err.c_str());

	} else if (w[0] == "loop") {
		char* end = nullptr;
		const long long n =
			w.size() == 2 ? std::strtoll(w[1].c_str(), &end, 10) : -1;
		if (n < 0 || *end != 0) log_usage("loop");
		else
			e->loop(n);

	} else
		e->end_loop();
}

/**
 * @brief Runs one command, from stdin or the REverb plugin's channel. Replies
 * go through the log, so they reach IDA too.
 */
static void handle_command(const std::string& line) {
	Engine* e = g_engine;

	if (line == "quit" || line == "q" || line == "exit") {
		set_step_mode(false); // nothing waits for a step while quitting
		g_quit = true;

	} else if (line == "next" || line == "n") {
		if (!step_next()) rv_host_log("not waiting at a step");

	} else if (line == "run") {
		set_step_mode(false);
		rv_host_log("step mode off");
	}

	else if (line == "info" || line == "i") {
		// While a step waits, the main thread may be the one waiting: answer
		// here, without calling into the plugin
		if (const char* phase = step_waiting())
			rv_host_log("waiting before %s ('next' to go on)", phase);
		else
			g_info = true;
	}

	else if (line == "play") {
		// Play means go: it also ends step mode
		set_step_mode(false);
		if (e) e->play();
		rv_host_log(e ? "playing" : "step mode off");

	} else if (line == "pause") {
		if (e) e->pause();
		rv_host_log(e ? "paused" : "not processing: nothing to pause");

	} else if (line == "params" || line.rfind("params ", 0) == 0) {
		const std::string filter = line.size() > 7 ? line.substr(7) : "";
		post_task([filter](PluginHost& h) { list_params(h, filter); });

	} else if (line == "set") {
		log_usage("set");

	} else if (line.rfind("set ", 0) == 0) {
		// The value is the last word: a name may hold spaces
		const size_t sp = line.find_last_of(' ');
		const std::string which = line.substr(4, sp > 4 ? sp - 4 : 0);
		char* end = nullptr;
		const double v = std::strtod(line.c_str() + sp + 1, &end);
		if (which.empty() || end == line.c_str() + sp + 1 || *end != 0)
			log_usage("set");
		else
			post_task([which, v](PluginHost& h) { set_param(h, which, v); });

	} else if (line == "save" || line == "load") {
		log_usage(line.c_str());

	} else if (line.rfind("save ", 0) == 0 || line.rfind("load ", 0) == 0) {
		const bool save = line[0] == 's';
		const std::string path = line.substr(5);
		post_task([save, path](PluginHost& h) {
			if (save) save_state_file(h, path);
			else
				load_state_file(h, path);
		});

	} else if (line == "mute" || line == "unmute" || line == "mute toggle" ||
			   line == "volume" || line.rfind("volume ", 0) == 0) {
		audio_command(e, line);

	} else if (line == "signal" || line.rfind("signal ", 0) == 0 ||
			   line.rfind("note ", 0) == 0 || line == "note" ||
			   line.rfind("loop ", 0) == 0 || line == "loop" ||
			   line == "endloop") {
		input_command(e, line);

	} else if (line == "gui" || line == "gui open") {
		post_task([](PluginHost& h) { open_editor_window(h, g_title); });

	} else if (line == "gui close") {
		post_task([](PluginHost& h) { close_editor_window(h); });

	} else if (line == "blocks" || line.rfind("blocks ", 0) == 0) {
		char* end = nullptr;
		const long long n =
			line.size() > 7 ? std::strtoll(line.c_str() + 7, &end, 10) : -1;
		if (n < 1 || *end != 0) log_usage("blocks");
		else if (!e)
			rv_host_log("not processing: no blocks to run");
		else {
			e->run_blocks(n);
			rv_host_log("running %lld blocks", n);
		}

	} else if (line == "crash") {
		post_task([](PluginHost& h) {
			if (h.crash()) rv_host_log("No crash observed");
		});

	} else if (line == "help" || line.rfind("help ", 0) == 0) {
		const std::string which = line.size() > 5 ? line.substr(5) : "";
		const std::string text = help_text(which);
		if (text.empty())
			rv_host_log("no command '%s' ('help' lists them)", which.c_str());
		else
			log_lines(text);

	} else if (!line.empty()) {
		const std::string first = line.substr(0, line.find(' '));
		if (cmd::find(first.c_str()) != nullptr) // known, but written wrong
			log_usage(first.c_str());
		else
			rv_host_log(
				"unknown command '%s' ('help' lists them)", line.c_str());
	}
}
#ifdef _WIN32
static void command_thread() {
	std::string line;
	while (std::getline(std::cin, line))
		handle_command(line);
}
#else

static void command_thread() {
	std::string line;
	char buf[512];
	for (;;) {
		const ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] != '\n') {
				line += buf[i];
				continue;
			}
			if (!line.empty() && line.back() == '\r') line.pop_back();
			handle_command(line);
			line.clear();
		}
	}
	if (!line.empty()) handle_command(line);
}
#endif

int main(int argc, char** argv) {
	std::string path;
	std::optional<Interface> format;
	LoadOptions opts;
	std::string connect_to, listen_at, token, state_file;
	EngineOptions eng;

	bool once = false;
	bool processing = true;
	bool paused = false;
	bool stepping = false;
	bool gui = true;
	bool rate_given = false;
	int64_t blocks = -1; // -1: play

	for (int i = 1; i < argc; ++i) {
		std::string a = argv[i];

		if (a == "-h" || a == "--help") {
			usage(argv[0]);
			return 0;

		} else if (a == "--exit")
			once = true;

		else if (a == "--format" && i + 1 < argc) {
			format = parse_interface(argv[++i]);
			if (!format) {
				std::fprintf(stderr, "unknown format\n");
				return 2;
			}

		} else if (a == "--connect" && i + 1 < argc) {
			connect_to = argv[++i];

		} else if (a == "--listen" && i + 1 < argc) {
			listen_at = argv[++i];

		} else if (a == "--token" && i + 1 < argc) {
			token = argv[++i];

		} else if (a == "--log" && i + 1 < argc) {
			const char* log = argv[++i];
			if (!set_log_file(log))
				std::fprintf(stderr, "can't open the log file %s\n", log);

		} else if (a == "--class" && i + 1 < argc)
			opts.class_index = std::atoi(argv[++i]);

		else if (a == "--rate" && i + 1 < argc) {
			eng.setup.sample_rate = std::atof(argv[++i]);
			rate_given = true;

		} else if (a == "--block" && i + 1 < argc)
			eng.setup.block_size = uint32_t(std::atoi(argv[++i]));

		else if (a == "--blocks" && i + 1 < argc)
			blocks = std::atoll(argv[++i]);

		else if (a == "--paused")
			paused = true;

		else if (a == "--fast")
			eng.realtime = false;

		else if (a == "--no-audio")
			eng.audio = false;

		else if (a == "--no-process")
			processing = false;

		else if (a == "--step")
			stepping = true;

		else if (a == "--no-gui")
			gui = false;

		else if (a == "--state" && i + 1 < argc)
			state_file = argv[++i];

		else if (i + 1 < argc && identity_arg(a, argv[i + 1]))
			i++;

		else if (!a.empty() && a[0] != '-' && path.empty())
			path = a;

		else {
			usage(argv[0]);
			return 2;
		}
	}

	// Like a DAW: the plugin runs at the device's rate, no conversion
	if (!rate_given && eng.audio && eng.realtime)
		if (const double r = audio::device_rate(); r >= 1000)
			eng.setup.sample_rate = r;

	if (path.empty() || eng.setup.sample_rate < 1000 ||
		eng.setup.block_size == 0 || eng.setup.block_size > 65536) {
		usage(argv[0]);
		return 2;
	}
	mark_main_thread();

	// First, so that IDA also gets the log of loading
	if (!connect_to.empty() && !connect_channel(connect_to, handle_command))
		rv_host_log(
			"can't connect to the REverb plugin at %s", connect_to.c_str());
	if (!listen_at.empty() && !listen_channel(listen_at, token, handle_command))
		rv_host_log(
			"can't listen for the REverb plugin at %s", listen_at.c_str());

	const HostModule* module = format ? get_host_module(*format) : nullptr;
	if (module == nullptr) {
		usage(argv[0]);
		return 2;
	}

	opts.bundle_path = bundle_root(path);
	opts.binary_path = resolve_binary(path);
	install_crash_handler(opts.binary_path);

	rv_host_log("pid %d, %s %s", (int)getpid(), get_interface_name(*format),
		opts.binary_path.c_str());

	if (opts.bundle_path != opts.binary_path)
		rv_host_log("bundle: %s", opts.bundle_path.c_str());

	if (const char* dpi = gui::init_process()) rv_host_log("%s", dpi);

	identity().executable = executable_path();
	if (identity().spoofed())
		rv_host_log("host identity: \"%s\" by \"%s\", version %s, running as "
					"%s",
			identity().name.c_str(), identity().vendor.c_str(),
			identity().version.c_str(), identity().executable.c_str());

	{
		const size_t sep = opts.bundle_path.find_last_of("/\\");
		g_title =
			opts.bundle_path.substr(sep == std::string::npos ? 0 : sep + 1) +
			" - reverb-minihost";
	}

	// Commands are read from the start: in step mode, 'next' releases load
	std::signal(SIGINT, on_signal);
	std::signal(SIGTERM, on_signal);
	if (!once || stepping) std::thread(command_thread).detach();
	set_step_mode(stepping);

	step("load");
	SharedLib lib;
	std::string err;
	if (!lib.open(opts.binary_path, err)) {
		rv_host_log("failed to load module: %s", err.c_str());
		return 1;
	}

	auto host = module->create();
	if (!host->load(lib, opts)) {
		rv_host_log("load failed");
		host->unload();
		return 1;
	}

	host->describe();
	install_crash_handler(opts.binary_path); // a plugin may have put its own

	// Before activation, as a host restoring a project does
	if (!state_file.empty() && !g_quit) {
		step("state");
		load_state_file(*host, state_file);
	}

	// --exit without --blocks is just load and unload
	std::unique_ptr<Engine> engine;

	if (processing && !g_quit && !(once && blocks < 0)) {
		engine = std::make_unique<Engine>(*host, eng);
		if (!engine->start()) engine.reset();
	}

	if (engine) {
		if (paused) engine->pause();
		else if (blocks >= 0)
			engine->run_blocks(blocks);
		else
			engine->play();
		g_engine = engine.get();
	}

	// Once processing runs, as a DAW opens it after inserting the plugin
	if (gui && !once && !g_quit) {
		step("editor");
		if (!g_quit) open_editor_window(*host, g_title);
	}

	if (once && engine) {
		// Until the blocks are run, still servicing the main thread
		while (engine->busy() && !g_quit) {
			host->idle();
			run_tasks(*host);
			log_edits(*host);
			pump_main_thread(10);
		}
		engine->describe();

	} else if (!once) {
		rv_host_log("plugin is alive (pid %d): 'help' lists the commands",
			(int)getpid());

		while (!g_quit) {
			host->idle();
			run_tasks(*host);
			log_edits(*host);
			editor_window_tick(*host);
			report_progress(engine.get());
			if (g_info.exchange(false)) {
				host->describe();
				if (engine) engine->describe();
			}
			// An editor's idle calls come with each pass
			pump_main_thread(editor_window_open() ? 15 : 50);
		}
	}

	close_editor_window(*host);

	g_engine = nullptr;
	if (engine) engine->stop();
	engine.reset();

	step("unload");
	rv_host_log("unloading");
	host->unload();
	host.reset();

	return 0;
}
