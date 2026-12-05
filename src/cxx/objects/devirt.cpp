/**
 * @file devirt.cpp
 * @brief Virtual call targets
 */
#include "devirt.hpp"
#include "cxx/vtable/layout.hpp"
#include "cxx/vtable/model.hpp"
#include "core/log.hpp"
#include "db/read.hpp"
#include "decomp/ctree.hpp"
#include "decomp/call.hpp"
#include "decomp/analysis.hpp"
#include "decomp/returns.hpp"
#include "decomp/stores.hpp"
#include "cxx/objects/chain.hpp"
#include <algorithm>
#include <funcs.hpp>
#include <set>
#include <xref.hpp>

namespace rv::vtbl {

namespace {

/**
 * @brief The right sides of the locals, for those assigned once or always
 * the same value: `v100 = *(__int64 **)a1` on two paths
 */
struct defs_t : public ctree_visitor_t {
	std::map<int, std::vector<cexpr_t*>> rhs;

	defs_t() : ctree_visitor_t(CV_FAST) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		const cexpr_t* l = strip_casts(e->x);
		if (l->op == cot_var) rhs[l->v.idx].push_back(e->y);
		return 0;
	}

	/** Locals followed when comparing right sides */
	static constexpr int SAME_DEPTH = 3;

	cexpr_t* single(int var, int depth = SAME_DEPTH) const {
		auto it = rhs.find(var);
		if (it == rhs.end()) return nullptr;

		const std::vector<cexpr_t*>& v = it->second;
		if (v.size() == 1) return v.front();
		if (depth <= 0) return nullptr;

		for (size_t i = 1; i < v.size(); i++)
			if (!same(v.front(), v[i], depth - 1)) return nullptr;
		return v.front();
	}

	/**
	 * Whether a and b compute the same value: casts aside, locals replaced
	 * by their single right side. `*v100` is `**(_QWORD **)a1` with
	 * `v100 = *(__int64 **)a1`
	 */
	bool same(const cexpr_t* a, const cexpr_t* b, int depth) const {
		a = strip_casts(const_cast<cexpr_t*>(a));
		b = strip_casts(const_cast<cexpr_t*>(b));
		if (a == nullptr || b == nullptr) return false;

		if (a->op == cot_var && b->op == cot_var && a->v.idx == b->v.idx)
			return true;
		if (depth > 0) {
			if (a->op == cot_var)
				if (const cexpr_t* r = single(a->v.idx, depth - 1))
					return same(r, b, depth - 1);
			if (b->op == cot_var)
				if (const cexpr_t* r = single(b->v.idx, depth - 1))
					return same(a, r, depth - 1);
		}
		if (a->op != b->op) return false;

		switch (a->op) {
		case cot_var: return false; // different locals
		case cot_num: return a->numval() == b->numval();
		case cot_obj: return a->obj_ea == b->obj_ea;
		case cot_ptr:
			return a->type.get_size() == b->type.get_size() &&
				   same(a->x, b->x, depth);
		case cot_memptr:
		case cot_memref: return a->m == b->m && same(a->x, b->x, depth);
		case cot_ref:	 return same(a->x, b->x, depth);
		case cot_add:
		case cot_sub:
		case cot_idx:
			return same(a->x, b->x, depth) && same(a->y, b->y, depth) &&
				   (a->op != cot_add && a->op != cot_sub ||
					   scaled_off(a, 1) == scaled_off(b, 1));
		default: return false; // calls and the rest: not followed
		}
	}
};

/** @brief @p e, through the locals assigned once */
cexpr_t* follow(cexpr_t* e, const defs_t& d) {
	e = strip_casts(e);

	for (int i = 0; i < 4 && e != nullptr && e->op == cot_var; i++) {
		cexpr_t* r = d.single(e->v.idx);
		if (r == nullptr) break;
		e = strip_casts(r);
	}

	return e;
}

/**
 * @brief Splits a load into the pointer it reads through and a constant byte
 * offset: `*(p + k)`, `p->m`, `p[k]`
 */
bool split_load(cexpr_t* e, cexpr_t*& base, int64& off) {
	switch (e->op) {

	case cot_ptr: {
		cexpr_t* a = strip_casts(e->x);

		if (a->op == cot_add || a->op == cot_sub) {
			const cexpr_t* y = strip_casts(a->y);
			if (y->op != cot_num) return false; // indexed: not a slot

			int64 k = int64(y->numval());
			if (a->op == cot_sub) k = -k;

			base = a->x;
			off = scaled_off(a, k);
			return true;
		}

		base = a;
		off = 0;
		return true;
	}

	case cot_memptr:
		base = e->x;
		off = e->m;
		return true;

	case cot_idx: {
		const cexpr_t* y = strip_casts(e->y);
		const size_t es = e->type.get_size();
		if (y->op != cot_num || es == BADSIZE) return false;

		base = e->x;
		off = int64(y->numval()) * int64(es);

		return true;
	}

	default: return false;
	}
}

/** @brief The name of the struct @p t points to, or empty */
qstring pointee_name(const tinfo_t& t) {
	qstring n;
	if (!t.is_ptr()) return n;

	const tinfo_t p = t.get_pointed_object();
	if (p.is_struct() || p.is_union()) p.get_type_name(&n);
	return n;
}

/**
 * @brief The class a call returns by its callee's declared prototype:
 * `v102 = changes->addParameterData(...)` returns `IParamValueQueue *` even
 * when Hex-Rays casts the call to return `__int64`
 */
qstring returned_class(cexpr_t* e) {
	e = strip_casts(e);
	if (e == nullptr || e->op != cot_call) return {};

	const cexpr_t* fn = strip_casts(e->x);
	if (fn->op != cot_memptr && fn->op != cot_memref && fn->op != cot_obj)
		return {};

	tinfo_t t = fn->type;
	if (t.is_funcptr()) t = t.get_pointed_object();
	func_type_data_t ft;
	if (!t.get_func_details(&ft)) return {};
	return pointee_name(ft.rettype);
}

} // namespace

