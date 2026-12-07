/**
 * @file classes.cpp
 * @brief What objects may be: the classes built into locals, passed by
 * callers, and stored into members by constructors and struct builders
 */
#include "devirt.hpp"
#include "detail.hpp"
#include "cxx/vtable/ctree.hpp"
#include "core/log.hpp"
#include "db/segments.hpp"
#include "decomp/analysis.hpp"
#include "decomp/call.hpp"
#include "decomp/returns.hpp"
#include <funcs.hpp>
#include <set>
#include <xref.hpp>

namespace rv::vtbl {

using namespace detail;

void devirt_t::var_classes(cfunc_t* cf, int var, const defs_t* defs, int depth,
	sval_t k, class_set_t& out) const {
	const defs_t& d = *defs;

	// built here: its vptr is stored into it
	const ea_t vt = ctor_vtable(cf, var);
	if (vt != BADADDR && sub_of_.count(vt) != 0 && sub_of_.at(vt) == 0) {
		const ea_t ti = h_->class_of_vtable(vt);
		if (ti != BADADDR) {
			out.insert({ ti, k });
			return;
		}
	}

	// constructed by a call on it: X::X(v, ...)
	call_collector_t cc;
	cc.apply_to(&cf->body, nullptr);
	bool found = false;
	for (const call_t& c : cc.calls) {
		if (c.callee == BADADDR || c.args.empty() ||
			c.args[0].k != call_arg_t::VAR || c.args[0].var != var)
			continue;

		const ea_t f = resolve_thunk(c.callee);
		auto known = class_of_ctor_.find(f);
		if (known != class_of_ctor_.end()) {
			out.insert({ known->second, k });
			found = true;
			continue;
		}

		cfuncptr_t ccf = decompile_at(f);
		if (ccf == nullptr || ccf->argidx.empty()) continue;
		const ea_t cvt = ctor_vtable(&*ccf, ccf->argidx[0]);
		const ea_t ti = cvt != BADADDR ? h_->class_of_vtable(cvt) : BADADDR;
		if (ti != BADADDR && sub_of_.at(cvt) == 0) {
			out.insert({ ti, k });
			found = true;
		}
	}
	if (found) return;

	// handed over from somewhere else: v = make()
	if (cexpr_t* r = d.single(var); r != nullptr) {
		expr_classes(cf, r, defs, depth + 1, out);
		return;
	}

	// a parameter: what the callers pass
	for (size_t i = 1; i < cf->argidx.size(); i++)
		if (cf->argidx[i] == var) {
			param_classes(cf->entry_ea, i, depth + 1, k, out);
			return;
		}
}

void devirt_t::param_classes(
	ea_t func, size_t pos, int depth, sval_t k, class_set_t& out) const {
	constexpr int MAX_CALLERS = 8;
	if (depth > MAX_DEPTH) return;

	int callers = 0;
	std::set<ea_t> seen;
	xrefblk_t xb;
	for (bool ok = xb.first_to(func, XREF_FAR); ok && callers < MAX_CALLERS;
		ok = xb.next_to()) {
		if (!xb.iscode) continue;
		const func_t* pf = get_func(xb.from);
		if (pf == nullptr || !seen.insert(pf->start_ea).second) continue;
		callers++;

		cfuncptr_t ccf = decompile_at(pf->start_ea);
		if (ccf == nullptr) continue;

		defs_t cd;
		cd.apply_to(&ccf->body, nullptr);

		struct finder_t : public ctree_visitor_t {
			ea_t func;
			std::vector<cexpr_t*> calls;
			finder_t(ea_t f) : ctree_visitor_t(CV_FAST), func(f) {}
			int idaapi visit_expr(cexpr_t* e) override {
				if (e->op != cot_call || e->a == nullptr) return 0;
				const cexpr_t* fn = strip_casts(e->x);
				if (fn->op == cot_obj && resolve_thunk(fn->obj_ea) == func)
					calls.push_back(e);
				return 0;
			}
		} f(func);
		f.apply_to(&ccf->body, nullptr);

		for (cexpr_t* c : f.calls) {
			if (pos >= c->a->size()) continue;
			class_set_t got;
			expr_classes(&*ccf, &c->a->at(pos), &cd, depth, got);
			for (const auto& [ti, sub] : got)
				out.insert({ ti, sub + k });
		}
	}
}

void devirt_t::expr_classes(cfunc_t* cf, cexpr_t* e, const defs_t* defs,
	int depth, class_set_t& out) const {
	if (depth > MAX_DEPTH || e == nullptr) return;
	const defs_t& d = *defs;

	e = follow(e, d);
	sval_t k = 0;
	if (e->op == cot_add) {
		const cexpr_t* y = strip_casts(e->y);
		if (y->op != cot_num) return;
		k = sval_t(scaled_off(e, int64(y->numval())));
		e = follow(e->x, d);
	}

	if (e->op == cot_var) {
		var_classes(cf, e->v.idx, defs, depth, k, out);
		return;
	}

	// a member of another object: what its constructors store there
	cexpr_t* base;
	int64 moff;
	if (k == 0 && e->type.get_size() == size_t(ptr_size()) &&
		split_load(e, base, moff)) {
		class_set_t owners;
		expr_classes(cf, base, defs, depth + 1, owners);
		for (const auto& [ti, sub] : owners) {
			const class_set_t& m = member_classes(ti, sub + sval_t(moff));
			out.insert(m.begin(), m.end());
		}
		return;
	}

	// what a function returns: createPluginFilter() { return new X; }
	if (e->op != cot_call) return;
	const cexpr_t* fn = strip_casts(e->x);
	if (fn->op != cot_obj) return;

	cfuncptr_t ccf = decompile_at(resolve_thunk(fn->obj_ea));
	loc_t l;
	if (ccf == nullptr || !return_loc(&*ccf, l) || l.var < 0) return;

	defs_t cd;
	cd.apply_to(&ccf->body, nullptr);
	var_classes(&*ccf, l.var, &cd, depth + 1, k + sval_t(l.off), out);
}

const class_set_t& devirt_t::member_classes(ea_t ti, sval_t off) const {
	auto [it, fresh] = members_.try_emplace({ ti, off });
	class_set_t& out = it->second;
	if (!fresh || ctors_ == nullptr) return out;

	// set by the class's constructors, or by those of the base holding it
	std::vector<std::pair<ea_t, sval_t>> where{ { ti, off } };
	if (const rtti::class_node* n = h_->find(ti))
		for (const rtti::base_info& b : n->info.bases)
			if (!b.is_virtual && b.offset <= off)
				where.push_back({ b.typeinfo, off - b.offset });

	for (const auto& [cls, o] : where) {
		auto cs = ctors_->find(cls);
		if (cs == ctors_->end()) continue;

		for (const ea_t ctor : cs->second)
			stored_classes(ctor, o, 0, out);
	}
	return out;
}

void devirt_t::stored_classes(
	ea_t func, sval_t off, int calls, class_set_t& out) const {
	cfuncptr_t cf = decompile_at(func);
	if (cf == nullptr || cf->argidx.empty()) return;

	defs_t d;
	d.apply_to(&cf->body, nullptr);
	asg_collector_t ac;
	ac.apply_to(&cf->body, nullptr);

	for (cexpr_t* a : ac.asgs) {
		// this->m = ..., possibly through a copy of this
		cexpr_t* base;
		int64 moff;
		sval_t k;
		cexpr_t* lhs = strip_casts(a->x);
		if (lhs->type.get_size() != size_t(ptr_size()) ||
			!split_load(lhs, base, moff) || !is_this_plus(&*cf, base, d, k) ||
			sval_t(moff) + k != off)
			continue;
		expr_classes(&*cf, a->y, &d, 0, out);
	}
	if (calls <= 0) return;

	// init(this + k, ...): its stores at off - k
	struct direct_calls_t : public ctree_visitor_t {
		std::vector<cexpr_t*> calls;
		direct_calls_t() : ctree_visitor_t(CV_FAST) {}
		int idaapi visit_expr(cexpr_t* e) override {
			if (e->op == cot_call && e->a != nullptr && !e->a->empty() &&
				strip_casts(e->x)->op == cot_obj)
				calls.push_back(e);
			return 0;
		}
	} dc;
	dc.apply_to(&cf->body, nullptr);

	std::set<std::pair<ea_t, sval_t>> done;
	for (cexpr_t* c : dc.calls) {
		sval_t k;
		const ea_t f = resolve_thunk(strip_casts(c->x)->obj_ea);
		if (f == func || !is_code_addr(f) ||
			!is_this_plus(&*cf, &c->a->at(0), d, k) ||
			!done.insert({ f, off - k }).second)
			continue;

		const func_t* pf = get_func(f);
		if (pf == nullptr || (pf->flags & FUNC_LIB) != 0) continue;
		stored_classes(f, off - k, calls - 1, out);
	}
}

const class_set_t& devirt_t::struct_member_classes(
	const qstring& type, sval_t off) const {
	auto [it, fresh] = struct_members_.try_emplace({ type, off });
	if (!fresh) return it->second;

	class_set_t found;
	auto [lo, hi] = struct_ctors_.equal_range(type);
	for (auto c = lo; c != hi; ++c)
		stored_classes(c->second, off, MAX_STRUCT_CALLS, found);

	class_set_t& out = struct_members_.at({ type, off });
	out = std::move(found);
	return out;
}

void devirt_t::add_struct_ctor(const qstring& type, ea_t func) {
	if (type.empty() || func == BADADDR) return;
	auto [lo, hi] = struct_ctors_.equal_range(type);
	for (auto it = lo; it != hi; ++it)
		if (it->second == func) return;
	struct_ctors_.emplace(type, func);
	struct_members_.clear();
	rv_log("Devirtualization: %s is built by %a", type.c_str(), func);
}

} // namespace rv::vtbl
