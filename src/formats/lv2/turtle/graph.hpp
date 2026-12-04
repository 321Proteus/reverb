#pragma once

#include "term.hpp"
#include <deque>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @file graph.hpp
 * @brief The statements of one or more Turtle documents, and lookups on them
 */

namespace rv::lv2::ttl {

/**
 * @brief A set of triples, merged from the documents parsed into it
 *
 * Blank nodes stay distinct between documents: each document gets its own
 * label prefix (see new_doc). Term pointers from the lookups stay valid while
 * more documents are added
 */
class graph_t {
public:
	/** @brief Add a triple, unless the graph has it already */
	void add(triple_t t);

	const std::deque<triple_t>& triples() const { return triples_; }
	size_t size() const { return triples_.size(); }

	/** @brief The objects of (s, p, *), in document order */
	std::vector<const term_t*> objects(
		const term_t& s, const std::string& p) const;

	/** @brief The first object of (s, p, *), or nullptr */
	const term_t* object(const term_t& s, const std::string& p) const;

	/** @brief The subjects of (*, p, o) */
	std::vector<const term_t*> subjects(
		const std::string& p, const term_t& o) const;

	/** @brief True if the graph has (s, p, o) */
	bool has(const term_t& s, const std::string& p, const term_t& o) const;

	/** @brief True if the graph has (s, rdf:type, type) */
	bool is_a(const term_t& s, const std::string& type) const;

	/** @brief The items of an RDF collection, ( a b c ) in Turtle */
	std::vector<const term_t*> list(const term_t& head) const;

	/** @brief The blank node label prefix for the next document */
	std::string new_doc();

	/**
	 * @brief Note a document as read
	 *
	 * @param iri the document's IRI
	 * @return false if it was read before
	 */
	bool mark_loaded(const std::string& iri) {
		return loaded_.insert(iri).second;
	}

	/** @brief The IRIs of the documents read */
	const std::set<std::string>& loaded() const { return loaded_; }

private:
	std::deque<triple_t> triples_; // stable references
	std::unordered_multimap<std::string, size_t> by_subject_;
	std::set<std::string> loaded_;
	unsigned docs_ = 0;
};

/** @brief An integer literal's value (xsd:integer, or any literal that reads as
 * one) */
bool as_int(const term_t& t, long long& v);

/** @brief A numeric literal's value */
bool as_double(const term_t& t, double& v);

/** @brief The part of an IRI after the last '#' or '/': lv2core#AudioPort ->
 * AudioPort */
std::string local_name(const std::string& iri);

} // namespace rv::lv2::ttl
