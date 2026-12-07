#pragma once

#include "graph.hpp"
#include <string>

/**
 * @file files.hpp
 * @brief Reading Turtle files into a graph, and following rdfs:seeAlso
 */

namespace rv::lv2::ttl {

constexpr const char* RDFS_SEE_ALSO =
	"http://www.w3.org/2000/01/rdf-schema#seeAlso";

/**
 * @brief Read and parse a Turtle file into the graph
 *
 * @param path the file's absolute path (UTF-8)
 * @param[out] error why it failed: "cannot open", or file:line:col: message
 * @return false if the file could not be read or has a syntax error; the
 * triples before the error stay in the graph
 */
bool load_file(
	graph_t& g, const std::string& path, std::string* error = nullptr);

/**
 * @brief Read the documents a node points to with rdfs:seeAlso, and theirs
 *
 * Only local files under `dir` are read: an LV2 bundle's own files, never
 * another bundle's or a web resource
 *
 * @param subject the node whose description continues in other files
 * @param dir the IRI files must start with (see iri_dir), empty for any
 * @param[out] errors one line per file that failed
 * @return the number of files read
 */
size_t follow_see_also(graph_t& g, const term_t& subject,
	const std::string& dir, std::vector<std::string>* errors = nullptr);

} // namespace rv::lv2::ttl
