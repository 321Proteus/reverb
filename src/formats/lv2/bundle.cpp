#include "bundle.hpp"
#include "core/log.hpp"
#include "turtle/files.hpp"
#include "turtle/iri.hpp"
#include "ui/views/report.hpp"
#include <algorithm>
#include <kernwin.hpp>
#include <nalt.hpp>
#include <netnode.hpp>
#include <set>

namespace rv::lv2 {

namespace {

namespace ns {
const std::string LV2 = "http://lv2plug.in/ns/lv2core#";
const std::string UI = "http://lv2plug.in/ns/extensions/ui#";
const std::string ATOM = "http://lv2plug.in/ns/ext/atom#";
const std::string EV = "http://lv2plug.in/ns/ext/event#";
const std::string RDF_TYPE = ttl::ns::RDF_TYPE;
} // namespace ns

/** @brief Netnode holding the bundle read last */
constexpr const char* NODE = "$ reverb.lv2.bundle";
/** @brief THe blob format version - other versions are ignored on load */
constexpr uchar VERSION = 1;

bundle_t g_bundle;
qstring g_manifest; // what prepare_bundle picked

qstring q(const std::string& s) { return qstring(s.c_str()); }

bool same_file(const qstring& a, const qstring& b) {
	if (a.length() != b.length()) return false;

	for (size_t i = 0; i < a.length(); i++)
		if (qtolower(a[i]) != qtolower(b[i])) return false;

	return true;
}

// The file name of a file: IRI, decoded
qstring file_name(const std::string& iri) {
	std::string path;
	if (!ttl::iri_file_path(iri, path)) return q(ttl::local_name(iri));

	const size_t k = path.find_last_of('/');
	return q(k == std::string::npos ? path : path.substr(k + 1));
}

qstring root_name() {
	char buf[QMAXPATH];
	return get_root_filename(buf, sizeof buf) > 0 ? qstring(buf) : qstring();
}

void pack_str(bytevec_t& b, const qstring& s) { b.pack_str(s); }

void store(const bundle_t& bu) {
	bytevec_t b;
	b.pack_db(VERSION);
	pack_str(b, bu.manifest);

	b.pack_dd(uint32(bu.files.size()));
	for (const qstring& f : bu.files)
		pack_str(b, f);

	b.pack_dd(uint32(bu.warnings.size()));
	for (const qstring& w : bu.warnings)
		pack_str(b, w);

	b.pack_dd(uint32(bu.subjects.size()));
	for (const subject_t& s : bu.subjects) {
		pack_str(b, s.uri);
		b.pack_db(uchar(s.is_ui) | uchar(s.ours) << 1);
		pack_str(b, s.binary);
		pack_str(b, s.ui_class);
		pack_str(b, s.plugin);

		b.pack_dd(uint32(s.uis.size()));
		for (const qstring& u : s.uis)
			pack_str(b, u);

		b.pack_dd(uint32(s.ports.size()));

		for (const port_t& p : s.ports) {
			b.pack_dd(p.index);
			pack_str(b, p.symbol);
			pack_str(b, p.name);
			b.pack_db(p.dir);
			b.pack_db(p.kind);
		}
	}

	netnode n(NODE, 0, true);
	n.setblob(b.begin(), b.size(), 0, stag);
}

bool load_stored(bundle_t& out) {
	out = {};

	netnode n(NODE);
	if (n == BADNODE) return false;

	bytevec_t b;
	if (n.getblob(&b, 0, stag) <= 0) return false;

	memory_deserializer_t d(b);
	if (d.unpack_db() != VERSION) return false;

	d.unpack_str(&out.manifest);

	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--)
		d.unpack_str(&out.files.push_back());
	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--)
		d.unpack_str(&out.warnings.push_back());

	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--) {
		subject_t s;
		d.unpack_str(&s.uri);
		const uchar flags = d.unpack_db();
		s.is_ui = (flags & 1) != 0;
		s.ours = (flags & 2) != 0;
		d.unpack_str(&s.binary);
		d.unpack_str(&s.ui_class);
		d.unpack_str(&s.plugin);

		for (uint32 u = d.unpack_dd(); u > 0 && !d.empty(); u--)
			d.unpack_str(&s.uis.push_back());

		for (uint32 p = d.unpack_dd(); p > 0 && !d.empty(); p--) {
			port_t pt;
			pt.index = d.unpack_dd();
			d.unpack_str(&pt.symbol);
			d.unpack_str(&pt.name);
			pt.dir = port_t::dir_t(d.unpack_db());
			pt.kind = port_t::kind_t(d.unpack_db());
			s.ports.push_back(std::move(pt));
		}
		out.subjects.push_back(std::move(s));
	}

	out.found = out.stored = !out.subjects.empty();
	return out.found;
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

