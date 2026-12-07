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
const std::string RSZ = "http://lv2plug.in/ns/ext/resize-port#";
const std::string PPROPS = "http://lv2plug.in/ns/ext/port-props#";
const std::string PG = "http://lv2plug.in/ns/ext/port-groups#";
const std::string MIDI_EVENT = "http://lv2plug.in/ns/ext/midi#MidiEvent";
const std::string TIME_POSITION = "http://lv2plug.in/ns/ext/time#Position";
const std::string DOAP_NAME = "http://usefulinc.com/ns/doap#name";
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

// A numeric literal or NaN if there is none
float number(
	const ttl::graph_t& g, const ttl::term_t& s, const std::string& p) {
	double v;
	const ttl::term_t* o = g.object(s, p);
	return o != nullptr && ttl::as_double(*o, v) ? float(v) : NAN;
}

// The IRIs of (s, p, *)
std::vector<std::string> iris(
	const ttl::graph_t& g, const ttl::term_t& s, const std::string& p) {
	std::vector<std::string> out;
	for (const ttl::term_t* o : g.objects(s, p))
		if (o->is_iri()) out.push_back(o->value);
	return out;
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
		for (const ttl::term_t* t : g.objects(*p, ns::LV2 + "portProperty")) {
			const std::string& v = t->value;
			if (v == ns::LV2 + "integer") pt.props |= port_t::INTEGER;
			else if (v == ns::LV2 + "toggled")
				pt.props |= port_t::TOGGLED;
			else if (v == ns::LV2 + "enumeration")
				pt.props |= port_t::ENUMERATION;
			else if (v == ns::LV2 + "connectionOptional")
				pt.props |= port_t::CONNECTION_OPTIONAL;
			else if (v == ns::PPROPS + "logarithmic")
				pt.props |= port_t::LOGARITHMIC;
			else if (v == ns::LV2 + "isSideChain")
				pt.props |= port_t::SIDE_CHAIN;
		}

		if (const ttl::term_t* gr = g.object(*p, ns::PG + "group")) {
			pt.group = gr->value;
			if (g.object(*gr, ns::PG + "sideChainOf") != nullptr)
				pt.props |= port_t::SIDE_CHAIN;
		}
		if (const ttl::term_t* d = g.object(*p, ns::LV2 + "designation")) {
			if (d->value == ns::PG + "left") pt.channel = port_t::LEFT;
			else if (d->value == ns::PG + "right")
				pt.channel = port_t::RIGHT;
		}

		pt.def = number(g, *p, ns::LV2 + "default");
		pt.min = number(g, *p, ns::LV2 + "minimum");
		pt.max = number(g, *p, ns::LV2 + "maximum");

		long long sz;
		for (const ttl::term_t* t : g.objects(*p, ns::ATOM + "supports")) {
			if (t->value == ns::MIDI_EVENT) pt.supports |= port_t::MIDI_EVENTS;
			else if (t->value == ns::TIME_POSITION)
				pt.supports |= port_t::TIME_POSITION;
		}

		const ttl::term_t* ms = g.object(*p, ns::RSZ + "minimumSize");
		if (ms != nullptr && ttl::as_int(*ms, sz) && sz > 0)
			pt.min_size = uint32_t(sz);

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
			s.uis = iris(g, nodes[k], ns::UI + "ui");
			s.ports = read_ports(g, nodes[k]);
			s.name = pick_literal(g, nodes[k], ns::DOAP_NAME);
			if (const ttl::term_t* m = g.object(nodes[k], ns::PG + "mainInput"))
				s.main_input = m->value;
			if (const ttl::term_t* m =
					g.object(nodes[k], ns::PG + "mainOutput"))
				s.main_output = m->value;
			s.required = iris(g, nodes[k], ns::LV2 + "requiredFeature");
			s.optional = iris(g, nodes[k], ns::LV2 + "optionalFeature");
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

bool read_ui_features(const std::string& manifest, subject_t& ui) {
	ttl::graph_t g;
	std::string err;
	if (!ttl::load_file(g, manifest, &err) && g.size() == 0) return false;

	const ttl::term_t node = ttl::term_t::iri(ui.uri);
	std::vector<std::string> errors;
	ttl::follow_see_also(
		g, node, ttl::iri_dir(ttl::file_iri(manifest)), &errors);

	ui.required = iris(g, node, ns::LV2 + "requiredFeature");
	ui.optional = iris(g, node, ns::LV2 + "optionalFeature");
	return true;
}

} // namespace rv::lv2
