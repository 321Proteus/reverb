#pragma once

/**
 * @file collector.hpp
 * @brief The store collector the class and factory infos are read with.
 */
#include "decomp/call.hpp"
#include "decomp/stores.hpp"
#include <map>
#include <set>
#include <utility>

namespace rv::vst3 {

/**
 * @brief A store_collector_t that also records the stores to globals and the
 * globals the function refers to
 */
struct factory_collector_t : public store_collector_t {
	std::set<ea_t> globals; /**< Every global the function refers to */

	/**
	 * The 16 constant bytes a local held when it was passed to a call (call
	 * site, local), such as the cid temporary of the `PClassInfo2`
	 * constructor: `v2 = xmmword_X; PClassInfo2(&info, &v2, ...)`
	 */
	std::map<std::pair<ea_t, int>, val_t> wide_args;

	factory_collector_t(const cfunc_t* f) : store_collector_t(f) {}

	/**
	 * @brief The 16 constant bytes last stored at the start of local @p var
	 */
	bool wide_value(int var, val_t& out) const {
		if (auto w = wide_vars.find(var); w != wide_vars.end()) {
			out = w->second;
			return true;
		}

		// *(_OWORD *)v2 = xmmword_X, into a char array
		for (auto it = stores.rbegin(); it != stores.rend(); ++it) {
			if (it->loc.var != var || it->loc.off != 0) continue;
			if (it->is_or || it->val.t != val_t::NUM || it->val.raw_len < 16)
				return false;

			out = it->val;
			return true;
		}

		return false;
	}

	/**
	 * @brief Records the 16-byte values of the locals passed to @p call
	 */
	void snapshot_args(cexpr_t* call) {
		for (carg_t& a : *call->a) {
			const call_arg_t r = read_call_arg(&a);
			val_t v;
			if (r.k == call_arg_t::VAR && wide_value(r.var, v))
				wide_args[{ call->ea, r.var }] = v;
		}
	}

	/**
	 * @brief Tracks `v2 = xmmword_X` into a 16-byte local, which the stores
	 * leave out
	 */
	void track_wide_var(cexpr_t* e) {
		cexpr_t* lhs = strip_casts(e->x);
		if (lhs->op != cot_var) return;

		const int var = lhs->v.idx;
		val_t v;
		ea_t src;
		if (lhs->type.get_size() == 16 && const_load(e->y, src) &&
			read_const(src, 16, v))
			wide_vars[var] = v;
		else
			wide_vars.erase(var);
	}

	/**
	 * @brief Records the assignment @p e to the global @p lhs as a store
	 */
	void add_global_store(cexpr_t* e, cexpr_t* lhs) {
		const size_t sz = lhs->type.get_size();
		if (sz == BADSIZE) return;

		store_t s;
		s.loc = loc_t{ GLOBAL_ROOT, int64(lhs->obj_ea) };
		s.size = int(sz);
		s.val = value_of(e->y);
		s.ea = e->ea;
		s.text = expr_str(e, cf);

		ea_t src = BADADDR;
		if (s.val.t == val_t::UNKNOWN && const_load(e->y, src))
			read_const(src, s.size, s.val);

		stores.push_back(std::move(s));
	}

	int idaapi visit_expr(cexpr_t* e) override {

		if (e->op == cot_obj) globals.insert(e->obj_ea);
		if (e->op == cot_call && e->a != nullptr) snapshot_args(e);

		if (e->op == cot_asg) {
			cexpr_t* lhs = strip_casts(e->x);
			if (lhs->op == cot_obj) {
				add_global_store(e, lhs);
				return 0;
			}
			if (add_wide_store(e)) return 0;
			track_wide_var(e);
		}

		return store_collector_t::visit_expr(e);
	}

	/**
	 * @brief Records `*(__m128i *)a3 = v12` with v12 holding 16 constant bytes,
	 * `v12 = _mm_loadu_si128(&xmmword_X)` (the cid of DPF's `getClassInfo`)
	 */
	bool add_wide_store(cexpr_t* e) {
		const cexpr_t* rhs = strip_casts(e->y);
		if (rhs->op != cot_var) return false;

		auto w = wide_vars.find(rhs->v.idx);
		store_t s;
		if (w == wide_vars.end() || !fold_lvalue(e->x, &alias, s.loc, s.size) ||
			s.size != 16)
			return false;

		s.val = w->second;
		s.ea = e->ea;
		s.text = expr_str(e, cf);
		stores.push_back(std::move(s));
		return true;
	}

private:
	std::map<int, val_t> wide_vars; /**<local -> its constant */
};

} // namespace rv::vst3
