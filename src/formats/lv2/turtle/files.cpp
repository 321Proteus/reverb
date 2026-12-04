#include "files.hpp"
#include "iri.hpp"
#include "parser.hpp"
#include <pro.h>
#include <fpro.h>

namespace rv::lv2::ttl {

// The whole file, qfopen takes UTF-8 paths on Windows too
static bool read_all(const std::string& path, std::string& out) {
	FILE* f = qfopen(path.c_str(), "rb");
	if (f == nullptr) return false;

	out.clear();
	char buf[16384];
	ssize_t n;
	while ((n = qfread(f, buf, sizeof buf)) > 0)
		out.append(buf, size_t(n));

	qfclose(f);
	return n == 0;
}

bool load_file(graph_t& g, const std::string& path, std::string* error) {
	const std::string iri = file_iri(path);
	if (!g.mark_loaded(iri)) return true;

	std::string text;
	if (!read_all(path, text)) {
		if (error != nullptr) *error = path + ": cannot read the file";
		return false;
	}

	parse_error_t e;
	if (parse(text, iri, g, &e)) return true;

	if (error != nullptr) {
		*error = path + ":" + std::to_string(e.line) + ":" +
				 std::to_string(e.col) + ": " + e.msg;
	}

	return false;
}

size_t follow_see_also(graph_t& g, const term_t& subject,
	const std::string& dir, std::vector<std::string>* errors) {
	size_t n = 0;
	std::set<std::string> seen;

	// Until the files read point nowhere new for this subject
	for (;;) {
		// Collected first: loading adds seeAlso objects while we iterate
		std::vector<std::string> docs;
		for (const term_t* o : g.objects(subject, RDFS_SEE_ALSO)) {
			if (!o->is_iri() || seen.count(o->value) != 0) continue;
			if (!dir.empty() && o->value.compare(0, dir.size(), dir) != 0)
				continue;

			docs.push_back(o->value);
		}

		if (docs.empty()) break;

		for (const std::string& d : docs) {
			seen.insert(d);

			std::string path, err;
			if (!iri_file_path(d, path) || g.loaded().count(d) != 0) continue;

			if (!load_file(g, path, &err) && errors != nullptr)
				errors->push_back(err);
			n++;
		}
	}
	return n;
}

} // namespace rv::lv2::ttl