bool read_vcall(cfunc_t* cf, cexpr_t* call, vcall_t& out) {
	if (call == nullptr || call->op != cot_call) return false;

	defs_t d;
	d.apply_to(&cf->body, nullptr);

	// the slot: *(vptr + k)
	cexpr_t* slot = follow(call->x, d);
	cexpr_t* vptr;
	if (!split_load(slot, vptr, out.slot_off)) return false;

	// typed: obj->__vftable->method, the vtable type names the class
	qstring vt_name = pointee_name(vptr->type);
	if (vt_name.ends_with("_vtbl")) {
		vt_name.resize(vt_name.length() - 5);
		out.declared = vt_name;
	}

	// the vptr: *(obj + sub)
	vptr = follow(vptr, d);
	cexpr_t* obj;
	if (!split_load(vptr, obj, out.sub)) return false;

	// through the local it was put in: v5 = data->outputParameterChanges
	out.obj = follow(obj, d);
	if (!typed_field(out.obj, out.field_of, out.field_off))
		out.field_of.clear();
	if (out.declared.empty()) {
		out.declared = pointee_name(obj->type);
		if (out.declared.empty())
			out.declared = pointee_name(strip_casts(obj)->type);
		if (out.declared.empty()) out.declared = pointee_name(out.obj->type);
		if (out.declared.empty()) out.declared = returned_class(out.obj);
	}

	return true;
}

namespace {

/**
 * @brief Whether @p e is `this` of @p cf plus a constant, through locals
 * assigned once; @p k receives the constant
 */
bool is_this_plus(const cfunc_t* cf, cexpr_t* e, const defs_t& d, sval_t& k) {
	if (cf->argidx.empty() || e == nullptr) return false;
	e = follow(e, d);
	k = 0;

	if (e->op == cot_add || e->op == cot_sub) {
		const cexpr_t* y = strip_casts(e->y);
		if (y->op != cot_num) return false;
		int64 n = int64(y->numval());
		if (e->op == cot_sub) n = -n;
		k = sval_t(scaled_off(e, n));
		e = follow(e->x, d);
	}
	return e->op == cot_var && e->v.idx == cf->argidx[0];
}

/** @brief Collects the assignments of a function */
struct asg_collector_t : public ctree_visitor_t {
	std::vector<cexpr_t*> asgs;
	asg_collector_t() : ctree_visitor_t(CV_FAST) {}
	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op == cot_asg) asgs.push_back(e);
		return 0;
	}
};

