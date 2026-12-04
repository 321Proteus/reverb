/**
 * @file analysis.cpp
 * @brief On-demand function analysis and decompilation helpers.
 */
#include "analysis.hpp"
#include "core/log.hpp"
#include "db/segments.hpp"
#include "ctree.hpp"
#include <auto.hpp>
#include <nalt.hpp>
#include <ua.hpp>
#include <xref.hpp>
#include <typeinf.hpp>

namespace rv {

func_t* ensure_func(ea_t ea) {
	if (get_func(ea) == nullptr && !add_func(ea)) return nullptr;

	// Function bounds can grow as code is discovered, so repeat until stable
	ea_t prev_end;
	func_t* pfn;
	do {
		pfn = get_func(ea);
		if (pfn == nullptr) return nullptr;
		prev_end = pfn->end_ea;
		auto_wait_range(pfn->start_ea, pfn->end_ea);
		pfn = get_func(ea);
	} while (pfn != nullptr && pfn->end_ea != prev_end);

	return pfn;
}

cfuncptr_t decompile_at(ea_t ea, int flags) {
	func_t* f = ensure_func(ea);

	if (f == nullptr) {
		rv_log("No function at %a", ea);
		return cfuncptr_t(static_cast<cfunc_t*>(nullptr));
	}

	hexrays_failure_t hf;
	cfuncptr_t cf = decompile(f, &hf, flags);
	if (cf == nullptr)
		rv_log("Failed to decompile %a: %s", f->start_ea, hf.desc().c_str());
	return cf;
}

/**
 * @brief Target of a tiny function that only jumps elsewhere, or BADADDR
 */
static ea_t jump_stub_target(func_t* f) {
	constexpr int MAX_STUB_INSNS = 3;
	constexpr asize_t MAX_STUB_SIZE = 16;
	if (f->size() > MAX_STUB_SIZE) return BADADDR;

	ea_t ea = f->start_ea;
	for (int n = 0; n < MAX_STUB_INSNS && ea < f->end_ea; n++) {
		xrefblk_t xb;

		for (bool ok = xb.first_from(ea, XREF_NOFLOW); ok;
			ok = xb.next_from()) {

			if (!xb.iscode) continue;
			if (xb.type == fl_CN || xb.type == fl_CF) return BADADDR;
			if ((xb.type == fl_JN || xb.type == fl_JF) &&
				!func_contains(f, xb.to))
				return xb.to;
		}

		insn_t insn;
		if (decode_insn(&insn, ea) <= 0) break;

		ea += insn.size;
	}
	return BADADDR;
}

ea_t resolve_thunk(ea_t ea, int max_hops) {

	for (int i = 0; i < max_hops && ea != BADADDR; i++) {
		func_t* f = ensure_func(ea);

		if (f == nullptr) break;

		ea_t t = BADADDR;
		if ((f->flags & FUNC_THUNK) != 0) {
			ea_t fptr;
			t = calc_thunk_func_target(f, &fptr);
		}

		if (t == BADADDR) t = jump_stub_target(f);
		if (t == BADADDR || !is_code_addr(t)) break;

		ea = t;
	}

	return ea;
}

cfuncptr_t decompile_with_args(ea_t ea, int min_args, const tinfo_t* site) {
	cfuncptr_t cf = decompile_at(ea);
	if (cf == nullptr || int(cf->argidx.size()) >= min_args) return cf;

	tinfo_t ft;
	if (site != nullptr)
		ft = site->is_funcptr() ? site->get_pointed_object() : *site;

	if (!ft.is_func() || ft.get_nargs() < min_args || is_userti(ea)) {
		rv_log("%a: decompiled with %u args, %d needed", ea,
			unsigned(cf->argidx.size()), min_args);
		return cf;
	}
	if (!apply_tinfo(ea, ft, TINFO_DEFINITE)) return cf;

	mark_cfunc_dirty(ea);
	rv_log("%a: retyped from call site (%u -> %d args)", ea,
		unsigned(cf->argidx.size()), ft.get_nargs());

	cfuncptr_t again = decompile_at(ea);
	return again != nullptr ? again : cf;
}

bool const_return(ea_t ea, uint64* out) {
	cfuncptr_t cf = decompile_at(ea);
	if (cf == nullptr || cf->body.op != cit_block) return false;

	cblock_t* b = cf->body.cblock;
	if (b->size() != 1 || b->front().op != cit_return) return false;

	cexpr_t* e = strip_casts(&b->front().creturn->expr);
	if (e->op != cot_num) return false;

	*out = e->numval();
	return true;
}

cexpr_t* tail_call(cfunc_t* cf) {
	if (cf == nullptr || cf->body.op != cit_block) return nullptr;

	cblock_t* b = cf->body.cblock;
	if (b->empty() || b->size() > 2) return nullptr;

	cinsn_t& last = b->back();
	if (b->size() == 2 &&
		(last.op != cit_return || last.creturn->expr.op != cot_empty))
		return nullptr;

	cinsn_t& i = b->front();
	cexpr_t* e = nullptr;

	if (i.op == cit_expr) {
		e = i.cexpr;
	} else if (i.op == cit_return && b->size() == 1) {
		e = &i.creturn->expr;
	}

	e = strip_casts(e);
	return e != nullptr && e->op == cot_call ? e : nullptr;
}

ea_t direct_tail_callee(ea_t ea, bool* indirect) {
	if (indirect != nullptr) *indirect = false;

	cfuncptr_t cf = decompile_at(ea);
	cexpr_t* e = tail_call(cf);
	if (e == nullptr) return BADADDR;

	cexpr_t* fn = strip_casts(e->x);
	if (fn->op != cot_obj || !is_code_addr(fn->obj_ea)) {
		if (indirect != nullptr) *indirect = fn->op != cot_helper;
		return BADADDR;
	}

	return resolve_thunk(fn->obj_ea);
}

bool apply_definite_proto(ea_t ea, const char* decl) {
	tinfo_t tif;
	if (!parse_decl(&tif, nullptr, get_idati(), decl, PT_SIL)) {
		rv_log("Failed to parse prototype %s", decl);
		return false;
	}
	return apply_tinfo(ea, tif, TINFO_DEFINITE);
}

bool set_arg_type(ea_t ea, int idx, const tinfo_t& type) {
	tinfo_t ft;
	if (!get_tinfo(&ft, ea)) {
		cfuncptr_t cf = decompile_at(ea);
		if (cf == nullptr || idx < 0 || size_t(idx) >= cf->argidx.size())
			return false;
		const lvar_t& v = cf->get_lvars()->at(cf->argidx[idx]);
		return set_lvar(ea, v, nullptr, &type);
	}

	func_type_data_t fi;
	if (!ft.get_func_details(&fi) || idx < 0 || size_t(idx) >= fi.size())
		return false;

	fi[idx].type = type; // name and argloc stay
	tinfo_t out;
	return out.create_func(fi) && apply_tinfo(ea, out, TINFO_DEFINITE);
}

bool set_lvar(
	ea_t func_ea, const lvar_t& v, const char* name, const tinfo_t* type) {
	lvar_saved_info_t lsi;
	lsi.ll = v;
	uint flags = 0;

	if (name) {
		lsi.name = name;
		flags |= MLI_NAME;
	}

	if (type) {
		lsi.type = *type;
		flags |= MLI_TYPE;
	}

	return modify_user_lvar_info(func_ea, flags, lsi);
}

} // namespace rv
