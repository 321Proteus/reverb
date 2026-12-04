#pragma once

/**
 * @file call.hpp
 * @brief Calls and their arguments as read from the ctree.
 */

#include "ctree.hpp"
#include <hexrays.hpp>
#include <vector>

namespace rv {

/**
 * @brief One call argument
 */
struct call_arg_t {
	enum kind_t { NONE, NUM, OBJ, VAR, STR } k = NONE;
	uint64 num = 0;	   /**< For NUM */
	ea_t ea = BADADDR; /**< For OBJ: the global's address */
	int var = -1;	   /**< For VAR: lvar index */
	bool ref = false;  /**< Is it a `&x` */
	qstring str;	   /**< For STR: the literal text */
};

/**
 * @brief A call site and its arguments
 */
struct call_t {
	ea_t ea = BADADDR;	   /**< Call site */
	ea_t callee = BADADDR; /**< BADADDR for indirect calls */
	std::vector<call_arg_t> args;
};

/**
 * @brief Classifies the argument expression @p a, looking through casts and `&`
 */
inline call_arg_t read_call_arg(cexpr_t* a) {

	call_arg_t r;

	a = strip_casts(a);
	if (a->op == cot_ref) {
		r.ref = true;
		a = strip_casts(a->x);
	}

	switch (a->op) {

	case cot_num:
		r.k = call_arg_t::NUM;
		r.num = a->numval();
		break;

	case cot_obj:
		r.k = call_arg_t::OBJ;
		r.ea = a->obj_ea;
		break;

	case cot_idx: {
		// &aHttpsGithubCom[22]: a string merged into the tail of another
		const cexpr_t* b = strip_casts(a->x);
		const cexpr_t* i = strip_casts(a->y);
		const size_t es = a->type.get_size();
		if (r.ref && b->op == cot_obj && i->op == cot_num && es != BADSIZE) {
			r.k = call_arg_t::OBJ;
			r.ea = b->obj_ea + i->numval() * es;
		}
		break;
	}

	case cot_memref: {
		// juce::JuceVST3Component::iid.data: an array member of a global, whose
		// value is its address
		const cexpr_t* b = strip_casts(a->x);
		if (b->op == cot_obj && a->type.is_array()) {
			r.k = call_arg_t::OBJ;
			r.ea = b->obj_ea + a->m;
		}
		break;
	}

	case cot_var:
		r.k = call_arg_t::VAR;
		r.var = a->v.idx;
		break;

	case cot_str:
		// text only, no address
		r.k = call_arg_t::STR;
		if (a->string != nullptr) r.str = a->string;
		break;

	default: break;
	}

	return r;
}

/**
 * @brief Collects every call in a subtree, in visit order
 */
struct call_collector_t : public ctree_visitor_t {
	std::vector<call_t> calls; /**< Calls found, nested ones included */

	call_collector_t() : ctree_visitor_t(CV_FAST) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_call || e->a == nullptr) return 0;

		call_t c;
		c.ea = e->ea;
		cexpr_t* fn = strip_casts(e->x);
		if (fn->op == cot_obj) c.callee = fn->obj_ea;

		for (size_t i = 0; i < e->a->size(); i++)
			c.args.push_back(read_call_arg(&e->a->at(i)));

		calls.push_back(std::move(c));

		return 0; // calls nested in arguments
	}
};

} // namespace rv