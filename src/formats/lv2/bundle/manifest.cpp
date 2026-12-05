#include "manifest.hpp"
#include "formats/lv2/turtle/files.hpp"
#include "formats/lv2/turtle/iri.hpp"
#include <algorithm>
#include <cctype>

namespace rv::lv2 {

namespace {

namespace ns {
const std::string LV2 = "http://lv2plug.in/ns/lv2core#";
const std::string UI = "http://lv2plug.in/ns/extensions/ui#";
const std::string ATOM = "http://lv2plug.in/ns/ext/atom#";
const std::string EV = "http://lv2plug.in/ns/ext/event#";
const std::string RDF_TYPE = ttl::ns::RDF_TYPE;
} // namespace ns

bool same_file(const std::string& a, const std::string& b) {
	return a.size() == b.size() &&
		   std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
			   return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y));
		   });
}

// The file name of a file: IRI, decoded
std::string file_name(const std::string& iri) {
	std::string path;
	if (!ttl::iri_file_path(iri, path)) return ttl::local_name(iri);

	const size_t k = path.find_last_of('/');
	return k == std::string::npos ? path : path.substr(k + 1);
}

// (s, lv2:binary | ui:binary, o) in the graph
struct binary_t {
	const ttl::term_t* subject;
	const ttl::term_t* file;
	bool ui;
};

std::vector<binary_t> binaries(const ttl::graph_t& g) {
	std::vector<binary_t> out;
	for (const ttl::triple_t& t : g.triples()) {
		if (!t.s.is_node() || !t.o.is_iri()) continue;

		if (t.p.value == ns::LV2 + "binary")
			out.push_back({ &t.s, &t.o, false });
		else if (t.p.value == ns::UI + "binary")
			out.push_back({ &t.s, &t.o, true });
	}

	return out;
}

// A literal without a language, else an English one, else any
std::string pick_literal(
	const ttl::graph_t& g, const ttl::term_t& s, const std::string& p) {
	const ttl::term_t* best = nullptr;
	int rank = 0;

	for (const ttl::term_t* o : g.objects(s, p)) {
		if (!o->is_literal()) continue;

		const int r = o->lang.empty() ? 3 : o->lang.rfind("en", 0) == 0 ? 2 : 1;
		if (r > rank) best = o, rank = r;
	}

	return best != nullptr ? best->value : std::string();
}

std::vector<port_t> read_ports(
	const ttl::graph_t& g, const ttl::term_t& plugin) {
	std::vector<port_t> out;

	for (const ttl::term_t* p : g.objects(plugin, ns::LV2 + "port")) {
		port_t pt;
		long long idx;
		const ttl::term_t* i = g.object(*p, ns::LV2 + "index");
		if (i == nullptr || !ttl::as_int(*i, idx) || idx < 0) continue;

		pt.index = uint32_t(idx);
		pt.symbol = pick_literal(g, *p, ns::LV2 + "symbol");
		pt.name = pick_literal(g, *p, ns::LV2 + "name");

		for (const ttl::term_t* t : g.objects(*p, ns::RDF_TYPE)) {
			const std::string& v = t->value;
			if (v == ns::LV2 + "InputPort") pt.dir = port_t::IN;
			else if (v == ns::LV2 + "OutputPort")
				pt.dir = port_t::OUT;
			else if (v == ns::LV2 + "AudioPort")
				pt.kind = port_t::AUDIO;
			else if (v == ns::LV2 + "ControlPort")
				pt.kind = port_t::CONTROL;
			else if (v == ns::LV2 + "CVPort")
				pt.kind = port_t::CV;
			else if (v == ns::ATOM + "AtomPort")
				pt.kind = port_t::ATOM;
			else if (v == ns::EV + "EventPort")
				pt.kind = port_t::EVENT;
		}
		out.push_back(std::move(pt));
	}

	std::sort(out.begin(), out.end(),
		[](const port_t& a, const port_t& b) { return a.index < b.index; });

	return out;
}

// A UI class: its rdf:type in the UI namespace
std::string ui_class(const ttl::graph_t& g, const ttl::term_t& ui) {
	for (const ttl::term_t* t : g.objects(ui, ns::RDF_TYPE)) {
		if (t->value.rfind(ns::UI, 0) == 0)
			return t->value.substr(ns::UI.size());
	}

	return {};
}

} // namespace

bool names_binary(const std::string& manifest, const std::string& binary,
	std::string* error) {
	ttl::graph_t g;
	ttl::load_file(g, manifest, error);

	for (const binary_t& b : binaries(g))
		if (same_file(file_name(b.file->value), binary)) return true;

	return false;
}

bool read_manifest(const std::string& manifest, const std::string& binary,
	const std::set<std::string>& uris, bundle_t& bu) {
	ttl::graph_t g;
	std::string err;

	if (!ttl::load_file(g, manifest, &err)) {
		bu.warnings.push_back(err);
		if (g.size() == 0) return false;
	}

	const std::string dir = ttl::iri_dir(ttl::file_iri(manifest));

	// Subjects first (loading more files adds to the graph)
	std::vector<ttl::term_t> nodes;
	for (const binary_t& b : binaries(g)) {
		subject_t s;
		s.uri = b.subject->value;
		s.is_ui = b.ui;
		s.binary = file_name(b.file->value);
		s.ours = same_file(s.binary, binary);

		// A renamed binary: its descriptors still say which subjects are its
		if (!s.ours && uris.count(s.uri) != 0) {
			bu.notes.push_back(
				s.uri + " is in " + s.binary + ", taken as this binary");
			s.ours = true;
		}
		bu.subjects.push_back(std::move(s));
		nodes.push_back(*b.subject);
	}

	std::vector<std::string> errors;
	bool our_ui = false;

	for (size_t k = 0; k < nodes.size(); k++) {
		if (!bu.subjects[k].ours) continue;

		ttl::follow_see_also(g, nodes[k], dir, &errors);
		our_ui |= bu.subjects[k].is_ui;
	}

	// A UI's plugin says ui:ui in its own description
	if (our_ui) {
		for (size_t k = 0; k < nodes.size(); k++)
			if (!bu.subjects[k].is_ui)
				ttl::follow_see_also(g, nodes[k], dir, &errors);
	}

	bu.warnings.insert(bu.warnings.end(), errors.begin(), errors.end());

	for (size_t k = 0; k < nodes.size(); k++) {
		subject_t& s = bu.subjects[k];
		if (s.is_ui) s.ui_class = ui_class(g, nodes[k]);
		if (!s.ours) continue;

		if (!s.is_ui) {
			for (const ttl::term_t* u : g.objects(nodes[k], ns::UI + "ui"))
				if (u->is_iri()) s.uis.push_back(u->value);
			s.ports = read_ports(g, nodes[k]);
			continue;
		}

		const auto ps = g.subjects(ns::UI + "ui", nodes[k]);
		if (ps.empty()) continue;
		s.plugin = ps.front()->value;
		s.ports = read_ports(g, *ps.front());
	}

	for (const std::string& f : g.loaded()) {
		const bool in = f.compare(0, dir.size(), dir) == 0;
		std::string path;
		if (in) bu.files.push_back(f.substr(dir.size()));
		else if (ttl::iri_file_path(f, path))
			bu.files.push_back(path);
	}
	return true;
}

} // namespace rv::lv2
