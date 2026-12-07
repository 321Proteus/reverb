/**
 * @file devirt.cpp
 * @brief Virtual call targets
 */
#include "devirt.hpp"
#include "detail.hpp"
#include "cxx/vtable/layout.hpp"
#include "cxx/vtable/model.hpp"
#include "core/log.hpp"
#include "db/read.hpp"
#include <set>

namespace rv::vtbl {

using namespace detail;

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

bool devirt_t::from_struct(cfunc_t* cf, const vcall_t& vc, size_t idx,
	const defs_t* defs, std::vector<vtarget_t>& out, qstring* how) const {
	if (struct_ctors_.empty()) return false;
	const defs_t& d = *defs;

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
