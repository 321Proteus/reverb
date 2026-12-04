#pragma once

#include "descriptor.hpp"
#include <pro.h>
#include <vector>

/**
 * @file bundle.hpp
 * @brief The LV2 bundle of the binary, covering its manifest.ttl, the plugins
 * and UIs it describes, and their ports
 *
 * A bundle is a folder: manifest.ttl names the binaries and the Turtle files
 * describing each plugin and UI (rdfs:seeAlso). The host reads the ports
 * from there, never from the binary, so the port indices connect_port gets
 * mean something only with the bundle.
 *
 * Only this binary's descriptions are read. Other binaries are listed for the
 * report, to be opened in their own databases. What was read is stored in the
 * database, for when the files are no longer there.
 */

namespace rv::lv2 {

/** @brief A port, as the plugin's Turtle describes it */
struct port_t {
	uint32 index = 0;
	qstring symbol; ///< lv2:symbol, a C identifier
	qstring name;	///< lv2:name, for the user

	enum dir_t : uchar { DIR_NONE, IN, OUT };
	dir_t dir = DIR_NONE;

	enum kind_t : uchar { OTHER, AUDIO, CONTROL, CV, ATOM, EVENT };
	kind_t kind = OTHER;
};

/** @brief A plugin or UI of the manifest: a subject with a binary */
struct subject_t {
	qstring uri;
	bool is_ui = false;
	qstring binary;	   ///< the file name
	qstring ui_class;  ///< UIs: the toolkit class, "WindowsUI", "X11UI"
	bool ours = false; ///< described by this binary

	// Only for this binary's subjects
	qstrvec_t uis;			   ///< plugins: their ui:ui
	qstring plugin;			   ///< UIs: the plugin whose ui:ui names it
	std::vector<port_t> ports; ///< a plugin's, or a UI's plugin's
};

/** @brief What was read of the bundle */
struct bundle_t {
	bool found = false;
	bool stored = false; ///< loaded from the database, the files are gone
	qstring manifest;	 ///< path
	std::vector<subject_t> subjects;
	qstrvec_t files;	///< Turtle files read, relative to the bundle
	qstrvec_t warnings; ///< for the report
};

/**
 * @brief Finds the manifest before the analysis starts.
 * Searches next to the binary when it names the binary, then the one picked
 * last time, else asks for it. Doesn't work in batch mode
 */
void prepare_bundle();

/**
 * @brief Reads the manifest prepare_bundle found, and checks it against the
 * descriptors the scan found. Uses the stored bundle when the files are gone
 */
void read_bundle(
	const std::vector<desc_t>& plugins, const std::vector<desc_t>& uis);

/** @brief The bundle read_bundle read. bundle_t.found is false without one */
const bundle_t& bundle();

/** @brief The subject of the current binary with the URI, or nullptr */
const subject_t* bundle_subject(const qstring& uri);

/** @brief Creates the "LV2 bundle" report section */
void label_bundle();

} // namespace rv::lv2
