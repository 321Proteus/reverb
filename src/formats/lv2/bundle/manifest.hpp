#pragma once

#include "model.hpp"
#include <set>
#include <string>

/**
 * @file manifest.hpp
 * @brief Reading an LV2 bundle's manifest.ttl and the Turtle files it points
 * to, for one of the bundle's binaries
 */

namespace rv::lv2 {

/**
 * @brief Whether the manifest at @p manifest names the binary @p binary
 * (a file name, compared without case)
 *
 * @param[out] error why the manifest couldn't be read entirely, if it couldn't
 */
bool names_binary(const std::string& manifest, const std::string& binary,
	std::string* error = nullptr);

/**
 * @brief Reads the manifest at @p manifest into @p out: every subject, and
 * the ports and UIs of those in @p binary
 *
 * Subjects named in @p uris are taken as @p binary's too, for a renamed
 * binary whose descriptors still give them. Files that fail to read go to
 * out.warnings, the subjects taken by URI to out.notes.
 *
 * @return false if nothing could be read
 */
bool read_manifest(const std::string& manifest, const std::string& binary,
	const std::set<std::string>& uris, bundle_t& out);

/**
 * @brief For hosting: fills the features of @p ui (its required and
 * optional ones), read from the manifest at @p manifest and the UI's own
 * Turtle files, which read_manifest() follows only for a UI binary
 *
 * @return false if the manifest couldn't be read
 */
bool read_ui_features(const std::string& manifest, subject_t& ui);

} // namespace rv::lv2
