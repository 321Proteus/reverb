/**
 * @file walker.cpp
 * @brief Audio taint inside one decompiled function, see walker.hpp.
 */
#include "walker.hpp"
#include "decomp/ctree.hpp"
#include "decomp/sse.hpp"
#include "library.hpp"
#include <algorithm>

namespace rv::taint {

qstring roles_str(uint32 roles) {
	static const struct {
		uint32 bit;
		const char* name;
	} kNames[] = {
		{ R_READ, "read" },
		{ R_WRITE, "write" },
		{ R_PASS, "pass" },
		{ R_STASH, "stash" },
		{ R_COPY, "copy" },
	};

	qstring s;
	for (const auto& n : kNames) {
		if ((roles & n.bit) == 0) continue;

		if (!s.empty()) s.append(',');
		s.append(n.name);
	}

	return s.empty() ? qstring("none") : s;
}

/** @brief Element size pointer arithmetic in @p e scales by, at least 1 */
static int elem_size(const cexpr_t* e) {
	tinfo_t t = e->type;
	if (!t.is_ptr_or_array() && e->x != nullptr) t = e->x->type;
	const int es = t.is_ptr_or_array() ? int(t.get_ptrarr_objsize()) : 1;
	return es > 0 ? es : 1;
}

/** @brief The samples among @p a and @p b, joined */
static taint_val_t samples(const taint_val_t& a, const taint_val_t& b) {
	taint_val_t r;
	if (a.is_sample()) r.merge(a);
	if (b.is_sample()) r.merge(b);
	return r;
}

/** @brief Bytes searched above a split frame struct for its members */
static constexpr int64 FRAME_SPAN = 0x400;

/**
 * @brief Whether local @p var of @p cf is a stack object of its own that is
 * not an argument (stack arguments hold pointers on 32-bit x86)
 */
static bool frame_var(const cfunc_t* cf, int var) {
	if (!is_frame_object(cf, var)) return false;
	return !cf->mba->vars[var].is_arg_var();
}

taint_walker_t::taint_walker_t(
	cfunc_t* f, const std::vector<const dir_spec_t*>& dirs, call_hook_t* hook)
	: ctree_visitor_t(CV_FAST), cf(f), dirs_(dirs), hook_(hook) {
	const lvars_t& lv = *cf->get_lvars();
	for (size_t i = 0; i < lv.size(); i++)
		if (lv[i].is_stk_var() && !lv[i].is_arg_var())
			stk_vars_[lv[i].get_stkoff()] = int(i);
}

int taint_walker_t::run(int max_iter) {
	int passes = 0;
	do {
		changed_ = false;
		apply_to(&cf->body, nullptr);
		passes++;
	} while (changed_ && passes < max_iter);

	return passes;
}

qstring taint_walker_t::class_of(cexpr_t* e) {
	qstring n;
	e = strip_casts(e);
	if (e == nullptr) return n;

	tinfo_t t;
	if (const taint_val_t v = eval(e); v.is_ptr() && v.off == 0) t = v.type;
	else if (taint_val_t p; lvalue_ptr(e, p) && p.is_ptr())
		t = member_type(p, e->type);

	if (t.is_ptr()) {
		const tinfo_t o = t.get_pointed_object();
		if (o.is_udt()) o.get_type_name(&n);
	}
	return n;
}

void taint_walker_t::mark(uint32 role, ea_t ea) {
	state.roles |= role;
	if (role == R_READ && state.first_read == BADADDR) state.first_read = ea;
	if (role == R_WRITE && state.first_write == BADADDR) state.first_write = ea;
}

bool taint_walker_t::lvalue_ptr(cexpr_t* e, taint_val_t& ptr) {
	e = strip_casts(e);
	if (e == nullptr) return false;

	switch (e->op) {
	case cot_ptr:	 ptr = eval(e->x); return true;

	case cot_memptr: ptr = advance(eval(e->x), e->m); return true;

	case cot_idx:	 {
		const int es = elem_size(e);
		const cexpr_t* n = strip_casts(e->y);
		const int64 bytes =
			n->op == cot_num ? int64(n->numval()) * es : OFF_ANY;
		ptr = advance(eval(e->x), bytes, es);
		return true;
	}

	case cot_memref:
		if (!lvalue_ptr(e->x, ptr)) return false;
		ptr = advance(ptr, e->m);
		return true;

	default: return false;
	}
}

bool taint_walker_t::region_of(cexpr_t* e, region_key_t& out) const {
	loc_t l;
	int sz;

	if (!fold_lvalue(e, nullptr, l, sz) || l.var < 0)
		return array_slot(e, out); // src[i]

	// split stack structs share FRAME_ROOT; memory behind a pointer does not
	e = strip_casts(e);
	const bool through_ptr = e->op == cot_ptr || e->op == cot_memptr ||
							 (e->op == cot_idx && !e->x->type.is_array());
	if (through_ptr) underive(l);
	else if (frame_var(cf, l.var))
		frame_loc(cf, l);
	out = { l.var, l.off };

	return true;
}

bool taint_walker_t::array_slot(cexpr_t* e, region_key_t& out) const {
	e = strip_casts(e);
	if (e->op == cot_ptr) { // *(_OWORD *)&src[i]
		e = strip_casts(e->x);
		if (e->op != cot_ref) return false;
		e = strip_casts(e->x);
	}

	if (e->op != cot_idx) return false;
	const cexpr_t* a = strip_casts(e->x);
	if (a->op != cot_var || !a->type.is_array() || !frame_var(cf, a->v.idx))
		return false;

	// a key of its own, not slot 0: scratch arrays get reused
	out = { a->v.idx, OFF_ANY };
	return true;
}

taint_val_t taint_walker_t::eval_load(cexpr_t* e) {
	taint_val_t p;

	if (lvalue_ptr(e, p) && !p.empty()) {
		taint_val_t r = load(p, e->type, dirs_);
		if (r.is_sample()) mark(R_READ, e->ea);
		return r;
	}

	region_key_t k;
	if (region_of(e, k)) {
		auto it = state.regions.find(k);
		if (it != state.regions.end()) return it->second;
	}

	return {};
}

taint_val_t taint_walker_t::eval_helper(cexpr_t* call) {
	cexpr_t *ptr, *val;
	int size;

	if (sse_load(call, ptr, size)) {
		taint_val_t r = load(eval(ptr), call->type, dirs_);
		if (!r.is_sample()) return {};

		r.type = call->type; // the whole vector
		mark(R_READ, call->ea);

		return r;
	}

	if (sse_store(call, ptr, val, size))
		return {}; // a statement, see visit_expr

	const cexpr_t* fn = strip_casts(call->x);
	const lib_model_t m = lib_model(fn->helper);
	if (m.kind == lib_kind_t::COPY) {
		if (size_t(std::max(m.dst, m.src)) >= call->a->size()) return {};
		copy(&call->a->at(m.dst), &call->a->at(m.src), call->ea);
		return eval(&call->a->at(m.dst));
	}
	if (m.kind == lib_kind_t::IGNORE) return {};

	// arithmetic, shuffles and conversions of samples
	taint_val_t r;
	for (size_t i = 0; i < call->a->size(); i++) {
		const taint_val_t a = eval(&call->a->at(i));
		if (a.is_sample()) r.merge(a);
	}

	return r;
}

taint_val_t taint_walker_t::eval(cexpr_t* e) {
	if (e == nullptr) return {};

	if (is_assignment(e->op)) {
		taint_val_t v = eval(e->y);
		if (e->op != cot_asg) v.merge(eval(e->x));
		return v;
	}

	switch (e->op) {
	case cot_var: {
		auto it = state.vars.find(e->v.idx);
		return it != state.vars.end() ? it->second : taint_val_t{};
	}

	case cot_cast:
	case cot_postinc:
	case cot_postdec:
	case cot_preinc:
	case cot_predec:  return eval(e->x);

	case cot_ptr:
	case cot_idx:
	case cot_memptr:
	case cot_memref:  return eval_load(e);

	case cot_ref:	  {
		taint_val_t p;
		return lvalue_ptr(e->x, p) ? p : taint_val_t{};
	}

	case cot_add:
	case cot_sub: {
		const taint_val_t a = eval(e->x);
		const taint_val_t b = eval(e->y);
		const int es = elem_size(e);

		auto moved = [&](const taint_val_t& p, cexpr_t* idx, bool neg) {
			const cexpr_t* n = strip_casts(idx);
			int64 k = OFF_ANY;
			if (n->op == cot_num) {
				k = scaled_off(e, int64(n->numval()));
				if (neg) k = -k;
			}
			return advance(p, k, es);
		};

		if (a.is_ptr()) // p - q counts elements, it holds no audio
			return b.is_ptr() ? taint_val_t{}
							  : moved(a, e->y, e->op == cot_sub);
		if (b.is_ptr() && e->op == cot_add) return moved(b, e->x, false);

		return samples(a, b);
	}

	case cot_bor:
	case cot_xor:
	case cot_band:
	case cot_sshr:
	case cot_ushr:
	case cot_shl:
	case cot_mul:
	case cot_sdiv:
	case cot_udiv:
	case cot_smod:
	case cot_umod:
	case cot_fadd:
	case cot_fsub:
	case cot_fmul:
	case cot_fdiv: return samples(eval(e->x), eval(e->y));

	case cot_fneg:
	case cot_neg:
	case cot_bnot: return samples(eval(e->x), {});

	case cot_tern: {
		taint_val_t r = eval(e->y);
		r.merge(eval(e->z));
		return r;
	}

	case cot_comma: return eval(e->y);

	case cot_call:	{
		const cexpr_t* fn = strip_casts(e->x);
		if (fn->op == cot_helper && e->a != nullptr) return eval_helper(e);
		return hook_ != nullptr ? hook_->on_call(*this, e) : taint_val_t{};
	}

	default: return {};
	}
}

void taint_walker_t::store(cexpr_t* lhs, const taint_val_t& v, ea_t ea) {
	if (v.empty()) return;
	lhs = strip_casts(lhs);

	if (lhs->op == cot_var) {
		merge(state.vars[lhs->v.idx], v);
		return;
	}

	taint_val_t p;

	if (lvalue_ptr(lhs, p) && p.is_ptr()) {
		if (v.is_sample()) mark(R_WRITE, ea);
		return;
	}

	region_key_t k;
	if (!region_of(lhs, k)) return;

	merge(state.regions[k], v);

	const lvars_t& lv = *cf->get_lvars();
	if (k.first >= 0 && size_t(k.first) < lv.size() && lv[k.first].is_arg_var())
		state.roles |= R_STASH;
}

int idaapi taint_walker_t::visit_expr(cexpr_t* e) {

	if (is_assignment(e->op)) {
		store(e->x, eval(e), e->ea);
		return 0;
	}

	cexpr_t *ptr, *val;
	int size;
	if (sse_store(e, ptr, val, size)) {

		const taint_val_t v = eval(val);
		const taint_val_t p = eval(ptr);

		if (p.is_ptr()) {
			if (v.is_sample()) mark(R_WRITE, e->ea);
		} else if (!v.empty()) {
			cexpr_t* dst = strip_casts(ptr);

			if (dst->op == cot_ref) store(dst->x, v, e->ea);
			else {
				loc_t l;
				if (fold_addr(dst, nullptr, l) && l.var >= 0) {
					frame_loc(cf, l);
					merge(state.regions[{ l.var, l.off }], v);
				}
			}
		}

		return 0;
	}

	// sample loads anywhere, conditions included, and calls used as
	// statements (a call inside an assignment is evaluated twice, harmless)
	if (e->op == cot_ptr || e->op == cot_idx || e->op == cot_memptr ||
		e->op == cot_call)
		eval(e);

	return 0;
}

int idaapi taint_walker_t::visit_insn(cinsn_t* i) {
	if (i->op == cit_return && i->creturn != nullptr)
		merge(state.ret, eval(&i->creturn->expr));
	return 0;
}

bool taint_walker_t::pointee(cexpr_t* e, pointee_t& out) const {
	e = strip_casts(e);
	if (e == nullptr) return false;

	loc_t l;
	int64 bound = INT64_MAX;

	if (e->op == cot_ref) {
		cexpr_t* x = strip_casts(e->x);
		int sz;
		if (x->op == cot_var) {
			l = loc_t{ x->v.idx, 0 };
			const size_t ts = x->type.get_size();
			if (ts != BADSIZE && (x->type.is_udt() || x->type.is_array()))
				bound = int64(ts);
		} else if (!fold_lvalue(x, nullptr, l, sz) || l.var < 0) {
			return false;
		}

		const bool direct = x->op == cot_var || x->op == cot_memref ||
							(x->op == cot_idx && x->x->type.is_array());
		if (direct && frame_var(cf, l.var)) {
			frame_loc(cf, l);
			if (bound == INT64_MAX) bound = FRAME_SPAN; // a split struct
		}
	} else {
		if (!fold_addr(e, nullptr, l) || l.var < 0) return false;
		underive(l);

		// a local array decays to its own address
		const lvar_t& v = cf->mba->vars[l.var];
		if (v.type().is_array() && frame_var(cf, l.var)) {
			bound = int64(v.type().get_size()) - l.off;
			frame_loc(cf, l);
		}
	}

	// p + k, a member object of a heap object: not past the next one
	if (bound == INT64_MAX && l.off > 0) bound = sibling_bound(l.var, l.off);

	out.base = { l.var, l.off };
	out.bound = bound;
	return true;
}

void taint_walker_t::underive(loc_t& l) const {
	if (!derived_built_) {
		derived_built_ = true;

		// v = base + k everywhere it is assigned, base not a stack object
		struct finder_t : public ctree_visitor_t {
			const cfunc_t* cf;
			std::map<int, loc_t> seen;
			std::set<int> mixed;
			finder_t(const cfunc_t* f) : ctree_visitor_t(CV_FAST), cf(f) {}

			int idaapi visit_expr(cexpr_t* e) override {
				if (e->op != cot_asg) return 0;

				const cexpr_t* lhs = strip_casts(e->x);
				if (lhs->op != cot_var) return 0;

				const int v = lhs->v.idx;

				loc_t l;
				if (!fold_addr(strip_casts(e->y), nullptr, l)) {
					mixed.insert(v);
					return 0;
				}

				if (l.var == v) return 0; // v = v + 4, an increment
				if (l.var < 0 || frame_var(cf, l.var) || !lhs->type.is_ptr()) {
					mixed.insert(v);
					return 0;
				}

				auto [it, fresh] = seen.try_emplace(v, l);
				if (!fresh &&
					(it->second.var != l.var || it->second.off != l.off))
					mixed.insert(v);
				return 0;
			}
		} f(cf);
		f.apply_to(&cf->body, nullptr);

		for (const auto& [v, l] : f.seen)
			if (f.mixed.count(v) == 0) derived_[v] = l;
	}

	// a chain of them v2 = v1 + 8, v1 = a1 + 16
	for (int i = 0; i < 4; i++) {
		auto it = derived_.find(l.var);
		if (it == derived_.end()) return;
		l = loc_t{ it->second.var, it->second.off + l.off };
	}
}

int64 taint_walker_t::sibling_bound(int var, int64 off) const {
	if (!call_offs_built_) {
		call_offs_built_ = true;

		struct finder_t : public ctree_visitor_t {
			std::map<int, std::set<int64>>& out;

			finder_t(std::map<int, std::set<int64>>& o)
				: ctree_visitor_t(CV_FAST), out(o) {}

			int idaapi visit_expr(cexpr_t* e) override {
				if (e->op != cot_call || e->a == nullptr) return 0;
				for (carg_t& a : *e->a) {
					loc_t l;
					if (fold_addr(strip_casts(&a), nullptr, l) && l.var >= 0 &&
						l.off > 0)
						out[l.var].insert(l.off);
				}
				return 0;
			}

		} f(call_offs_);
		f.apply_to(&cf->body, nullptr);
	}

	auto it = call_offs_.find(var);
	if (it == call_offs_.end()) return INT64_MAX;

	auto next = it->second.upper_bound(off);
	return next == it->second.end() ? INT64_MAX : *next - off;
}

/** @brief Whether @p key lies inside @p p; @p rel receives its offset */
static bool inside(const pointee_t& p, const region_key_t& key, int64& rel) {
	if (key.first != p.base.first || key.second < p.base.second) return false;
	rel = key.second - p.base.second;
	return rel < p.bound;
}

std::map<int64, taint_val_t> taint_walker_t::pointee_taint(
	const pointee_t& p) const {
	std::map<int64, taint_val_t> out;
	int64 rel;

	for (const auto& [k, v] : state.regions)
		if (inside(p, k, rel)) out[rel].merge(v);

	// members of a split stack struct are locals of their own
	if (p.base.first == FRAME_ROOT)
		for (const auto& [stkoff, var] : stk_vars_) {
			auto it = state.vars.find(var);
			if (it != state.vars.end() &&
				inside(p, { FRAME_ROOT, int64(stkoff) }, rel))
				out[rel].merge(it->second);
		}
	return out;
}

void taint_walker_t::taint_pointee(
	const pointee_t& p, int64 off, const taint_val_t& v) {
	if (v.empty() || off < 0 || off >= p.bound) return;

	const region_key_t k{ p.base.first, p.base.second + off };
	merge(state.regions[k], v);

	if (k.first == FRAME_ROOT)
		if (auto it = stk_vars_.find(sval_t(k.second)); it != stk_vars_.end())
			taint_var(it->second, v);
}

void taint_walker_t::copy(cexpr_t* dst, cexpr_t* src, ea_t ea) {
	const taint_val_t s = eval(src);
	const taint_val_t d = eval(dst);

	if (s.is_ptr()) {
		add_role(R_COPY);
		if (d.is_ptr()) {
			if (s.at_samples()) mark(R_WRITE, ea); // samples into a buffer
			return;
		}

		// the destination now holds what the source points at
		cexpr_t* de = strip_casts(dst);
		if (de->op == cot_ref && strip_casts(de->x)->op == cot_var &&
			strip_casts(de->x)->type.is_array())
			de = strip_casts(de->x);
		if (de->op == cot_var) {
			taint_var(de->v.idx, s);
			return;
		}
	}

	// a struct holding tainted pointers, e.g. a buffer wrapper
	pointee_t sp, dp;
	if (!pointee(src, sp) || !pointee(dst, dp)) return;
	for (const auto& [off, v] : pointee_taint(sp))
		taint_pointee(dp, off, v);
}

} // namespace rv::taint
