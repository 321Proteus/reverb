#include "graph.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <locale>
#include <sstream>

namespace rv::lv2::ttl {

static std::string node_key(const term_t& t) {
	return (t.kind == term_t::BLANK ? "_:" : "<") + t.value;
}

void graph_t::add(triple_t t) {
	const std::string key = node_key(t.s);

	auto range = by_subject_.equal_range(key);
	for (auto it = range.first; it != range.second; ++it) {
		const triple_t& o = triples_[it->second];
		if (o.p == t.p && o.o == t.o) return;
	}

	by_subject_.emplace(key, triples_.size());
	triples_.push_back(std::move(t));
}

std::vector<const term_t*> graph_t::objects(
	const term_t& s, const std::string& p) const {
	std::vector<size_t> found;

	auto range = by_subject_.equal_range(node_key(s));
	for (auto it = range.first; it != range.second; ++it) {
		const triple_t& t = triples_[it->second];
		if (t.s == s && t.p.value == p) found.push_back(it->second);
	}

	// equal_range does not keep the insertion order
	std::sort(found.begin(), found.end());

	std::vector<const term_t*> out;
	for (size_t k : found)
		out.push_back(&triples_[k].o);
	return out;
}

const term_t* graph_t::object(const term_t& s, const std::string& p) const {
	const std::vector<const term_t*> o = objects(s, p);
	return o.empty() ? nullptr : o.front();
}

std::vector<const term_t*> graph_t::subjects(
	const std::string& p, const term_t& o) const {
	std::vector<const term_t*> out;
	for (const triple_t& t : triples_)
		if (t.p.value == p && t.o == o) out.push_back(&t.s);
	return out;
}

bool graph_t::has(
	const term_t& s, const std::string& p, const term_t& o) const {
	auto range = by_subject_.equal_range(node_key(s));
	for (auto it = range.first; it != range.second; ++it) {
		const triple_t& t = triples_[it->second];
		if (t.s == s && t.p.value == p && t.o == o) return true;
	}
	return false;
}

bool graph_t::is_a(const term_t& s, const std::string& type) const {
	return has(s, ns::RDF_TYPE, term_t::iri(type));
}

std::vector<const term_t*> graph_t::list(const term_t& head) const {
	std::vector<const term_t*> out;
	const term_t* n = &head;

	// A cycle would never reach rdf:nil
	for (size_t k = 0; k <= triples_.size(); k++) {
		if (n->is_iri() && n->value == ns::RDF_NIL) break;

		const term_t* first = object(*n, ns::RDF_FIRST);
		const term_t* rest = object(*n, ns::RDF_REST);
		if (first == nullptr || rest == nullptr) break;

		out.push_back(first);
		n = rest;
	}
	return out;
}

std::string graph_t::new_doc() {
	// ':' cannot appear in a blank node label, so no clash with the document's
	return std::to_string(++docs_) + ":";
}

bool as_int(const term_t& t, long long& v) {
	if (!t.is_literal() || t.value.empty()) return false;

	errno = 0;
	char* end = nullptr;
	const long long n = std::strtoll(t.value.c_str(), &end, 10);
	if (errno != 0 || *end != '\0') return false;

	v = n;
	return true;
}

bool as_double(const term_t& t, double& v) {
	if (!t.is_literal() || t.value.empty()) return false;

	// strtod reads 0,5 in some locales; Turtle numbers always use a dot
	std::istringstream in(t.value);
	in.imbue(std::locale::classic());

	double d;
	if (!(in >> d) || in.peek() != EOF) return false;

	v = d;
	return true;
}

std::string local_name(const std::string& iri) {
	const size_t k = iri.find_last_of("#/");
	return k == std::string::npos ? iri : iri.substr(k + 1);
}

} // namespace rv::lv2::ttl
