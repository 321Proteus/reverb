/**
 * @file ctors.cpp
 * @brief Constructor and destructor labeling, see ctors.hpp.
 */
#include "ctors.hpp"
#include "cxx/vtable/apply.hpp"
#include "cxx/objects/chain.hpp"
#include "cxx/vtable/layout.hpp"
#include "core/log.hpp"
#include "ui/widgets/progress.hpp"
#include "decomp/analysis.hpp"
#include <funcs.hpp>
#include <map>
#include <algorithm>
#include <name.hpp>
#include <set>
#include <typeinf.hpp>
#include <xref.hpp>

namespace rv::vtbl {

namespace {

/** @brief Functions decompiled at most, the rest are left alone */
constexpr size_t MAX_CANDIDATES = 3000;

/** @brief `AudioBuffer` of `juce::AudioBuffer<float>` */
qstring bare_name(const qstring& cls) {
	qstring s = rtti::short_name(cls);
	const size_t lt = s.find('<');
	if (lt != qstring::npos) s.resize(lt);
	return s;
}

/**
 * @brief Whether REverb may rename @p f: a dummy name, or the `C::vfuncN` the
 * slot labeling gave it
 */
bool renamable(ea_t f) {
	const flags64_t fl = get_flags(f);
	if (has_dummy_name(fl)) return true;

	qstring cur;
	get_ea_name(&cur, f);
	return cur.find("::vfunc") != qstring::npos;
}

/** @brief Names @p f @p base, or `base_N` when the name is taken */
bool name_unique(ea_t f, const qstring& base) {
	qstring n = base;
	for (int k = 1; k < 32; k++) {
		if (set_name(f, n.c_str(), SN_NOWARN | SN_NOCHECK)) return true;
		n.sprnt("%s_%d", base.c_str(), k);
	}
	return false;
}

/**
 * @brief Types the first argument of @p f as `cls *`
 *
 * @param cf The decompiled @p f, or null to use its stored or guessed
 *           prototype
 */
bool type_this(ea_t f, cfunc_t* cf, const tinfo_t& cls) {
	if (is_userti(f)) return false;

	tinfo_t cur;
	func_type_data_t fd;
	const bool proto =
		cf != nullptr
			? cf->get_func_type(&cur)
			: get_tinfo(&cur, f) || guess_tinfo(&cur, f) == GUESS_FUNC_OK;
	if (!proto || !cur.get_func_details(&fd) || fd.empty()) return false;

	tinfo_t self;
	self.create_ptr(cls);
	fd[0].type = self;

	tinfo_t ft;
	return ft.create_func(fd) && apply_tinfo(f, ft, TINFO_DEFINITE);
}

/** @brief Destructor slots at the start of a vtable of @p abi */
size_t dtor_slots(rtti::class_info::abi_t abi) {
	// Itanium: complete and deleting; MSVC: the scalar deleting one
	return abi == rtti::class_info::ITANIUM ? 2 : 1;
}

/**
 * @brief Records what @p cf stores into objects of known classes: `this` of a
 * constructor of @p own, or a local it stores a vptr into. Types are not
 * needed, `*((_QWORD *)v2 + 18) = v2` counts as much as
 * `v2->cEffect.object = v2`
 */
struct object_collector_t : public ctree_visitor_t {
	cfunc_t* cf;
	ea_t own;
	const std::map<ea_t, ea_t>& primary;
	object_index_t& out;
	std::map<int, ea_t> class_of; /**< Local -> its class, BADADDR if none */

	object_collector_t(
		cfunc_t* f, ea_t o, const std::map<ea_t, ea_t>& p, object_index_t& oi)
		: ctree_visitor_t(CV_FAST), cf(f), own(o), primary(p), out(oi) {}

	ea_t cls(int var) {
		auto [it, fresh] = class_of.try_emplace(var, BADADDR);
		if (!fresh) return it->second;

		if (own != BADADDR && var == cf->argidx[0]) it->second = own;
		else if (auto p = primary.find(ctor_vtable(cf, var));
			p != primary.end())
			it->second = p->second;
		return it->second;
	}