/** @brief Constructor calls followed for one member at most */
constexpr int MAX_DEPTH = 4;

/** @brief Calls a struct's builder passes it to, followed for its members */
constexpr int MAX_STRUCT_CALLS = 2;

} // namespace

bool devirt_t::this_plus(cfunc_t* cf, cexpr_t* e, sval_t& k) {
	defs_t d;
	d.apply_to(&cf->body, nullptr);
	return is_this_plus(cf, e, d, k);
}

void devirt_t::build(const rtti::class_hierarchy& classes,
	const ctor_index_t* ctors, const object_index_t* objects) {
	h_ = &classes;
	ctors_ = ctors;
	objects_ = objects;
	sub_of_.clear();
	extent_.clear();
	slots_of_.clear();
	class_of_ctor_.clear();
	members_.clear();

	for (const auto& [ti, n] : h_->nodes())
		for (const ea_t vt : n.vtables) {
			rtti::class_info ci;
			sub_of_[vt] = rtti::parse_rtti(vt, &ci) ? ci.sub_offset : 0;

			const size_t ext = extent(vt);
			extent_[vt] = ext;
			for (size_t j = 0; j < ext; j++) {
				const ea_t f = read_slot(vt, j);
				if (is_slot_target(f))
					slots_of_.emplace(f, std::make_pair(vt, j));
			}
		}

	if (ctors_ != nullptr)
		for (const auto& [ti, fs] : *ctors_)
			for (const ea_t f : fs)
				class_of_ctor_[f] = ti;

	rv_log("Devirtualization: %u classes, %u vtables, %u slots, %u "
		   "constructors",
		unsigned(h_->size()), unsigned(sub_of_.size()),
		unsigned(slots_of_.size()), unsigned(class_of_ctor_.size()));
}

ea_t devirt_t::vtable_at(ea_t ti, sval_t sub) const {
	const rtti::class_node* n = h_->find(ti);
	if (n == nullptr) return BADADDR;

	for (const ea_t vt : n->vtables) {
		auto it = sub_of_.find(vt);
		if (it != sub_of_.end() && it->second == sub) return vt;
	}
	return BADADDR;
}

qstring devirt_t::class_name(ea_t ti) const {
	const rtti::class_node* n = h_->find(ti);
	return n != nullptr ? n->info.name : qstring("?");
}

class_set_t devirt_t::classes_of(ea_t func) const {
	class_set_t out;
	auto [lo, hi] = slots_of_.equal_range(func);
	for (auto it = lo; it != hi; ++it) {
		const ea_t vt = it->second.first;
		const ea_t ti = h_->class_of_vtable(vt);
		if (ti != BADADDR) out.insert({ ti, sub_of_.at(vt) });
	}
	return out;
}

void devirt_t::add_slot(
	ea_t vt, size_t idx, std::vector<vtarget_t>& out) const {
	auto e = extent_.find(vt);
	if (vt == BADADDR || e == extent_.end() || idx >= e->second) return;

	vtarget_t t;
	t.func = read_slot(vt, idx);
	if (!is_slot_target(t.func) || is_pure_virtual(t.func)) return;

	ea_t target;
	sval_t delta;
	if (adjustor_thunk(t.func, &target, &delta) && is_slot_target(target)) {
		t.func = target;
		t.this_delta = delta;
	}
	t.cls = h_->class_of_vtable(vt);
	t.sub = sub_of_.at(vt) + t.this_delta;

	for (const vtarget_t& o : out)
		if (o.func == t.func && o.this_delta == t.this_delta) return;
	out.push_back(t);
}

