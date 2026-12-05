#pragma once

#include <cstdint>
#include <string>
#include <vector>

/**
 * @file model.hpp
 * @brief What an LV2 bundle describes: the plugins and UIs of its manifest.ttl
 * and their ports. Shared by REverb and reverb-minihost, without the IDA SDK
 *
 * A bundle is a folder: manifest.ttl names the binaries and the Turtle files
 * describing each plugin and UI (rdfs:seeAlso). The host reads the ports
 * from there, never from the binary, so the port indices connect_port gets
 * mean something only with the bundle.
 */

namespace rv::lv2 {

/** @brief A port, as the plugin's Turtle describes it */
struct port_t {
	uint32_t index = 0;
	std::string symbol; ///< lv2:symbol, a C identifier
	std::string name;	///< lv2:name, for the user

	enum dir_t : uint8_t { DIR_NONE, IN, OUT };
	dir_t dir = DIR_NONE;

	enum kind_t : uint8_t { OTHER, AUDIO, CONTROL, CV, ATOM, EVENT };
	kind_t kind = OTHER;
};

/** @brief A plugin or UI of the manifest: a subject with a binary */
struct subject_t {
	std::string uri;
	bool is_ui = false;
	std::string binary;	  ///< the file name
	std::string ui_class; ///< UIs: the toolkit class, "WindowsUI", "X11UI"
	bool ours = false;	  ///< in the binary being read

	// Only for the subjects of the binary being read
	std::vector<std::string> uis; ///< plugins: their ui:ui
	std::string plugin;			  ///< UIs: the plugin whose ui:ui names it
	std::vector<port_t> ports;	  ///< a plugin's, or a UI's plugin's
};

/** @brief What was read of the bundle */
struct bundle_t {
	bool found = false;
	bool stored = false;  ///< loaded from the database, the files are gone
	std::string manifest; ///< path
	std::vector<subject_t> subjects;
	std::vector<std::string> files;	   ///< Turtle files read, relative to
									   ///< the bundle
	std::vector<std::string> warnings; ///< for the report
	std::vector<std::string> notes;	   ///< for the log only, not stored
};

} // namespace rv::lv2