	/** @brief Records `*(var + off) = &f` when @p y is a function */
	void func_store(const loc_t& l, cexpr_t* y) {
		y = strip_casts(y);
		if (y->op == cot_ref) y = strip_casts(y->x);
		if (y->op != cot_obj) return;

		const func_t* f = get_func(y->obj_ea);
		if (f != nullptr && f->start_ea == y->obj_ea && cls(l.var) != BADADDR)
			out.funcs.emplace(y->obj_ea, std::make_pair(cls(l.var), l.off));
	}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		loc_t l;
		int size;
		if (!fold_lvalue(e->x, nullptr, l, size) || l.var < 0) return 0;

		cexpr_t* y = strip_casts(e->y);

		// two pointers at once: _mm_unpacklo_epi64(f, g)
		if (y->op == cot_call && y->a != nullptr && y->a->size() == 2 &&
			ptr_size() == 8) {
			const cexpr_t* fn = strip_casts(y->x);
			if (fn->op == cot_helper && strstr(fn->helper, "unpacklo_epi64")) {
				func_store(l, &y->a->at(0));
				func_store(loc_t{ l.var, l.off + 8 }, &y->a->at(1));
			}
			return 0;
		}

		if (strip_casts(e->x)->type.get_size() != size_t(ptr_size())) return 0;

		// a function: *(obj + off) = &f
		cexpr_t* o = y->op == cot_ref ? strip_casts(y->x) : y;
		if (o->op == cot_obj) {
			func_store(l, y);
			return 0;
		}

		// the object itself: *(obj + off) = obj + k
		loc_t v;
		if (y->type.is_ptr() || y->type.get_size() == size_t(ptr_size()))
			if (fold_addr(y, nullptr, v) && v.var == l.var &&
				cls(l.var) != BADADDR)
				out.self.emplace(cls(l.var), std::make_pair(l.off, v.off));
		return 0;
	}
};

} // namespace

