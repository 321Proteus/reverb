#pragma once

#include "graph.hpp"
#include <string>
#include <string_view>

/**
 * @file parser.hpp
 * @brief A Turtle (RDF 1.1) reader, for the description files of LV2 bundles
 *
 * Reads the whole grammar:
 * - @prefix / @base and their SPARQL forms,
 * - relative IRIs,
 * - prefixed names,
 * - ';' and ',' lists,
 * - blank nodes ([ ... ] and _:x),
 * - collections and string, numeric and boolean literals.
 * It does not check what the grammar allows without needing it (character
 * classes in names, IRI syntax): what LV2 tools write reads the same either way
 */

namespace rv::lv2::ttl {

/** @brief Where and why a document failed to parse */
struct parse_error_t {
	int line = 0;
	int col = 0;
	std::string msg;
};

/**
 * @brief Parse one Turtle document into a graph
 *
 * @param text the document
 * @param base the document's IRI, which relative IRIs resolve against
 * @param g the graph to add the triples to
 * @param[out] err the first syntax error
 * @return false on a syntax error; the triples before it stay in the graph
 */
bool parse(std::string_view text, const std::string& base, graph_t& g,
	parse_error_t* err = nullptr);

} // namespace rv::lv2::ttl
