#pragma once

#include <string>

/**
 * @file iri.hpp
 * @brief Resolving relative IRIs, and converting between file paths and
 * file: IRIs
 */

namespace rv::lv2::ttl {

/**
 * @brief Resolve a reference against a base IRI (RFC 3986, section 5.2)
 *
 * <manifest.ttl> in file:///b/x.lv2/plugin.ttl -> file:///b/x.lv2/manifest.ttl
 *
 * @param base an absolute IRI
 * @param ref an absolute or relative reference
 * @return the absolute IRI
 */
std::string resolve_iri(const std::string& base, const std::string& ref);

/** @brief True if the reference starts with a scheme ("http:", "file:") */
bool has_scheme(const std::string& ref);

/**
 * @brief The file: IRI of an absolute path
 *
 * Windows paths use forward slashes: C:\\a b\\x.ttl -> file:///C:/a%20b/x.ttl
 */
std::string file_iri(const std::string& path);

/**
 * @brief The local path of a file: IRI, percent-decoded
 *
 * @param[out] path /b/x.lv2/a.ttl, or C:/b/x.lv2/a.ttl on Windows
 * @return false if not a local file: IRI
 */
bool iri_file_path(const std::string& iri, std::string& path);

/** @brief The IRI without its last path segment: file:///b/x.lv2/a.ttl ->
 * file:///b/x.lv2/ */
std::string iri_dir(const std::string& iri);

} // namespace rv::lv2::ttl