void label_ctors(const rtti::class_hierarchy& classes, ctor_index_t* index,
	object_index_t* objects) {
	// primary vtable -> class, and the (primary vtable, slot) holding each
	// function
	std::map<ea_t, ea_t> primary;
	std::map<ea_t, size_t> dtors_in; // primary vtable -> its destructor slots
	std::multimap<ea_t, std::pair<ea_t, size_t>> slot_of;

	for (const auto& [ti, n] : classes.nodes())
		for (const ea_t vt : n.vtables) {
			rtti::class_info ci;
			if (!rtti::parse_rtti(vt, &ci) || ci.sub_offset != 0) continue;
			primary[vt] = ti;
			dtors_in[vt] = dtor_slots(ci.abi);

			const size_t ext = extent(vt);
			for (size_t j = 0; j < ext; j++) {
				const ea_t f = read_slot(vt, j);
				if (is_slot_target(f))
					slot_of.emplace(f, std::make_pair(vt, j));
			}
		}

	// the functions referring to a primary vtable, and the ones they refer to
	std::set<ea_t> cands;
	std::multimap<ea_t, ea_t> refs;
	{
		ui::progress_t find("Finding constructor candidates", primary.size());
		for (const auto& [vt, ti] : primary) {
			if (!find.step()) return;
			xrefblk_t xb;
			for (bool ok = xb.first_to(vt, XREF_DATA); ok; ok = xb.next_to()) {
				const func_t* pf = get_func(xb.from);
				if (pf != nullptr && (pf->flags & FUNC_LIB) == 0) {
					cands.insert(pf->start_ea);
					refs.emplace(pf->start_ea, vt);
				}
			}
		}
	}

	if (cands.size() > MAX_CANDIDATES)
		rv_log("Constructors: %u candidates, only the first %u checked",
			unsigned(cands.size()), unsigned(MAX_CANDIDATES));

	int ctors = 0, dtors = 0, named = 0, typed = 0, quick = 0, skipped = 0;
	uint64 spent = 0;						   // decompiling, ns
	std::vector<std::pair<uint64, ea_t>> slow; // (ns, function)
	size_t checked = 0;

	auto label = [&](ea_t f, cfunc_t* cf, ea_t ti, bool dtor) {
		const rtti::class_node* node = classes.find(ti);
		if (node == nullptr) return;
		const qstring& cls = node->info.name;

		qstring name;
		name.sprnt(
			"%s::%s%s", cls.c_str(), dtor ? "~" : "", bare_name(cls).c_str());
		if (renamable(f) && name_unique(f, name)) named++;

		const tinfo_t t = find_class_type(cls);
		if (!t.empty() && type_this(f, cf, t)) typed++;
	};

	// a virtual method that only builds or resets other classes' objects
	// (constructors are never virtual): nothing to label, no need to decompile
	auto foreign_method = [&](ea_t f) {
		auto [slo, shi] = slot_of.equal_range(f);
		if (slo == shi) return false;
		auto [rlo, rhi] = refs.equal_range(f);
		for (auto r = rlo; r != rhi; ++r)
			for (auto s = slo; s != shi; ++s)
				if (s->second.first == r->second) return false;
		return true;
	};

	// in a destructor slot of a vtable it refers to: no need to decompile
	auto quick_dtor = [&](ea_t f) {
		auto [rlo, rhi] = refs.equal_range(f);
		auto [slo, shi] = slot_of.equal_range(f);
		for (auto r = rlo; r != rhi; ++r)
			for (auto s = slo; s != shi; ++s)
				if (s->second.first == r->second &&
					s->second.second < dtors_in[r->second])
					return r->second;
		return BADADDR;
	};

	ui::progress_t prog("Labeling constructors and destructors",
		std::min(cands.size(), MAX_CANDIDATES));
	for (const ea_t f : cands) {
		if (checked++ >= MAX_CANDIDATES || !prog.step()) break;

		if (const ea_t dvt = quick_dtor(f); dvt != BADADDR) {
			dtors++;
			quick++;
			label(f, nullptr, primary[dvt], true);
			continue;
		}
		if (foreign_method(f)) {
			skipped++;
			continue;
		}

		const uint64 t0 = get_nsec_stamp();
		cfuncptr_t cf = decompile_at(f);
		const uint64 dt = get_nsec_stamp() - t0;
		spent += dt;
		slow.emplace_back(dt, f);
		if (cf == nullptr || cf->argidx.empty()) continue;

		// the class it builds: the vtable stored last at this+0
		const ea_t vt = ctor_vtable(&*cf, cf->argidx[0]);
		auto p = primary.find(vt);

		// in a slot of its own vtable: the virtual destructor; in another
		// class's slot it is some other method that resets the vptr
		bool dtor = false, foreign = false;
		if (p != primary.end()) {
			auto [lo, hi] = slot_of.equal_range(f);
			for (auto it = lo; it != hi; ++it)
				(it->second.first == vt ? dtor : foreign) = true;
		}
		const bool ctor = p != primary.end() && !dtor && !foreign;

		// what objects store into themselves, also in functions that build
		// one inline: p = new X; p->cEffect.object = p
		if (objects != nullptr && !dtor) {
			object_collector_t oc(
				&*cf, ctor ? p->second : BADADDR, primary, *objects);
			oc.apply_to(&cf->body, nullptr);
		}

		if (p == primary.end() || (foreign && !dtor)) continue;

		(dtor ? dtors : ctors)++;
		if (!dtor && index != nullptr) (*index)[p->second].push_back(f);
		label(f, &*cf, p->second, dtor);
	}

	// where the time went
	std::sort(slow.rbegin(), slow.rend());
	qstring top;
	for (size_t i = 0; i < slow.size() && i < 5; i++)
		top.cat_sprnt(
			" %a (%.1f s)", slow[i].second, double(slow[i].first) / 1e9);
	rv_log("Constructors: %u decompiled in %.1f s (%d virtual methods of "
		   "other classes skipped), slowest:%s",
		unsigned(slow.size()), double(spent) / 1e9, skipped, top.c_str());

	rv_log("Constructors: %u candidates, %d constructors, %d destructors "
		   "(%d without decompiling), %d named, %d typed, %u self pointer(s)",
		unsigned(cands.size()), ctors, dtors, quick, named, typed,
		unsigned(objects != nullptr ? objects->self.size() : 0));
}

} // namespace rv::vtbl
