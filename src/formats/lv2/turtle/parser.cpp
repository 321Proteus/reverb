#include "parser.hpp"
#include "iri.hpp"
#include <cstring>
#include <map>

namespace rv::lv2::ttl {

namespace {

bool is_alpha(int c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool is_digit(int c) { return c >= '0' && c <= '9'; }
bool is_hex(int c) {
	return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// PN_CHARS, with any non-ASCII byte allowed (UTF-8 is not decoded)
bool is_name(int c) {
	return is_alpha(c) || is_digit(c) || c == '_' || c == '-' || c >= 0x80;
}

int hex_value(int c) {
	if (is_digit(c)) return c - '0';
	return (c | 0x20) - 'a' + 10;
}

void put_utf8(std::string& out, unsigned long cp) {
	if (cp < 0x80) out += char(cp);
	else if (cp < 0x800) {
		out += char(0xc0 | (cp >> 6));
		out += char(0x80 | (cp & 0x3f));
	} else if (cp < 0x10000) {
		out += char(0xe0 | (cp >> 12));
		out += char(0x80 | ((cp >> 6) & 0x3f));
		out += char(0x80 | (cp & 0x3f));
	} else {
		out += char(0xf0 | (cp >> 18));
		out += char(0x80 | ((cp >> 12) & 0x3f));
		out += char(0x80 | ((cp >> 6) & 0x3f));
		out += char(0x80 | (cp & 0x3f));
	}
}

class parser_t {
public:
	parser_t(std::string_view text, const std::string& base, graph_t& g)
		: s_(text), base_(base), g_(g), blank_(g.new_doc()) {
		if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) i_ = 3; // UTF-8 BOM
	}

	bool run() {
		for (;;) {
			ws();
			if (eof()) return true;
			if (!statement()) return false;
		}
	}

	const parse_error_t& error() const { return err_; }

private:
	std::string_view s_;
	size_t i_ = 0;
	int line_ = 1;
	size_t line_start_ = 0;

	std::string base_;
	std::map<std::string, std::string> prefixes_;

	graph_t& g_;
	std::string blank_; // this document's blank node label prefix
	unsigned anon_ = 0;

	parse_error_t err_;

	// -- Characters --

	bool eof() const { return i_ >= s_.size(); }

	int peek(size_t k = 0) const {
		return i_ + k < s_.size() ? (unsigned char)s_[i_ + k] : -1;
	}

	void adv(size_t n = 1) {
		for (; n > 0 && !eof(); n--, i_++) {
			if (s_[i_] == '\n') {
				line_++;
				line_start_ = i_ + 1;
			}
		}
	}

	// Whitespace and # comments
	void ws() {
		while (!eof()) {
			const int c = peek();
			if (c == ' ' || c == '\t' || c == '\r' || c == '\n') adv();
			else if (c == '#') {
				while (!eof() && peek() != '\n')
					adv();
			} else
				break;
		}
	}

	bool fail(std::string msg) {
		err_.line = line_;
		err_.col = int(i_ - line_start_) + 1;
		err_.msg = std::move(msg);
		return false;
	}

	bool expect(char c) {
		ws();
		if (peek() != c) return fail(std::string("expected '") + c + "'");
		adv();
		return true;
	}

	// A keyword, not the start of a longer name: "a", "true", PREFIX
	bool keyword(const char* w, bool any_case = false) const {
		size_t k = 0;
		for (; w[k] != '\0'; k++) {
			int c = peek(k);
			if (any_case && c >= 'a' && c <= 'z') c -= 'a' - 'A';
			const int want = any_case && w[k] >= 'a' && w[k] <= 'z'
								 ? w[k] - ('a' - 'A')
								 : w[k];
			if (c != want) return false;
		}
		// "true." ends a statement, a.b:x is a prefixed name
		const int next = peek(k);
		if (next == '.') return !is_name(peek(k + 1)) && peek(k + 1) != ':';
		return !is_name(next) && next != ':';
	}

	// -- Terms --

	void emit(const term_t& s, const term_t& p, const term_t& o) {
		g_.add({ s, p, o });
	}

	term_t fresh() {
		return term_t::blank(blank_ + "#" + std::to_string(anon_++));
	}

	// \t, \uXXXX, ... after the backslash
	bool escape(std::string& out) {
		adv(); // '\'
		const int c = peek();
		switch (c) {
		case 't':  out += '\t'; break;
		case 'b':  out += '\b'; break;
		case 'n':  out += '\n'; break;
		case 'r':  out += '\r'; break;
		case 'f':  out += '\f'; break;
		case '"':  out += '"'; break;
		case '\'': out += '\''; break;
		case '\\': out += '\\'; break;
		case 'u':
		case 'U':  return unicode(out, c == 'u' ? 4 : 8);
		default:   return fail("bad escape sequence");
		}
		adv();
		return true;
	}

	bool unicode(std::string& out, int n) {
		adv(); // 'u'
		unsigned long cp = 0;
		for (int k = 0; k < n; k++) {
			if (!is_hex(peek())) return fail("bad \\u escape");
			cp = cp * 16 + hex_value(peek());
			adv();
		}
		put_utf8(out, cp);
		return true;
	}

	// <...>, resolved against the base
	bool iriref(std::string& out) {
		if (peek() != '<') return fail("expected an IRI");
		adv();

		std::string raw;
		for (;;) {
			const int c = peek();
			if (c < 0 || c == '\n') return fail("unterminated IRI");
			if (c == '>') break;
			if (c == '\\') {
				if (peek(1) != 'u' && peek(1) != 'U')
					return fail("bad escape in an IRI");
				adv();
				if (!unicode(raw, peek() == 'u' ? 4 : 8)) return false;
				continue;
			}
			raw += char(c);
			adv();
		}
		adv(); // '>'

		out = has_scheme(raw) || base_.empty() ? raw : resolve_iri(base_, raw);
		return true;
	}

	// The prefix of a prefixed name, up to and without the ':'
	bool pname_ns(std::string& out) {
		out.clear();
		while (is_name(peek()) || peek() == '.')
			out += char(peek()), adv();
		if (peek() != ':') return fail("expected a prefixed name");
		adv();
		return true;
	}

	/*
		The local part of a prefixed name or a blank node label. A '.' can be
		inside but not last: lv2:Plugin. ends the statement
	*/
	std::string local(bool pname) {
		std::string out;
		size_t dots = 0; // unescaped, at the end

		for (;;) {
			const int c = peek();
			if (is_name(c) || (pname && c == ':')) {
				out += char(c);
				dots = 0;
				adv();
			} else if (c == '.') {
				out += '.';
				dots++;
				adv();
			} else if (pname && c == '%' && is_hex(peek(1)) &&
					   is_hex(peek(2))) {
				out.append(s_.substr(i_, 3));
				dots = 0;
				adv(3);
			} else if (pname && c == '\\' && peek(1) > 0 &&
					   std::string_view("_~.-!$&'()*+,;=/?#@%")
							   .find(char(peek(1))) != std::string_view::npos) {
				out += char(peek(1));
				dots = 0;
				adv(2);
			} else
				break;
		}

		out.resize(out.size() - dots);
		i_ -= dots; // dots are not newlines, the line stays
		return out;
	}

	bool pname(std::string& out) {
		std::string ns;
		if (!pname_ns(ns)) return false;

		auto it = prefixes_.find(ns);
		if (it == prefixes_.end())
			return fail("undefined prefix \"" + ns + ":\"");

		out = it->second + local(true);
		return true;
	}

	bool iri(term_t& out) {
		std::string v;
		if (!(peek() == '<' ? iriref(v) : pname(v))) return false;
		out = term_t::iri(std::move(v));
		return true;
	}

	bool blank_label(term_t& out) {
		adv(2); // "_:"
		const std::string label = local(false);
		if (label.empty()) return fail("empty blank node label");
		out = term_t::blank(blank_ + label);
		return true;
	}

	// [ p o ; ... ], a new blank node with its own statements
	bool property_list(term_t& out) {
		adv(); // '['
		out = fresh();
		ws();
		if (peek() == ']') {
			adv();
			return true;
		}
		return predicate_objects(out) && expect(']');
	}

	// ( a b c ) -> rdf:first / rdf:rest
	bool collection(term_t& out) {
		adv(); // '('
		std::vector<term_t> items;
		for (;;) {
			ws();
			if (eof()) return fail("unterminated collection");
			if (peek() == ')') break;

			term_t o;
			if (!object(o)) return false;
			items.push_back(std::move(o));
		}
		adv(); // ')'

		out = term_t::iri(ns::RDF_NIL);
		for (size_t k = items.size(); k-- > 0;) {
			const term_t node = fresh();
			emit(node, term_t::iri(ns::RDF_FIRST), items[k]);
			emit(node, term_t::iri(ns::RDF_REST), out);
			out = node;
		}
		return true;
	}

	bool string_literal(term_t& out) {
		const int q = peek();
		const bool long_form = peek(1) == q && peek(2) == q;
		adv(long_form ? 3 : 1);

		std::string v;
		for (;;) {
			const int c = peek();
			if (c < 0 || (!long_form && (c == '\n' || c == '\r')))
				return fail("unterminated string");

			if (c == q) {
				if (!long_form) {
					adv();
					break;
				}
				if (peek(1) == q && peek(2) == q) {
					adv(3);
					break;
				}
			}
			if (c == '\\') {
				if (!escape(v)) return false;
				continue;
			}
			v += char(c);
			adv();
		}

		out = term_t::literal(std::move(v));

		if (peek() == '@') {
			adv();
			while (is_alpha(peek()) || is_digit(peek()) || peek() == '-')
				out.lang += char(peek()), adv();
			if (out.lang.empty()) return fail("empty language tag");
		} else if (peek() == '^' && peek(1) == '^') {
			adv(2);
			term_t dt;
			if (!iri(dt)) return false;
			out.datatype = std::move(dt.value);
		}
		return true;
	}

	// 1, -2.5, 1e3, .5
	bool number(term_t& out) {
		const size_t start = i_;
		bool digits = false, dot = false, exp = false;

		if (peek() == '+' || peek() == '-') adv();
		while (is_digit(peek()))
			adv(), digits = true;

		if (peek() == '.' && is_digit(peek(1))) {
			adv();
			while (is_digit(peek()))
				adv();
			digits = dot = true;
		}

		const int e = peek();
		if (digits && (e == 'e' || e == 'E')) {
			const size_t k = peek(1) == '+' || peek(1) == '-' ? 2 : 1;
			if (is_digit(peek(k))) {
				adv(k);
				while (is_digit(peek()))
					adv();
				exp = true;
			}
		}

		if (!digits) return fail("expected a number");

		const char* type = exp	 ? ns::XSD_DOUBLE
						   : dot ? ns::XSD_DECIMAL
								 : ns::XSD_INTEGER;
		out = term_t::literal(std::string(s_.substr(start, i_ - start)), type);
		return true;
	}

	bool object(term_t& out) {
		ws();
		const int c = peek();

		if (c == '<') return iri(out);
		if (c == '_' && peek(1) == ':') return blank_label(out);
		if (c == '[') return property_list(out);
		if (c == '(') return collection(out);
		if (c == '"' || c == '\'') return string_literal(out);
		if (is_digit(c) || c == '+' || c == '-' ||
			(c == '.' && is_digit(peek(1))))
			return number(out);

		for (const char* b : { "true", "false" }) {
			if (keyword(b)) {
				out = term_t::literal(b, ns::XSD_BOOLEAN);
				adv(strlen(b));
				return true;
			}
		}
		return iri(out);
	}

	bool verb(term_t& out) {
		ws();
		if (keyword("a")) {
			adv();
			out = term_t::iri(ns::RDF_TYPE);
			return true;
		}
		return iri(out);
	}

	// p o, o ; p o ; ...
	bool predicate_objects(const term_t& subj) {
		for (;;) {
			term_t p;
			if (!verb(p)) return false;

			for (;;) {
				term_t o;
				if (!object(o)) return false;
				emit(subj, p, o);

				ws();
				if (peek() != ',') break;
				adv();
			}

			if (peek() != ';') return true;
			while (peek() == ';') {
				adv();
				ws();
			}
			// A trailing ';'
			if (eof() || peek() == '.' || peek() == ']') return true;
		}
	}

	bool triples() {
		term_t subj;
		const int c = peek();

		if (c == '[') {
			if (!property_list(subj)) return false;
			ws();
			// [ p o ] . on its own
			if (peek() == '.') return true;
			return predicate_objects(subj);
		}

		bool ok;
		if (c == '_' && peek(1) == ':') ok = blank_label(subj);
		else if (c == '(')
			ok = collection(subj);
		else
			ok = iri(subj);

		return ok && predicate_objects(subj);
	}

	bool prefix_decl(bool sparql) {
		ws();
		std::string ns, v;
		if (!pname_ns(ns)) return false;
		ws();
		if (!iriref(v)) return false;
		prefixes_[ns] = std::move(v);
		return sparql || expect('.');
	}

	bool base_decl(bool sparql) {
		ws();
		std::string v;
		if (!iriref(v)) return false;
		base_ = std::move(v);
		return sparql || expect('.');
	}

	bool statement() {
		if (peek() == '@') {
			adv();
			if (keyword("prefix")) {
				adv(6);
				return prefix_decl(false);
			}
			if (keyword("base")) {
				adv(4);
				return base_decl(false);
			}
			return fail("unknown directive");
		}
		if (keyword("PREFIX", true)) {
			adv(6);
			return prefix_decl(true);
		}
		if (keyword("BASE", true)) {
			adv(4);
			return base_decl(true);
		}

		return triples() && expect('.');
	}
};

} // namespace

bool parse(std::string_view text, const std::string& base, graph_t& g,
	parse_error_t* err) {
	parser_t p(text, base, g);
	if (p.run()) return true;

	if (err != nullptr) *err = p.error();
	return false;
}

} // namespace rv::lv2::ttl
