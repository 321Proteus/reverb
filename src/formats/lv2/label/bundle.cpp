#include "bundle.hpp"
#include "formats/lv2/bundle/manifest.hpp"
#include "core/log.hpp"
#include "ui/views/report.hpp"
#include <algorithm>
#include <kernwin.hpp>
#include <nalt.hpp>
#include <netnode.hpp>
#include <set>

namespace rv::lv2 {

namespace {

/** @brief Netnode holding the bundle read last */
constexpr const char* NODE = "$ reverb.lv2.bundle";
/** @brief THe blob format version - other versions are ignored on load */
constexpr uchar VERSION = 1;

bundle_t g_bundle;
qstring g_manifest; // what prepare_bundle picked

qstring q(const std::string& s) { return qstring(s.c_str()); }

std::string root_name() {
	char buf[QMAXPATH];
	return get_root_filename(buf, sizeof buf) > 0 ? std::string(buf)
												  : std::string();
}

void pack_str(bytevec_t& b, const std::string& s) { b.pack_str(s.c_str()); }

void unpack_str(memory_deserializer_t& d, std::string& s) {
	qstring t;
	d.unpack_str(&t);
	s = t.c_str();
}

// Logs why the manifest couldn't be read entirely, if it couldn't
bool names_root(const qstring& manifest, const std::string& root) {
	std::string err;
	const bool named = lv2::names_binary(manifest.c_str(), root, &err);
	if (!err.empty()) rv_log("%s", err.c_str());
	return named;
}

void store(const bundle_t& bu) {
	bytevec_t b;
	b.pack_db(VERSION);
	pack_str(b, bu.manifest);

	b.pack_dd(uint32(bu.files.size()));
	for (const std::string& f : bu.files)
		pack_str(b, f);

	b.pack_dd(uint32(bu.warnings.size()));
	for (const std::string& w : bu.warnings)
		pack_str(b, w);

	b.pack_dd(uint32(bu.subjects.size()));
	for (const subject_t& s : bu.subjects) {
		pack_str(b, s.uri);
		b.pack_db(uchar(s.is_ui) | uchar(s.ours) << 1);
		pack_str(b, s.binary);
		pack_str(b, s.ui_class);
		pack_str(b, s.plugin);

		b.pack_dd(uint32(s.uis.size()));
		for (const std::string& u : s.uis)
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

	unpack_str(d, out.manifest);

	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--)
		unpack_str(d, out.files.emplace_back());
	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--)
		unpack_str(d, out.warnings.emplace_back());

	for (uint32 k = d.unpack_dd(); k > 0 && !d.empty(); k--) {
		subject_t s;
		unpack_str(d, s.uri);
		const uchar flags = d.unpack_db();
		s.is_ui = (flags & 1) != 0;
		s.ours = (flags & 2) != 0;
		unpack_str(d, s.binary);
		unpack_str(d, s.ui_class);
		unpack_str(d, s.plugin);

		for (uint32 u = d.unpack_dd(); u > 0 && !d.empty(); u--)
			unpack_str(d, s.uis.emplace_back());

		for (uint32 p = d.unpack_dd(); p > 0 && !d.empty(); p--) {
			port_t pt;
			pt.index = d.unpack_dd();
			unpack_str(d, pt.symbol);
			unpack_str(d, pt.name);
			pt.dir = port_t::dir_t(d.unpack_db());
			pt.kind = port_t::kind_t(d.unpack_db());
			s.ports.push_back(std::move(pt));
		}
		out.subjects.push_back(std::move(s));
	}

	out.found = out.stored = !out.subjects.empty();
	return out.found;
}

// Descriptors without a subject, subjects without a descriptor
void check(const bundle_t& bu, const std::set<std::string>& uris,
	std::vector<std::string>& warnings) {
	std::set<std::string> described;
	for (const subject_t& s : bu.subjects) {
		if (!s.ours) continue;
		described.insert(s.uri);
		if (uris.count(s.uri) == 0)
			warnings.push_back("no descriptor for " + s.uri);
	}
	for (const std::string& u : uris)
		if (described.count(u) == 0)
			warnings.push_back("not in the bundle: " + u);
}

} // namespace

void prepare_bundle() {
	g_manifest.clear();

	const std::string root = root_name();
	char input[QMAXPATH], dir[QMAXPATH], path[QMAXPATH];

	// Next to the binary, where it is in a bundle
	if (get_input_file_path(input, sizeof input) > 0 &&
		qdirname(dir, sizeof dir, input)) {
		qmakepath(path, sizeof path, dir, "manifest.ttl", nullptr);
		if (qfileexist(path)) {
			if (names_root(path, root)) {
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
			g_manifest = q(stored.manifest);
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
	if (!names_root(g_manifest, root))
		rv_log("LV2 bundle: %s does not name %s; the descriptor URIs decide",
			picked, root.c_str());
}

void read_bundle(
	const std::vector<desc_t>& plugins, const std::vector<desc_t>& uis) {
	g_bundle = {};

	std::set<std::string> uris;
	for (const auto* v : { &plugins, &uis })
		for (const desc_t& d : *v)
			if (!d.uri.empty()) uris.insert(d.uri.c_str());

	if (g_manifest.empty()) {
		if (load_stored(g_bundle))
			rv_log("LV2 bundle: %u subject(s) from the database",
				unsigned(g_bundle.subjects.size()));
		return;
	}

	bundle_t bu;
	bu.manifest = g_manifest.c_str();
	const bool read = read_manifest(bu.manifest, root_name(), uris, bu);
	for (const std::string& n : bu.notes)
		rv_log("LV2 bundle: %s", n.c_str());
	if (!read) {
		for (const std::string& w : bu.warnings)
			rv_log("LV2 bundle: %s", w.c_str());
		g_bundle.warnings = bu.warnings;
		return;
	}

	const bool any = std::any_of(bu.subjects.begin(), bu.subjects.end(),
		[](const subject_t& s) { return s.ours; });
	if (!any) {
		rv_log("LV2 bundle: %s describes nothing of this binary, not used",
			g_manifest.c_str());
		g_bundle.manifest = g_manifest.c_str();
		g_bundle.warnings.push_back("describes nothing of this binary");
		return;
	}

	check(bu, uris, bu.warnings);
	for (const std::string& w : bu.warnings)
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
		if (s.ours && s.uri == uri.c_str()) return &s;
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

	qstring m = q(b.manifest);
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
			if (!s.plugin.empty()) report::row("UI of", q(s.plugin));
			if (!s.ports.empty()) port_rows("plugin ports", s.ports);
			continue;
		}
		for (const std::string& u : s.uis)
			report::row("plugin UI", q(u));
		port_rows("ports", s.ports);
	}

	if (!b.files.empty()) {
		qstring f;
		for (const std::string& x : b.files) {
			if (!f.empty()) f += ", ";
			f += x.c_str();
		}
		report::row("Turtle read", f);
	}

	for (const std::string& w : b.warnings)
		report::row("warning", q(w));
}

} // namespace rv::lv2
