/**
 * @file engine.cpp
 * @brief Interprocedural audio taint, see engine.hpp.
 */
#include "engine.hpp"
#include "library.hpp"
#include "core/log.hpp"
#include "decomp/analysis.hpp"
#include "decomp/ctree.hpp"
#include <algorithm>
#include <name.hpp>

namespace rv::taint {

/** @brief Joins map @p src into @p dst; true if anything grew */
template <class K>
static bool merge_map(
	std::map<K, taint_val_t>& dst, const std::map<K, taint_val_t>& src) {
	bool grew = false;

	for (const auto& [k, v] : src)
		grew |= dst[k].merge(v);

	return grew;
}

bool entry_t::merge(const entry_t& o) {
	const bool a = merge_map(args, o.args);
	return merge_map(mem, o.mem) || a;
}

int entry_t::min_args() const {
	int n = 0;
	for (const auto& [pos, v] : args)
		n = std::max(n, pos + 1);

	for (const auto& [k, v] : mem)
		n = std::max(n, k.first + 1);

	return n;
}

bool summary_t::merge(const summary_t& o) {
	const bool r = ret.merge(o.ret);
	return merge_map(mem, o.mem) || r;
}

bool engine_t::once(ea_t key) { return logged_.insert(key).second; }

void engine_t::enqueue(ea_t ea) {
	func_rec_t& r = funcs_[ea];
	if (r.queued) return;

	r.queued = true;
	queue_.push_back(ea);
}

void engine_t::add_seed(ea_t ea, int arg, const taint_val_t& v) {
	func_rec_t& r = funcs_[ea];
	r.depth = 0;
	r.entry.args[arg].merge(v);
	enqueue(ea);
}

void engine_t::run() {
	while (!queue_.empty()) {
		const ea_t ea = queue_.front();
		queue_.pop_front();
		analyze(ea);
	}
}

void engine_t::analyze(ea_t ea) {
	func_rec_t& rec = funcs_[ea];
	rec.queued = false;

	if (rec.runs >= lim_.max_runs) {
		if (once(ea)) {
			rv_log("Taint: %a walked %d times, stopping", ea, rec.runs);
			cap_hits_++;
		}
		return;
	}

	rec.runs++;

	cfuncptr_t cf = decompile_with_args(
		ea, rec.entry.min_args(), rec.site.empty() ? nullptr : &rec.site);
	if (cf == nullptr) return;

	const intvec_t& argidx = cf->argidx;
	taint_walker_t w(&*cf, dirs_, this);

	for (const auto& [pos, v] : rec.entry.args)
		if (size_t(pos) < argidx.size()) w.taint_var(argidx[pos], v);

	for (const auto& [k, v] : rec.entry.mem) {
		if (size_t(k.first) < argidx.size())
			w.state.regions[{ argidx[k.first], k.second }].merge(v);
	}

	cur_ = ea;
	w.run();
	cur_ = BADADDR;

	// funcs_ may have grown during the walk, rec is still valid
	rec.state = w.state;
	rec.walked = true;

	summary_t s;
	s.ret = w.state.ret;
	for (const auto& [k, v] : w.state.regions) {
		for (size_t pos = 0; pos < argidx.size(); pos++)
			if (argidx[pos] == k.first) s.mem[{ int(pos), k.second }].merge(v);
	}

	if (rec.sum.merge(s))
		for (ea_t c : rec.callers)
			enqueue(c);
}

/**
 * @brief The arguments of @p call its callee declares
 *
 * Hex-Rays casts a typed member to a guessed prototype when registers look
 * live, `changes->addParameterData(changes, &id, &index, stale_rcx)`; the
 * member keeps the real one.
 */
static size_t declared_args(const cexpr_t* call) {
	const size_t n = call->a->size();
	const cexpr_t* fn = strip_casts(call->x);
	if (fn->op != cot_memptr && fn->op != cot_memref) return n;

	tinfo_t t = fn->type;
	if (t.is_funcptr()) t = t.get_pointed_object();

	func_type_data_t ft;
	if (!t.get_func_details(&ft) || ft.is_vararg_cc()) return n;
	return std::min(n, ft.size());
}

taint_val_t engine_t::library_call(taint_walker_t& w, cexpr_t* call,
	const qstring& name, const std::vector<taint_val_t>& vals, bool any) {
	const lib_model_t m = lib_model(name.c_str());

	switch (m.kind) {
	case lib_kind_t::COPY:
		if (size_t(std::max(m.dst, m.src)) >= vals.size()) return {};

		w.copy(&call->a->at(m.dst), &call->a->at(m.src), call->ea);
		return w.eval(&call->a->at(m.dst));

	case lib_kind_t::IGNORE: return {};

	case lib_kind_t::MATH:	 {
		taint_val_t r;
		for (const taint_val_t& v : vals)
			if (v.is_sample()) r.merge(v);
		return r;
	}

	case lib_kind_t::NONE: break;
	}

	if (!any) return {};

	// an unknown function returning a float of samples is still math
	taint_val_t r;
	if (call->type.is_floating()) {
		for (const taint_val_t& v : vals)
			if (v.is_sample()) r.merge(v);
	}

	if (r.empty() && once(call->ea))
		rv_log("Taint: %a passes audio to library %s", call->ea, name.c_str());

	return r;
}

taint_val_t engine_t::on_call(taint_walker_t& w, cexpr_t* call) {
	if (call->a == nullptr) return {};

	const size_t nargs = declared_args(call);

	// what the call is handed
	std::vector<taint_val_t> vals(nargs);
	std::vector<pointee_t> ptees(nargs);
	std::vector<bool> has_ptee(nargs, false);

	entry_t e;

	for (size_t i = 0; i < nargs; i++) {
		cexpr_t* a = &call->a->at(i);
		vals[i] = w.eval(a);
		if (!vals[i].empty()) e.args[int(i)] = vals[i];

		has_ptee[i] = !vals[i].is_ptr() && w.pointee(a, ptees[i]);
		if (has_ptee[i]) {
			for (const auto& [off, v] : w.pointee_taint(ptees[i]))
				e.mem[{ int(i), off }].merge(v);
		}
	}

	const bool any = !e.args.empty() || !e.mem.empty();

	const cexpr_t* fn = strip_casts(call->x);
	if (fn->op != cot_obj) {
		if (any && once(call->ea)) {

			// `1 *2`: arg 1 is tainted, arg 2 points at taint
			qstring which;
			for (const auto& [pos, v] : e.args)
				which.cat_sprnt(" %d", pos);
			int last = -1;

			for (const auto& [k, v] : e.mem)
				if (k.first != last) which.cat_sprnt(" *%d", last = k.first);
			rv_log("Taint: %a indirect call with audio arguments (%s), "
				   "unresolved",
				call->ea, which.c_str() + 1);
		}

		if (any) w.add_role(R_PASS);

		return {};
	}

	const ea_t target = fn->obj_ea;
	if (is_library(target)) {
		qstring name;
		get_short_name(&name, target);
		return library_call(w, call, name, vals, any);
	}

	if (!any) return {};

	w.add_role(R_PASS);

	const ea_t callee = resolve_thunk(target);
	const int depth = funcs_[cur_].depth + 1;
	const bool fresh = funcs_.count(callee) == 0;

	if (fresh) {
		if (funcs_.size() >= lim_.max_funcs || depth > lim_.max_depth) {
			if (once(callee)) {
				rv_log("Taint: %a not followed (%s limit)", callee,
					depth > lim_.max_depth ? "depth" : "function count");
				cap_hits_++;
			}

			return {};
		}
	}

	func_rec_t& rec = funcs_[callee];
	rec.depth = fresh ? depth : std::min(rec.depth, depth);
	if (rec.first_caller == BADADDR && rec.depth != 0) rec.first_caller = cur_;

	rec.callers.insert(cur_);
	if (rec.site.empty()) rec.site = call->x->type;
	if (rec.entry.merge(e)) enqueue(callee);

	// what it hands back
	for (const auto& [k, v] : rec.sum.mem) {
		if (size_t(k.first) < nargs && has_ptee[k.first])
			w.taint_pointee(ptees[k.first], k.second, v);
	}

	return rec.sum.ret;
}

} // namespace rv::taint
