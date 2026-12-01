/**
 * @file devirt.cpp
 * @brief Virtual call targets
 */
#include "devirt.hpp"
#include "layout.hpp"
#include "model.hpp"
#include "core/log.hpp"
#include "db/read.hpp"
#include "decomp/ctree.hpp"
#include "decomp/stores.hpp"
#include <algorithm>
#include <funcs.hpp>
#include <set>

namespace rv::vtbl {

namespace {

/**
 * @brief The right sides of the locals assigned exactly once
 */
struct defs_t : public ctree_visitor_t {
	std::map<int, cexpr_t*> rhs;
	std::map<int, int> count;

	defs_t() : ctree_visitor_t(CV_FAST) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		const cexpr_t* l = strip_casts(e->x);
		if (l->op == cot_var) {
			count[l->v.idx]++;
			rhs[l->v.idx] = e->y;
		}
		return 0;
	}

	cexpr_t* single(int var) const {
		auto c = count.find(var);
		return c != count.end() && c->second == 1 ? rhs.at(var) : nullptr;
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
	if (out.declared.empty()) {
		out.declared = pointee_name(obj->type);
		if (out.declared.empty())
			out.declared = pointee_name(strip_casts(obj)->type);
		if (out.declared.empty()) out.declared = pointee_name(out.obj->type);
		if (out.declared.empty()) out.declared = returned_class(out.obj);
	}

	return true;
}

void devirt_t::build(const rtti::class_hierarchy& classes) {
	h_ = &classes;
	sub_of_.clear();
	extent_.clear();
	slots_of_.clear();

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

	rv_log("Devirtualization: %u classes, %u vtables, %u slots",
		unsigned(h_->size()), unsigned(sub_of_.size()),
		unsigned(slots_of_.size()));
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

	for (const vtarget_t& o : out)
		if (o.func == t.func && o.this_delta == t.this_delta) return;
	out.push_back(t);
}

bool devirt_t::from_this(ea_t func, const vcall_t& vc, size_t idx,
	std::vector<vtarget_t>& out, qstring* how) const {
	auto [lo, hi] = slots_of_.equal_range(func);
	if (lo == hi) return false;

	std::set<ea_t> classes;
	for (auto it = lo; it != hi; ++it) {
		const auto [vt, j] = it->second;
		const ea_t ti = h_->class_of_vtable(vt);
		classes.insert(ti);

		const ea_t target =
			vc.sub == 0 ? vt : vtable_at(ti, sub_of_.at(vt) + sval_t(vc.sub));
		add_slot(target, idx, out);
	}

	if (how != nullptr) {
		const rtti::class_node* n = h_->find(*classes.begin());
		how->sprnt("this of %s%s", n != nullptr ? n->info.name.c_str() : "?",
			classes.size() > 1
				? qstring()
					  .sprnt(" and %u more", unsigned(classes.size() - 1))
					  .c_str()
				: "");
	}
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

std::vector<vtarget_t> devirt_t::resolve(
	cfunc_t* cf, cexpr_t* call, qstring* how, const char* hint) const {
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

	// the object is this, through copies
	bool is_this = false;
	if (!cf->argidx.empty()) {
		defs_t d;
		d.apply_to(&cf->body, nullptr);
		const cexpr_t* o = follow(vc.obj, d);
		is_this = o->op == cot_var && o->v.idx == cf->argidx[0];
	}

	if (is_this && from_this(cf->entry_ea, vc, idx, out, how) && !out.empty())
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
