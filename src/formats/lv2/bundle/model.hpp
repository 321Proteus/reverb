#pragma once

#include <cmath>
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

	/// lv2:portProperty
	enum prop_t : uint8_t {
		INTEGER = 1,			 ///< lv2:integer
		TOGGLED = 2,			 ///< lv2:toggled
		ENUMERATION = 4,		 ///< lv2:enumeration
		CONNECTION_OPTIONAL = 8, ///< lv2:connectionOptional
		LOGARITHMIC = 16,		 ///< port-props:logarithmic
		/// lv2:isSideChain, or in a group that is pg:sideChainOf another
		SIDE_CHAIN = 32
	};
	uint8_t props = 0;

	/// Control ports: lv2:default, lv2:minimum and lv2:maximum, NaN if unset
	float def = NAN, min = NAN, max = NAN;
	uint32_t min_size = 0; ///< Atom ports: rsz:minimumSize, 0 if unset

	/// Atom ports: atom:supports
	enum supports_t : uint8_t {
		MIDI_EVENTS = 1,  ///< midi:MidiEvent
		TIME_POSITION = 2 ///< time:Position
	};
	uint8_t supports = 0;

	/// Audio ports: pg:group, the group's IRI (or blank node label)
	std::string group;
	/// lv2:designation, the channel in its group
	enum channel_t : uint8_t { CH_OTHER, LEFT, RIGHT };
	channel_t channel = CH_OTHER;

	bool has(prop_t p) const { return (props & p) != 0; }
	bool takes(supports_t s) const { return (supports & s) != 0; }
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

	// For hosting, not stored by REverb
	std::string name;				   ///< doap:name
	std::string main_input;			   ///< pg:mainInput, a port group
	std::string main_output;		   ///< pg:mainOutput, a port group
	std::vector<std::string> required; ///< lv2:requiredFeature
	std::vector<std::string> optional; ///< lv2:optionalFeature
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