void devirt_t::var_classes(cfunc_t* cf, int var, const void* defs, int depth,
	sval_t k, class_set_t& out) const {
	const defs_t& d = *static_cast<const defs_t*>(defs);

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

void devirt_t::expr_classes(cfunc_t* cf, cexpr_t* e, const void* defs,
	int depth, class_set_t& out) const {
	if (depth > MAX_DEPTH || e == nullptr) return;
	const defs_t& d = *static_cast<const defs_t*>(defs);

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

bool devirt_t::from_struct(cfunc_t* cf, const vcall_t& vc, size_t idx,
	const void* defs, std::vector<vtarget_t>& out, qstring* how) const {
	if (struct_ctors_.empty()) return false;
	const defs_t& d = *static_cast<const defs_t*>(defs);

	// *(p + off), p a pointer to the struct (or a local holding one)
	cexpr_t* base;
	int64 moff;
	if (!split_load(vc.obj, base, moff)) return false;

	qstring type = pointee_name(base->type);
	if (type.empty()) type = pointee_name(strip_casts(base)->type);
	if (type.empty()) type = pointee_name(follow(base, d)->type);
	if (type.empty() || struct_ctors_.count(type) == 0) return false;

	const class_set_t& m = struct_member_classes(type, sval_t(moff));
	for (const auto& [ti, sub] : m)
		add_slot(vtable_at(ti, sub + sval_t(vc.sub)), idx, out);

	if (out.empty()) return false;
	if (how != nullptr)
		how->sprnt("member +0x%llX of %s: %s%s", (unsigned long long)moff,
			type.c_str(), class_name(m.begin()->first).c_str(),
			m.size() > 1 ? " and others" : "");
	return true;
}

bool devirt_t::from_field(ea_t func, const vcall_t& vc, size_t idx,
	std::vector<vtarget_t>& out, qstring* how) const {
	if (vc.field_of.empty() || objects_ == nullptr) return false;

	tinfo_t st;
	if (!st.get_named_type(nullptr, vc.field_of.c_str())) return false;
	const size_t ssize = st.get_size();
	if (ssize == BADSIZE) return false;

	// the classes storing func, the struct its object field is in, and a
	// pointer to themselves in that field: the struct lies in the object at
	// self - field, and func in one of its pointer members
	class_set_t found;
	auto [flo, fhi] = objects_->funcs.equal_range(func);
	for (auto f = flo; f != fhi; ++f) {
		const auto [cls, at] = f->second;
		auto [slo, shi] = objects_->self.equal_range(cls);
		for (auto s = slo; s != shi; ++s) {
			const auto [self_at, k] = s->second;
			const sval_t rel = at - (self_at - sval_t(vc.field_off));
			if (rel < 0 || size_t(rel) >= ssize) continue;

			udm_t m;
			m.offset = uint64(rel) * 8;
			if (st.find_udm(&m, STRMEM_OFFSET) < 0 || !m.type.is_ptr() ||
				m.offset != uint64(rel) * 8)
				continue;
			found.insert({ cls, k });
		}
	}
	if (found.empty()) return false;

	// the stored class, or any class derived from it
	unsigned classes = 0;
	for (const auto& [ti, n] : h_->nodes())
		for (const auto& [cls, sub] : found) {
			sval_t base = -1;
			if (ti == cls) base = 0;
			else
				for (const rtti::base_info& b : n.info.bases)
					if (!b.is_virtual && b.typeinfo == cls) {
						base = b.offset;
						break;
					}
			if (base < 0) continue;

			classes++;
			add_slot(vtable_at(ti, base + sub + sval_t(vc.sub)), idx, out);
		}

	if (out.empty()) return false;
	if (how != nullptr)
		how->sprnt("%s::+0x%llX points back to %s, %u class(es)",
			vc.field_of.c_str(), (unsigned long long)vc.field_off,
			class_name(found.begin()->first).c_str(), classes);
	return true;
}

bool devirt_t::from_declared(const vcall_t& vc, size_t idx,
	std::vector<vtarget_t>& out, qstring* how) const {
	const qstring s = rtti::short_name(vc.declared);
	if (s.empty()) return false;

	unsigned classes = 0;
	for (const auto& [ti, n] : h_->nodes()) {
		sval_t base = 0;
		bool match = rtti::short_name(n.info.name) == s;

		for (size_t i = 0; !match && i < n.info.bases.size(); i++) {
			const rtti::base_info& b = n.info.bases[i];
			if (!b.is_virtual && rtti::short_name(b.name) == s) {
				base = b.offset;
				match = true;
			}
		}
		if (!match) continue;

		classes++;
		add_slot(vtable_at(ti, base + sval_t(vc.sub)), idx, out);
	}

	if (classes == 0) return false;
	if (how != nullptr)
		how->sprnt("declared %s, %u class(es)", vc.declared.c_str(), classes);

	return true;
}

std::vector<vtarget_t> devirt_t::resolve(cfunc_t* cf, cexpr_t* call,
	qstring* how, const char* hint, const class_set_t* self_in) const {
	std::vector<vtarget_t> out;

	vcall_t vc;
	if (!read_vcall(cf, call, vc)) {
		if (how != nullptr) *how = "not a vtable load";
		return out;
	}

	const int psz = ptr_size();
	if (vc.slot_off < 0 || vc.slot_off % psz != 0) {
		if (how != nullptr) how->sprnt("slot offset %lld", vc.slot_off);
		return out;
	}
	const size_t idx = size_t(vc.slot_off / psz);

	defs_t d;
	d.apply_to(&cf->body, nullptr);

	// what this may be: by the slots holding the function, or from its caller
	class_set_t self = classes_of(cf->entry_ea);
	if (self_in != nullptr) self.insert(self_in->begin(), self_in->end());

	// a call on this (+k)
	sval_t k;
	if (!self.empty() && is_this_plus(cf, vc.obj, d, k)) {
		for (const auto& [ti, sub] : self)
			add_slot(vtable_at(ti, sub + k + sval_t(vc.sub)), idx, out);
		if (!out.empty()) {
			if (how != nullptr)
				how->sprnt("this of %s%s",
					class_name(self.begin()->first).c_str(),
					self.size() > 1
						? qstring()
							  .sprnt(" and %u more", unsigned(self.size() - 1))
							  .c_str()
						: "");
			return out;
		}
	}

	// a call on a member of this: *(this + off), by what the constructors
	// store there
	cexpr_t* base;
	int64 moff;
	if (!self.empty() && split_load(vc.obj, base, moff) &&
		is_this_plus(cf, base, d, k)) {
		std::set<ea_t> found;
		for (const auto& [ti, sub] : self)
			for (const auto& [m, msub] :
				member_classes(ti, sub + k + sval_t(moff))) {
				found.insert(m);
				add_slot(vtable_at(m, msub + sval_t(vc.sub)), idx, out);
			}

		if (!out.empty()) {
			if (how != nullptr)
				how->sprnt("member +0x%llX of %s: %s%s",
					(unsigned long long)(moff + k),
					class_name(self.begin()->first).c_str(),
					class_name(*found.begin()).c_str(),
					found.size() > 1 ? " and others" : "");
			return out;
		}
	}

	// a member of a struct a format knows the builder of: instance->plugin
	if (from_struct(cf, vc, idx, &d, out, how)) return out;

	// loaded from a typed field the constructors set: effect->object
	if (vc.declared.empty() && from_field(cf->entry_ea, vc, idx, out, how))
		return out;

	if (vc.declared.empty() && hint != nullptr) vc.declared = hint;
	if (!vc.declared.empty()) {
		if (from_declared(vc, idx, out, how)) return out;
		if (how != nullptr)
			how->sprnt("slot %u of %s, which no class in the binary "
					   "implements (a host object)",
				unsigned(idx), vc.declared.c_str());
		return out;
	}

	if (how != nullptr && out.empty())
		how->sprnt("slot %u, class of the object unknown", unsigned(idx));
	return out;
}

} // namespace rv::vtbl
