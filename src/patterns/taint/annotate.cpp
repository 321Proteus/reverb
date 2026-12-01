/**
 * @file annotate.cpp
 * @brief Comments and names from the taint, see annotate.hpp.
 */
#include "annotate.hpp"
#include "core/log.hpp"
#include "ui/progress.hpp"
#include "db/comments.hpp"
#include "decomp/analysis.hpp"
#include <name.hpp>
#include <set>

namespace rv::taint {

/** @brief First line of the function comment block */
static constexpr const char* HEAD = "REverb: DSP";

static qstring func_name(ea_t ea) {
	qstring n;
	if (ea != BADADDR) get_short_name(&n, ea);
	return n;
}

/** @brief `vst2_processReplacing(outputs), VST2 process outputs` */
static qstring seed_label(const seed_t& s) {
	const int arg = s.spec->arg;
	qstring an;

	tinfo_t t;
	func_type_data_t ft;
	if (get_tinfo(&t, s.func) && t.get_func_details(&ft) &&
		size_t(arg) < ft.size())
		an = ft[arg].name;
	if (an.empty()) an.sprnt("arg %d", arg);

	qstring r;
	r.sprnt(
		"%s(%s), %s", func_name(s.func).c_str(), an.c_str(), s.spec->reason);
	return r;
}

/** @brief The seed bits of everything a function is entered with */
static uint64 entry_seeds(const entry_t& e) {
	uint64 bits = 0;
	for (const auto& [pos, v] : e.args)
		bits |= v.seeds;
	for (const auto& [k, v] : e.mem)
		bits |= v.seeds;

	return bits;
}

static qstring comment(const func_rec_t& r, const std::vector<seed_t>& seeds) {
	qstring c;
	c.sprnt("%s (%s)", HEAD, roles_str(r.state.roles).c_str());
	if (r.depth > 0)
		c.cat_sprnt(", %d call(s) from a seed, via %s", r.depth,
			func_name(r.first_caller).c_str());

	const uint64 bits = entry_seeds(r.entry);
	for (size_t i = 0; i < seeds.size() && i < 64; i++)
		if ((bits & (uint64(1) << i)) != 0)
			c.cat_sprnt("\n  seed: %s", seed_label(seeds[i]).c_str());
	return c;
}

/** @brief A name Hex-Rays made up: `a1`, `v12` */
static bool default_name(const qstring& n) {
	if (n.length() < 2 || (n[0] != 'a' && n[0] != 'v')) return false;
	for (size_t i = 1; i < n.length(); i++)
		if (!qisdigit(n[i])) return false;

	return true;
}

/** @brief A type that says less than a shape: `__int64`, `void *`, `_QWORD *`
 */
static bool vague(const tinfo_t& t) {
	if (!t.is_ptr()) return t.is_integral();

	const tinfo_t p = t.get_pointed_object();
	return p.is_void() || p.is_integral();
}

/** @brief A rename (and maybe retype) of one local */
struct lvar_edit_t {
	lvar_t v;
	qstring name;
	tinfo_t type; ///< empty to keep the type
};

/**
 * @brief The renames of the tainted locals of @p ea, from the decompilation
 * its taint was found in
 */
static std::vector<lvar_edit_t> local_edits(ea_t ea, const func_rec_t& r) {
	std::vector<lvar_edit_t> out;
	cfuncptr_t cf = decompile_with_args(
		ea, r.entry.min_args(), r.site.empty() ? nullptr : &r.site);
	if (cf == nullptr) return out;

	const lvars_t& lv = *cf->get_lvars();
	std::set<qstring> used;
	for (const lvar_t& v : lv)
		used.insert(v.name);

	int n = 0;
	for (const auto& [idx, val] : r.state.vars) {
		if (val.empty() || idx < 0 || size_t(idx) >= lv.size()) continue;
		const lvar_t& v = lv[idx];
		if (v.has_user_name() || !default_name(v.name)) continue;

		lvar_edit_t e{ v, {}, {} };
		do
			e.name.sprnt("sig%d", n++);
		while (used.count(e.name) != 0);
		used.insert(e.name);

		// not arguments: their type is the prototype, and a ProcessData *
		// one would make the function a seed of the next run
		if (val.is_ptr() && val.off == 0 && !v.is_arg_var() &&
			!v.has_user_type() && vague(v.type()) &&
			v.width == int(val.type.get_size()))
			e.type = val.type;
		out.push_back(e);
	}
	return out;
}

void annotate(const engine_t& eng, const std::vector<seed_t>& seeds) {
	int funcs = 0, locals = 0;

	const int stale = remove_func_cmts(HEAD);

	ui::progress_t p("Commenting the DSP functions", eng.funcs().size());
	for (const auto& [ea, r] : eng.funcs()) {
		if (!p.step()) break;
		if (!r.walked) continue;

		replace_func_cmt(ea, HEAD, comment(r, seeds));
		funcs++;

		for (const lvar_edit_t& e : local_edits(ea, r))
			if (set_lvar(ea, e.v, e.name.c_str(),
					e.type.empty() ? nullptr : &e.type))
				locals++;
	}

	rv_log(
		"Taint: %d function(s) commented (%d old cleared), %d local(s) named",
		funcs, stale, locals);
}

} // namespace rv::taint
