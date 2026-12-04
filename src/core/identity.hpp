#pragma once

/**
 * @file identity.hpp
 * @brief The host identity values the minihost can show to a plugin, shared
 * by the plugin (settings, arguments) and the minihost (arguments, help, log)
 *
 * Adding one is an entry here, its use in the minihost, and a netnode index
 * in src/debugger/settings.cpp.
 */
namespace rv::spoof {

enum Field {
	NAME,
	VENDOR,
	VERSION,
	EXECUTABLE, ///< The path the minihost runs as: IDA makes it a link
	COUNT
};

struct field_t {
	const char* flag; ///< The minihost's argument; null if IDA applies it
	const char* arg;  ///< The argument's value in --help
	const char* label;
	const char* fallback; ///< The minihost's own value
	const char* hint;	  ///< Where the plugin sees it (no colons: IDA forms)
	int max;			  ///< Characters in the settings field
};

inline constexpr field_t FIELDS[COUNT] = {
	{ "--host-name", "S", "Host name", "reverb-minihost",
		"VST2 product string, VST3 IHostApplication getName, clap_host name",
		256 },
	{ "--host-vendor", "S", "Host vendor", "REverb",
		"VST2 vendor string, clap_host vendor", 256 },
	{ "--host-version", "V", "Host version", "1.0",
		"Dotted, e.g. 12.1.5 (VST2 gets it as 12150), clap_host version", 64 },
	{ nullptr, "PATH", "Executable path", "reverb-minihost",
		"The path the minihost runs as, e.g. Ableton Live 11 Suite.app/"
		"Contents/MacOS/Live or REAPER.exe. JUCE tells hosts apart by it. "
		"IDA links it to the minihost in its user directory (reverb/hosts), "
		"or tells what to run on a remote target",
		1024 },
};

} // namespace rv::spoof
