#include "iri.hpp"

namespace rv::lv2::ttl {

namespace {

// scheme:[//authority]path[?query][#fragment]
struct parts_t {
	std::string scheme; // without the ':'
	bool has_auth = false;
	std::string auth;
	std::string path;
	bool has_query = false;
	std::string query;
	bool has_frag = false;
	std::string frag;
};

bool is_alpha(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// The length of "scheme:" at the start, 0 if there is none
size_t scheme_len(const std::string& s) {
	if (s.empty() || !is_alpha(s[0])) return 0;
	for (size_t i = 1; i < s.size(); i++) {
		const char c = s[i];
		if (c == ':') return i + 1;
		if (!is_alpha(c) && !is_digit(c) && c != '+' && c != '-' && c != '.')
			return 0;
	}
	return 0;
}

parts_t split(const std::string& s) {
	parts_t p;
	size_t i = scheme_len(s);
	if (i != 0) p.scheme = s.substr(0, i - 1);

	if (s.compare(i, 2, "//") == 0) {
		p.has_auth = true;
		const size_t end = s.find_first_of("/?#", i + 2);
		p.auth = s.substr(i + 2, end == std::string::npos ? end : end - i - 2);
		i = end == std::string::npos ? s.size() : end;
	}

	size_t end = s.find_first_of("?#", i);
	p.path = s.substr(i, end == std::string::npos ? end : end - i);
	i = end == std::string::npos ? s.size() : end;

	if (i < s.size() && s[i] == '?') {
		p.has_query = true;
		end = s.find('#', i);
		p.query =
			s.substr(i + 1, end == std::string::npos ? end : end - i - 1);
		i = end == std::string::npos ? s.size() : end;
	}

	if (i < s.size() && s[i] == '#') {
		p.has_frag = true;
		p.frag = s.substr(i + 1);
	}
	return p;
}

std::string join(const parts_t& p) {
	std::string s;
	if (!p.scheme.empty()) s += p.scheme + ":";
	if (p.has_auth) s += "//" + p.auth;
	s += p.path;
	if (p.has_query) s += "?" + p.query;
	if (p.has_frag) s += "#" + p.frag;
	return s;
}

// RFC 3986, 5.2.4
std::string remove_dots(std::string in) {
	std::string out;

	while (!in.empty()) {
		if (in.compare(0, 3, "../") == 0) in.erase(0, 3);
		else if (in.compare(0, 2, "./") == 0)
			in.erase(0, 2);
		else if (in.compare(0, 3, "/./") == 0)
			in.erase(0, 2);
		else if (in == "/.")
			in = "/";
		else if (in.compare(0, 4, "/../") == 0 || in == "/..") {
			in = in.size() == 3 ? "/" : in.substr(3);
			const size_t k = out.rfind('/');
			out.erase(k == std::string::npos ? 0 : k);
		} else if (in == "." || in == "..")
			in.clear();
		else {
			const size_t k = in.find('/', in[0] == '/' ? 1 : 0);
			out += in.substr(0, k);
			in.erase(0, k == std::string::npos ? in.size() : k);
		}
	}
	return out;
}

// RFC 3986, 5.2.3
std::string merge(const parts_t& base, const std::string& path) {
	if (base.has_auth && base.path.empty()) return "/" + path;
	const size_t k = base.path.rfind('/');
	return k == std::string::npos ? path : base.path.substr(0, k + 1) + path;
}

int hex(char c) {
	if (is_digit(c)) return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

} // namespace

bool has_scheme(const std::string& ref) { return scheme_len(ref) != 0; }

std::string resolve_iri(const std::string& base, const std::string& ref) {
	const parts_t r = split(ref);
	const parts_t b = split(base);
	parts_t t;

	if (!r.scheme.empty()) {
		t = r;
		t.path = remove_dots(r.path);
		return join(t);
	}

	t.scheme = b.scheme;
	if (r.has_auth) {
		t.has_auth = true;
		t.auth = r.auth;
		t.path = remove_dots(r.path);
		t.has_query = r.has_query;
		t.query = r.query;
	} else {
		t.has_auth = b.has_auth;
		t.auth = b.auth;

		if (r.path.empty()) {
			t.path = b.path;
			t.has_query = r.has_query || b.has_query;
			t.query = r.has_query ? r.query : b.query;
		} else {
			t.path = remove_dots(r.path[0] == '/' ? r.path : merge(b, r.path));
			t.has_query = r.has_query;
			t.query = r.query;
		}
	}
	t.has_frag = r.has_frag;
	t.frag = r.frag;
	return join(t);
}

std::string file_iri(const std::string& path) {
	static const char* const HEX = "0123456789ABCDEF";
	std::string s = "file://";

	// C:/... -> /C:/...
	if (path.size() >= 2 && is_alpha(path[0]) && path[1] == ':') s += '/';

	for (unsigned char c : path) {
		if (c == '\\') c = '/';
		if (c <= 0x20 || c == 0x7f || std::string("%#?<>\"{}|^`").find(char(c)) !=
										  std::string::npos) {
			s += '%';
			s += HEX[c >> 4];
			s += HEX[c & 15];
		} else
			s += char(c);
	}
	return s;
}

bool iri_file_path(const std::string& iri, std::string& path) {
	const parts_t p = split(iri);
	if (p.scheme != "file" || p.path.empty()) return false;
	if (p.has_auth && !p.auth.empty() && p.auth != "localhost") return false;

	std::string s;
	for (size_t i = 0; i < p.path.size(); i++) {
		const char c = p.path[i];
		if (c == '%' && i + 2 < p.path.size() && hex(p.path[i + 1]) >= 0 &&
			hex(p.path[i + 2]) >= 0) {
			s += char(hex(p.path[i + 1]) * 16 + hex(p.path[i + 2]));
			i += 2;
		} else
			s += c;
	}

	// /C:/... -> C:/...
	if (s.size() >= 3 && s[0] == '/' && is_alpha(s[1]) && s[2] == ':')
		s.erase(0, 1);

	path = std::move(s);
	return true;
}

std::string iri_dir(const std::string& iri) {
	parts_t p = split(iri);
	const size_t k = p.path.rfind('/');
	p.path.erase(k == std::string::npos ? 0 : k + 1);
	p.has_query = p.has_frag = false;
	return join(p);
}

} // namespace rv::lv2::ttl
