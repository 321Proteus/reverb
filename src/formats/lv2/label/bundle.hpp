#pragma once

#include "descriptor.hpp"
#include "formats/lv2/bundle/model.hpp"
#include <pro.h>
#include <vector>

/**
 * @file bundle.hpp
 * @brief The LV2 bundle of the database's binary: finding its manifest.ttl,
 * keeping what was read in the database, and the report (see
 * bundle/model.hpp for what a bundle describes)
 *
 * Only this binary's descriptions are read. Other binaries are listed for the
 * report, to be opened in their own databases. What was read is stored in the
 * database, for when the files are no longer there.
 */

namespace rv::lv2 {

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
