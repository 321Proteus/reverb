#pragma once

#include <string>

/**
 * @file term.hpp
 * @brief RDF terms and triples, as read from the Turtle files of an LV2 bundle
 */

namespace rv::lv2::ttl {

/** @brief An IRI, a blank node or a literal */
struct term_t {
	enum kind_t : unsigned char { NONE, IRI, BLANK, LITERAL };

	kind_t kind = NONE;

	/** The absolute IRI, the blank node label, or the literal's lexical form */
	std::string value;

	/** Literals: the datatype IRI, empty for a plain string */
	std::string datatype;

	/** Literals: the language tag, without the @ */
	std::string lang;

	bool is_iri() const { return kind == IRI; }
	bool is_blank() const { return kind == BLANK; }
	bool is_literal() const { return kind == LITERAL; }

	/** IRIs and blank nodes, the terms that can be a subject */
	bool is_node() const { return kind == IRI || kind == BLANK; }

	bool operator==(const term_t& o) const {
		return kind == o.kind && value == o.value && datatype == o.datatype &&
			   lang == o.lang;
	}
	bool operator!=(const term_t& o) const { return !(*this == o); }

	static term_t iri(std::string v) { return { IRI, std::move(v), {}, {} }; }
	static term_t blank(std::string v) {
		return { BLANK, std::move(v), {}, {} };
	}
	static term_t literal(std::string v, std::string type = {}) {
		return { LITERAL, std::move(v), std::move(type), {} };
	}
};

/** @brief One statement: subject, predicate, object */
struct triple_t {
	term_t s, p, o;
};

/** @brief The IRIs the parser itself produces */
namespace ns {
constexpr const char* RDF = "http://www.w3.org/1999/02/22-rdf-syntax-ns#";
constexpr const char* RDF_TYPE =
	"http://www.w3.org/1999/02/22-rdf-syntax-ns#type";
constexpr const char* RDF_FIRST =
	"http://www.w3.org/1999/02/22-rdf-syntax-ns#first";
constexpr const char* RDF_REST =
	"http://www.w3.org/1999/02/22-rdf-syntax-ns#rest";
constexpr const char* RDF_NIL =
	"http://www.w3.org/1999/02/22-rdf-syntax-ns#nil";

constexpr const char* XSD_INTEGER = "http://www.w3.org/2001/XMLSchema#integer";
constexpr const char* XSD_DECIMAL = "http://www.w3.org/2001/XMLSchema#decimal";
constexpr const char* XSD_DOUBLE = "http://www.w3.org/2001/XMLSchema#double";
constexpr const char* XSD_BOOLEAN = "http://www.w3.org/2001/XMLSchema#boolean";
} // namespace ns

} // namespace rv::lv2::ttl
