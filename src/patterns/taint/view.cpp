/**
 * @file view.cpp
 * @brief The signal tree, see view.hpp.
 */
#include "view.hpp"
#include "annotate.hpp"
#include <algorithm>
#include <map>

namespace rv::taint {

namespace {

/** @brief Appends @p n under @p parent; returns its index */
int add(std::vector<ui::tree_node_t>& out, int parent, ui::tree_node_t n) {
	n.parent = parent;
	out.push_back(std::move(n));
	return int(out.size()) - 1;
}

/** @brief A section title */
ui::tree_node_t title(const char* text, size_t count, bool open) {
	ui::tree_node_t n;
	n.text.sprnt("%s (%u)", text, unsigned(count));
	n.title = true;
	n.open = open;
	return n;
}

/** @brief A node showing the current name at @p ea */
ui::tree_node_t live(ea_t ea, const qstring& note = {}) {
	ui::tree_node_t n;
	n.ea = ea;
	n.live = true;
	n.note = note;
	return n;
}

/** @brief `pass, read  args 1,+mem` of a function */
qstring func_note(const func_rec_t& r) {
	qstring args;
	for (const auto& [pos, v] : r.entry.args)
		args.cat_sprnt("%s%d", args.empty() ? "" : ",", pos);
	if (!r.entry.mem.empty()) args.cat_sprnt("%s+mem", args.empty() ? "" : ",");

	qstring n = roles_str(r.state.roles);
	if (n.empty()) n = "no roles";
	if (!args.empty()) n.cat_sprnt("   args %s", args.c_str());
	return n;
}

/** @brief Adds the functions reached under @p sec */
void add_funcs(std::vector<ui::tree_node_t>& out, int sec, const engine_t& eng,
	const std::vector<seed_t>& seeds) {
	// nearest to the seeds first, so a caller comes before its callees
	std::vector<std::pair<int, ea_t>> order;
	for (const auto& [ea, r] : eng.funcs())
		if (r.walked) order.push_back({ r.depth, ea });
	std::sort(order.begin(), order.end());

	std::map<ea_t, int> node_of;
	for (const auto& [depth, ea] : order) {
		const func_rec_t& r = eng.funcs().at(ea);

		int parent = sec;
		if (depth > 0) {
			auto it = node_of.find(r.first_caller);
			if (it != node_of.end()) parent = it->second;
		}

		ui::tree_node_t n = live(ea, func_note(r));
		n.open = depth == 0;

		// a seed says which
		const uint64 bits = entry_seeds(r.entry);
		if (depth == 0)
			for (size_t i = 0; i < seeds.size() && i < 64; i++)
				if (seeds[i].func == ea && (bits & (uint64(1) << i)) != 0)
					n.note.cat_sprnt(
						"   seed: %s", seed_label(seeds[i]).c_str());

		const int idx = add(out, parent, n);
		node_of[ea] = idx;

		// where it touches the samples, and who else calls it
		for (const auto& [at, what] :
			{ std::make_pair(r.state.first_read, "first sample read"),
				std::make_pair(r.state.first_write, "first sample write") }) {
			if (at == BADADDR) continue;
			ui::tree_node_t d;
			d.ea = at;
			d.text.sprnt("+0x%llX", (unsigned long long)(at - ea));
			d.note = what;
			add(out, idx, d);
		}

		for (const ea_t c : r.callers)
			if (c != r.first_caller) add(out, idx, live(c, "also called from"));
	}
}

} // namespace

std::vector<ui::tree_node_t> signal_tree(
	const engine_t& eng, const std::vector<seed_t>& seeds) {
	std::vector<ui::tree_node_t> out;

	size_t walked = 0;
	for (const auto& [ea, r] : eng.funcs())
		walked += r.walked ? 1 : 0;

	ui::tree_node_t head = title("Functions reached", walked, true);
	head.note.sprnt("from %u seed(s)", unsigned(seeds.size()));
	if (eng.cap_hits() != 0)
		head.note.cat_sprnt(", %d limit hit(s), see the log", eng.cap_hits());
	add_funcs(out, add(out, -1, head), eng, seeds);

	std::vector<const call_note_t*> by_kind[3];
	for (const call_note_t& c : eng.notes())
		by_kind[c.kind].push_back(&c);

	if (!by_kind[call_note_t::VIRTUAL].empty()) {
		const auto& v = by_kind[call_note_t::VIRTUAL];
		const int sec =
			add(out, -1, title("Virtual calls followed", v.size(), true));
		for (const call_note_t* c : v) {
			const int i = add(out, sec,
				live(c->site, qstring().sprnt("args %s   %s", c->args.c_str(),
								  c->what.c_str())));
			for (const ea_t t : c->targets)
				add(out, i, live(t, "target"));
		}
	}

	if (!by_kind[call_note_t::INDIRECT].empty()) {
		const auto& v = by_kind[call_note_t::INDIRECT];
		const int sec =
			add(out, -1, title("Indirect calls not followed", v.size(), true));
		for (const call_note_t* c : v)
			add(out, sec,
				live(c->site, qstring().sprnt("args %s   %s", c->args.c_str(),
								  c->what.c_str())));
	}

	if (!by_kind[call_note_t::LIBRARY].empty()) {
		const auto& v = by_kind[call_note_t::LIBRARY];
		const int sec = add(
			out, -1, title("Library calls receiving audio", v.size(), false));
		for (const call_note_t* c : v)
			add(out, sec, live(c->site, c->what));
	}

	return out;
}

namespace {

// colors are 0xBBGGRR
constexpr bgcolor_t C_PASS = 0x00A000;	  /**< green */
constexpr bgcolor_t C_VIRTUAL = 0xE06000; /**< blue */
constexpr bgcolor_t C_BACK = 0x0000D0;	  /**< red */
constexpr bgcolor_t C_LOST = 0x909090;	  /**< gray */

constexpr bgcolor_t B_DSP = 0xB8D8FF;	/**< reads and writes samples */
constexpr bgcolor_t B_TOUCH = 0xE0EEFF; /**< reads or writes */
constexpr bgcolor_t B_LOST = 0xE6E6E6;	/**< a call not followed */
constexpr bgcolor_t F_SEED = 0x0080FF;	/**< frame of a seed */

/** @brief The details of a function, for its tooltip */
qstring func_hint(
	ea_t ea, const func_rec_t& r, const std::vector<seed_t>& seeds) {
	qstring h;
	h.sprnt("%s\nroles: %s\n%d call(s) from a seed", ui::where(ea).c_str(),
		roles_str(r.state.roles).c_str(), r.depth);

	const uint64 bits = entry_seeds(r.entry);
	for (size_t i = 0; i < seeds.size() && i < 64; i++)
		if ((bits & (uint64(1) << i)) != 0)
			h.cat_sprnt("\nseed: %s", seed_label(seeds[i]).c_str());

	if (r.state.first_read != BADADDR)
		h.cat_sprnt("\nfirst sample read at %a", r.state.first_read);
	if (r.state.first_write != BADADDR)
		h.cat_sprnt("\nfirst sample write at %a", r.state.first_write);
	if (r.callers.size() > 1)
		h.cat_sprnt(
			"\ncalled from %u tainted functions", unsigned(r.callers.size()));
	return h;
}

} // namespace

ui::graph_model_t signal_graph(
	const engine_t& eng, const std::vector<seed_t>& seeds) {
	ui::graph_model_t g;
	std::map<ea_t, int> box;

	for (const auto& [ea, r] : eng.funcs()) {
		if (!r.walked) continue;

		ui::graph_node_t n;
		n.ea = ea;
		n.live = true;
		n.note = func_note(r);
		n.hint = func_hint(ea, r, seeds);

		const bool rd = (r.state.roles & R_READ) != 0;
		const bool wr = (r.state.roles & R_WRITE) != 0;
		n.bg = rd && wr ? B_DSP : rd || wr ? B_TOUCH : DEFCOLOR;
		if (r.depth == 0) n.frame = F_SEED;

		box[ea] = int(g.nodes.size());
		g.nodes.push_back(std::move(n));
	}

	auto edge = [&](int s, int d, bgcolor_t c) {
		ui::graph_edge_t e;
		e.src = s;
		e.dst = d;
		e.color = c;
		g.edges.push_back(e);
	};

	for (const auto& [k, bits] : eng.edges()) {
		auto s = box.find(k.first), d = box.find(k.second);
		if (s == box.end() || d == box.end()) continue;

		if (bits & engine_t::E_DIRECT) edge(s->second, d->second, C_PASS);
		if (bits & engine_t::E_VIRTUAL) edge(s->second, d->second, C_VIRTUAL);

		// audio handed back to the caller
		const func_rec_t& callee = eng.funcs().at(k.second);
		if (!callee.sum.ret.empty() || !callee.sum.mem.empty())
			edge(d->second, s->second, C_BACK);
	}

	// where the signal leaves what is followed; one box per library
	std::map<qstring, int> libs;
	for (const call_note_t& c : eng.notes()) {
		if (c.kind == call_note_t::VIRTUAL) continue;
		auto from = box.find(c.func);
		if (from == box.end()) continue;

		int to;
		if (c.kind == call_note_t::LIBRARY && libs.count(c.what) != 0) {
			to = libs[c.what];
		} else {
			ui::graph_node_t n;
			n.bg = B_LOST;
			if (c.kind == call_note_t::LIBRARY) {
				n.text = c.what;
				n.note = "library";
				n.hint.sprnt("library %s, no model of what it does with audio",
					c.what.c_str());
			} else {
				n.ea = c.site;
				n.text = "unresolved call";
				n.note.sprnt("args %s", c.args.c_str());
				n.hint.sprnt(
					"%s\n%s", ui::where(c.site).c_str(), c.what.c_str());
			}
			to = int(g.nodes.size());
			g.nodes.push_back(std::move(n));
			if (c.kind == call_note_t::LIBRARY) libs[c.what] = to;
		}
		edge(from->second, to, C_LOST);
	}

	return g;
}

} // namespace rv::taint