// Does the manifest name this binary?
bool names_binary(const qstring& manifest, const qstring& root) {
	ttl::graph_t g;
	std::string err;
	if (!ttl::load_file(g, manifest.c_str(), &err)) rv_log("%s", err.c_str());

	for (const binary_t& b : binaries(g))
		if (same_file(file_name(b.file->value), root)) return true;

	return false;
}

// A literal without a language, else an English one, else any
qstring pick_literal(
	const ttl::graph_t& g, const ttl::term_t& s, const std::string& p) {
	const ttl::term_t* best = nullptr;
	int rank = 0;

	for (const ttl::term_t* o : g.objects(s, p)) {
		if (!o->is_literal()) continue;

		const int r = o->lang.empty() ? 3 : o->lang.rfind("en", 0) == 0 ? 2 : 1;
		if (r > rank) best = o, rank = r;
	}

	return best != nullptr ? q(best->value) : qstring();
}

std::vector<port_t> read_ports(
	const ttl::graph_t& g, const ttl::term_t& plugin) {
	std::vector<port_t> out;

	for (const ttl::term_t* p : g.objects(plugin, ns::LV2 + "port")) {
		port_t pt;
		long long idx;
		const ttl::term_t* i = g.object(*p, ns::LV2 + "index");
		if (i == nullptr || !ttl::as_int(*i, idx) || idx < 0) continue;

		pt.index = uint32(idx);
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
qstring ui_class(const ttl::graph_t& g, const ttl::term_t& ui) {
	for (const ttl::term_t* t : g.objects(ui, ns::RDF_TYPE)) {
		if (t->value.rfind(ns::UI, 0) == 0)
			return q(t->value.substr(ns::UI.size()));
	}

	return {};
}

bool read_manifest(
	const qstring& manifest, const std::set<qstring>& uris, bundle_t& bu) {
	ttl::graph_t g;
	std::string err;

	if (!ttl::load_file(g, manifest.c_str(), &err)) {
		rv_log("LV2 bundle: %s", err.c_str());
		bu.warnings.push_back(q(err));
		if (g.size() == 0) return false;
	}

	const std::string dir = ttl::iri_dir(ttl::file_iri(manifest.c_str()));
	const qstring root = root_name();

	// Subjects first (loading more files adds to the graph)
	std::vector<ttl::term_t> nodes;
	for (const binary_t& b : binaries(g)) {
		subject_t s;
		s.uri = q(b.subject->value);
		s.is_ui = b.ui;
		s.binary = file_name(b.file->value);
		s.ours = same_file(s.binary, root);

		// A renamed binary: its descriptors still say which subjects are its
		if (!s.ours && uris.count(s.uri) != 0) {
			rv_log("LV2 bundle: %s is in %s, taken as this binary",
				s.uri.c_str(), s.binary.c_str());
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

	for (const std::string& e : errors) {
		rv_log("LV2 bundle: %s", e.c_str());
		bu.warnings.push_back(q(e));
	}

	for (size_t k = 0; k < nodes.size(); k++) {
		subject_t& s = bu.subjects[k];
		if (s.is_ui) s.ui_class = ui_class(g, nodes[k]);
		if (!s.ours) continue;

		if (!s.is_ui) {
			for (const ttl::term_t* u : g.objects(nodes[k], ns::UI + "ui"))
				if (u->is_iri()) s.uis.push_back(q(u->value));
			s.ports = read_ports(g, nodes[k]);
			continue;
		}

		const auto ps = g.subjects(ns::UI + "ui", nodes[k]);
		if (ps.empty()) continue;
		s.plugin = q(ps.front()->value);
		s.ports = read_ports(g, *ps.front());
	}

	for (const std::string& f : g.loaded()) {
		const bool in = f.compare(0, dir.size(), dir) == 0;
		std::string path;
		if (in) bu.files.push_back(q(f.substr(dir.size())));
		else if (ttl::iri_file_path(f, path))
			bu.files.push_back(q(path));
	}
	return true;
}

// Descriptors without a subject, subjects without a descriptor
void check(
	const bundle_t& bu, const std::set<qstring>& uris, qstrvec_t& warnings) {
	std::set<qstring> described;
	for (const subject_t& s : bu.subjects) {
		if (!s.ours) continue;
		described.insert(s.uri);
		if (uris.count(s.uri) == 0)
			warnings.push_back(qstring("no descriptor for ") + s.uri);
	}
	for (const qstring& u : uris)
		if (described.count(u) == 0)
			warnings.push_back(qstring("not in the bundle: ") + u);
}

} // namespace

void prepare_bundle() {
	g_manifest.clear();

	const qstring root = root_name();
	char input[QMAXPATH], dir[QMAXPATH], path[QMAXPATH];

	// Next to the binary, where it is in a bundle
	if (get_input_file_path(input, sizeof input) > 0 &&
		qdirname(dir, sizeof dir, input)) {
		qmakepath(path, sizeof path, dir, "manifest.ttl", nullptr);
		if (qfileexist(path)) {
			if (names_binary(path, root)) {
				g_manifest = path;
				rv_log("LV2 bundle: %s", path);
				return;
			}
			rv_log("LV2 bundle: %s does not name %s", path, root.c_str());
		}
	} else
		dir[0] = '\0';

	// Picked before
	bundle_t stored;
	if (load_stored(stored)) {
		if (qfileexist(stored.manifest.c_str())) {
			g_manifest = stored.manifest;
			rv_log("LV2 bundle: %s, picked before", g_manifest.c_str());
		} else
			rv_log("LV2 bundle: %s is gone, using what the database stored",
				stored.manifest.c_str());
		return;
	}

	if (batch) {
		rv_log("LV2 bundle: no manifest.ttl next to the binary");
		return;
	}

	qmakepath(path, sizeof path, dir, "manifest.ttl", nullptr);
	const char* picked = ask_file(false, dir[0] != '\0' ? path : nullptr,
		"FILTER LV2 manifest|manifest.ttl|Turtle files|*.ttl\n"
		"REverb: select the LV2 bundle's manifest.ttl for %s "
		"(Cancel to continue without port names)",
		root.c_str());
	if (picked == nullptr) {
		rv_log("LV2 bundle: none selected, ports stay unnamed");
		return;
	}

	g_manifest = picked;
	if (!names_binary(g_manifest, root))
		rv_log("LV2 bundle: %s does not name %s; the descriptor URIs decide",
			picked, root.c_str());
}

void read_bundle(
	const std::vector<desc_t>& plugins, const std::vector<desc_t>& uis) {
	g_bundle = {};

	std::set<qstring> uris;
	for (const auto* v : { &plugins, &uis })
		for (const desc_t& d : *v)
			if (!d.uri.empty()) uris.insert(d.uri);

	if (g_manifest.empty()) {
		if (load_stored(g_bundle))
			rv_log("LV2 bundle: %u subject(s) from the database",
				unsigned(g_bundle.subjects.size()));
		return;
	}

	bundle_t bu;
	bu.manifest = g_manifest;
	if (!read_manifest(g_manifest, uris, bu)) {
		g_bundle.warnings = bu.warnings;
		return;
	}

	const bool any = std::any_of(bu.subjects.begin(), bu.subjects.end(),
		[](const subject_t& s) { return s.ours; });
	if (!any) {
		rv_log("LV2 bundle: %s describes nothing of this binary, not used",
			g_manifest.c_str());
		g_bundle.manifest = g_manifest;
		g_bundle.warnings.push_back("describes nothing of this binary");
		return;
	}

	check(bu, uris, bu.warnings);
	for (const qstring& w : bu.warnings)
		rv_log("LV2 bundle: %s", w.c_str());

	bu.found = true;
	store(bu);
	g_bundle = std::move(bu);

	for (const subject_t& s : g_bundle.subjects)
		if (s.ours)
			rv_log("LV2 %s %s: %u port(s)", s.is_ui ? "UI" : "plugin",
				s.uri.c_str(), unsigned(s.ports.size()));
}

const bundle_t& bundle() { return g_bundle; }

const subject_t* bundle_subject(const qstring& uri) {
	for (const subject_t& s : g_bundle.subjects)
		if (s.ours && s.uri == uri) return &s;
	return nullptr;
}

static const char* kind_name(port_t::kind_t k) {
	switch (k) {
	case port_t::AUDIO:	  return "audio";
	case port_t::CONTROL: return "control";
	case port_t::CV:	  return "CV";
	case port_t::ATOM:	  return "atom";
	case port_t::EVENT:	  return "event";
	default:			  return "other";
	}
}

static const char* dir_name(port_t::dir_t d) {
	return d == port_t::IN ? "in" : d == port_t::OUT ? "out" : "?";
}

// The summary of the ports, grouped by kind and direction
static qstring port_summary(const std::vector<port_t>& ports) {
	std::vector<std::pair<qstring, int>> counts;
	for (const port_t& p : ports) {
		qstring k;
		k.sprnt("%s %s", kind_name(p.kind), dir_name(p.dir));
		auto it = std::find_if(counts.begin(), counts.end(),
			[&](const auto& c) { return c.first == k; });
		if (it == counts.end()) counts.push_back({ k, 1 });
		else
			it->second++;
	}

	qstring s;
	for (const auto& c : counts) {
		if (!s.empty()) s += ", ";
		s.cat_sprnt("%d %s", c.second, c.first.c_str());
	}
	return s.empty() ? qstring("(none)") : s;
}

static void port_rows(const char* key, const std::vector<port_t>& ports) {
	report::group(key, port_summary(ports));
	for (const port_t& p : ports) {
		qstring k, v;
		k.sprnt("%u", p.index);
		v.sprnt(
			"%s (%s %s)", p.symbol.c_str(), kind_name(p.kind), dir_name(p.dir));
		if (!p.name.empty() && p.name != p.symbol)
			v.cat_sprnt(" \"%s\"", p.name.c_str());
		report::child(k, v);
	}
}

void label_bundle() {
	const bundle_t& b = g_bundle;
	report::heading("LV2 bundle");

	if (b.manifest.empty()) {
		report::row("manifest", "(not found)");
		return;
	}

	qstring m = b.manifest;
	if (b.stored) m += " (stored, the files are gone)";
	report::row("manifest", m);

	for (const subject_t& s : b.subjects) {
		qstring v;
		v.sprnt("%s in %s", s.uri.c_str(), s.binary.c_str());
		if (!s.ui_class.empty()) v.cat_sprnt(" (%s)", s.ui_class.c_str());
		if (s.ours) v += " - this file";
		report::row(s.is_ui ? "UI" : "plugin", v);
	}

	for (const subject_t& s : b.subjects) {
		if (!s.ours) continue;
		if (s.is_ui) {
			if (!s.plugin.empty()) report::row("UI of", s.plugin);
			if (!s.ports.empty()) port_rows("plugin ports", s.ports);
			continue;
		}
		for (const qstring& u : s.uis)
			report::row("plugin UI", u);
		port_rows("ports", s.ports);
	}

	if (!b.files.empty()) {
		qstring f;
		for (const qstring& x : b.files) {
			if (!f.empty()) f += ", ";
			f += x;
		}
		report::row("Turtle read", f);
	}

	for (const qstring& w : b.warnings)
		report::row("warning", w);
}

} // namespace rv::lv2
