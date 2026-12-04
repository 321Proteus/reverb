#include "eval.hpp"
#include "analysis.hpp"
#include <funcs.hpp>

namespace rv {

struct mc_eval_t::frame_t {
	cfuncptr_t cf{ nullptr };
	mba_t* mba = nullptr;
	int depth = 0;
	std::map<int, ev_val_t> vars;	  ///< mba->vars index
	std::map<mreg_t, ev_val_t> regs;  ///< kernel registers left
	std::map<sval_t, ev_val_t> stack; ///< stack variables left
	std::map<std::pair<int, int64>, ev_val_t> addr_of; ///< &local
};

namespace {

uint64 mask(uint64 v, int size) {
	return size <= 0 || size >= 8 ? v : v & ((uint64(1) << (size * 8)) - 1);
}

int64 sext(uint64 v, int size) {
	if (size <= 0 || size >= 8) return int64(v);
	const int sh = 64 - size * 8;
	return int64(v << sh) >> sh;
}

enum rel_t { EQ, NE, UGE, ULT, UGT, ULE, SGE, SLT, SGT, SLE, NONE };

rel_t relation(mcode_t op) {
	switch (op) {
	case m_jz:
	case m_setz:  return EQ;
	case m_jnz:
	case m_setnz: return NE;
	case m_jae:
	case m_setae: return UGE;
	case m_jb:
	case m_setb:  return ULT;
	case m_ja:
	case m_seta:  return UGT;
	case m_jbe:
	case m_setbe: return ULE;
	case m_jge:
	case m_setge: return SGE;
	case m_jl:
	case m_setl:  return SLT;
	case m_jg:
	case m_setg:  return SGT;
	case m_jle:
	case m_setle: return SLE;
	default:	  return NONE;
	}
}

bool holds(rel_t r, int cmp) { // cmp: <0, 0, >0
	switch (r) {
	case EQ:  return cmp == 0;
	case NE:  return cmp != 0;
	case UGE:
	case SGE: return cmp >= 0;
	case ULT:
	case SLT: return cmp < 0;
	case UGT:
	case SGT: return cmp > 0;
	case ULE:
	case SLE: return cmp <= 0;
	default:  return false;
	}
}

bool is_signed(rel_t r) { return r >= SGE && r <= SLE; }

/*
	Numbers compare exactly, a symbol with itself by offset. Otherwise a
	symbol is taken as a large nonzero value unequal to anything else. A
	count loaded from an object is above the index compared with it
*/
bool compare(const ev_val_t& a, const ev_val_t& b, rel_t r, int size) {
	if (a.is_num() && b.is_num()) {
		int c;
		if (is_signed(r)) {
			const int64 x = sext(a.num, size), y = sext(b.num, size);
			c = x < y ? -1 : x > y;
		} else {
			const uint64 x = mask(a.num, size), y = mask(b.num, size);
			c = x < y ? -1 : x > y;
		}
		return holds(r, c);
	}

	if (a.is_sym() && b.is_sym() && a.sym == b.sym) {
		const int64 x = a.off(), y = b.off();
		return holds(r, x < y ? -1 : x > y);
	}

	if (r == EQ) return false;
	if (r == NE) return true;
	if (a.is_sym() && b.is_num()) return holds(r, 1);
	if (a.is_num() && b.is_sym()) return holds(r, -1);
	return false; // two unrelated symbols, neither is the larger
}

} // namespace

int mc_eval_t::new_sym(const ev_sym_t& s) {
	syms_.push_back(s);
	return int(syms_.size() - 1);
}

ev_val_t mc_eval_t::opaque() { return ev_val_t::symbol(new_sym({})); }

ev_val_t mc_eval_t::input(int number) {
	ev_sym_t s;
	s.kind = ev_sym_t::INPUT;
	s.input = number;
	return ev_val_t::symbol(new_sym(s));
}

int mc_eval_t::root_input(int s) const {
	for (size_t guard = 0; s >= 0 && guard <= syms_.size(); guard++) {
		const ev_sym_t& x = syms_[size_t(s)];
		if (x.kind == ev_sym_t::INPUT) return x.input;
		if (x.kind != ev_sym_t::LOAD) return -1;
		s = x.base;
	}
	return -1;
}

void mc_eval_t::reset() {
	mem_.clear();
	stores_.clear();
	steps_ = 0;
}

ev_val_t mc_eval_t::load(const ev_val_t& addr) {
	const std::pair<int, int64> key = addr.is_sym()
										  ? std::make_pair(addr.sym, addr.off())
										  : std::make_pair(-1, int64(addr.num));

	auto m = mem_.find(key);
	if (m != mem_.end()) return m->second;

	auto it = loads_.find(key);
	if (it != loads_.end()) return ev_val_t::symbol(it->second);

	ev_sym_t s;
	s.kind = ev_sym_t::LOAD;
	s.base = key.first;
	s.off = key.second;
	const int id = new_sym(s);
	loads_[key] = id;
	return ev_val_t::symbol(id);
}

void mc_eval_t::store(
	const ev_val_t& addr, const ev_val_t& v, int size, ea_t ea, int depth) {
	stores_.push_back({ addr, v, size, ea, depth });

	const std::pair<int, int64> key = addr.is_sym()
										  ? std::make_pair(addr.sym, addr.off())
										  : std::make_pair(-1, int64(addr.num));
	mem_[key] = v;
}

ev_val_t mc_eval_t::value(frame_t& f, const mop_t& op) {
	switch (op.t) {
	case mop_n: return ev_val_t::number(mask(op.nnn->value, op.size));

	case mop_l: {
		auto it = f.vars.find(op.l->idx);
		if (it == f.vars.end()) it = f.vars.emplace(op.l->idx, opaque()).first;
		if (op.l->off == 0) return it->second;
		if (it->second.is_num())
			return ev_val_t::number(
				mask(it->second.num >> (op.l->off * 8), op.size));
		return opaque();
	}

	case mop_r: {
		auto it = f.regs.find(op.r);
		if (it == f.regs.end()) it = f.regs.emplace(op.r, opaque()).first;
		return it->second;
	}

	case mop_S: {
		auto it = f.stack.find(op.s->off);
		if (it == f.stack.end())
			it = f.stack.emplace(op.s->off, opaque()).first;
		return it->second;
	}

	case mop_v: return load(ev_val_t::number(op.g));

	case mop_a: {
		const mop_t& x = *op.a;
		if (x.t == mop_v) return ev_val_t::number(x.g);

		std::pair<int, int64> key{ -1, 0 };
		if (x.t == mop_l) key = { x.l->idx, x.l->off };
		else if (x.t == mop_S)
			key = { -2, x.s->off };
		else
			return opaque();

		auto it = f.addr_of.find(key);
		if (it == f.addr_of.end()) it = f.addr_of.emplace(key, opaque()).first;
		return it->second;
	}

	case mop_d: return value(f, *op.d);

	default:	return opaque();
	}
}

void mc_eval_t::assign(frame_t& f, const mop_t& dst, const ev_val_t& v) {
	switch (dst.t) {
	case mop_l:
		if (dst.l->off == 0) f.vars[dst.l->idx] = v;
		else
			f.vars[dst.l->idx] = opaque(); // a part written
		break;
	case mop_r: f.regs[dst.r] = v; break;
	case mop_S: f.stack[dst.s->off] = v; break;
	case mop_v:
		store(ev_val_t::number(dst.g), v, dst.size, BADADDR, f.depth);
		break;
	default: break;
	}
}

void mc_eval_t::call(frame_t& f, const minsn_t& ins) {
	const mcallinfo_t* ci = ins.d.t == mop_f ? ins.d.f : nullptr;
	if (ci == nullptr) return;

	std::vector<ev_val_t> args;
	bool from_input = false;
	for (const mcallarg_t& a : ci->args) {
		args.push_back(value(f, a));
		if (args.back().is_sym() && root_input(args.back().sym) >= 0)
			from_input = true;
	}

	ea_t callee = ci->callee;
	if (callee == BADADDR && ins.opcode == m_call && ins.l.t == mop_v)
		callee = ins.l.g;

	if (!from_input || f.depth >= max_depth || callee == BADADDR ||
		get_func(callee) == nullptr)
		return;

	frame_t sub;
	sub.cf = rv::decompile_at(callee);
	if (sub.cf == nullptr || sub.cf->mba == nullptr) return;

	sub.mba = sub.cf->mba;
	sub.depth = f.depth + 1;

	for (size_t k = 0; k < args.size() && k < sub.mba->argidx.size(); k++)
		sub.vars[sub.mba->argidx[k]] = args[k];

	exec(sub);
}

bool mc_eval_t::cond(frame_t& f, const minsn_t& ins) {
	if (ins.opcode == m_jcnd) {
		const ev_val_t v = value(f, ins.l);
		return v.is_sym() || v.num != 0;
	}

	return compare(
		value(f, ins.l), value(f, ins.r), relation(ins.opcode), ins.l.size);
}

ev_val_t mc_eval_t::value(frame_t& f, const minsn_t& ins) {
	const int size = ins.d.size;
	auto num = [&](uint64 v) { return ev_val_t::number(mask(v, size)); };

	switch (ins.opcode) {
	case m_mov:
	case m_ldc: return value(f, ins.l);
	case m_ldx: return load(value(f, ins.r));

	case m_add:
	case m_sub: {
		const ev_val_t a = value(f, ins.l), b = value(f, ins.r);
		const bool add = ins.opcode == m_add;

		if (a.is_num() && b.is_num())
			return num(add ? a.num + b.num : a.num - b.num);

		if (a.is_sym() && b.is_num())
			return ev_val_t::symbol(
				a.sym, add ? a.off() + int64(b.num) : a.off() - int64(b.num));

		if (add && a.is_num() && b.is_sym())
			return ev_val_t::symbol(b.sym, b.off() + int64(a.num));

		if (!add && a.is_sym() && b.is_sym() && a.sym == b.sym)
			return num(uint64(a.off() - b.off()));

		return opaque();
	}

	case m_mul:
	case m_udiv:
	case m_sdiv:
	case m_umod:
	case m_smod:
	case m_and:
	case m_or:
	case m_xor:
	case m_shl:
	case m_shr:
	case m_sar:	 {
		const ev_val_t a = value(f, ins.l), b = value(f, ins.r);
		if (!a.is_num() || !b.is_num()) return opaque();

		const uint64 x = a.num, y = b.num;
		const int ls = ins.l.size;

		switch (ins.opcode) {
		case m_mul:	 return num(x * y);
		case m_udiv: return y == 0 ? opaque() : num(x / y);
		case m_umod: return y == 0 ? opaque() : num(x % y);
		case m_sdiv:
			return y == 0 ? opaque() : num(uint64(sext(x, ls) / sext(y, ls)));
		case m_smod:
			return y == 0 ? opaque() : num(uint64(sext(x, ls) % sext(y, ls)));
		case m_and: return num(x & y);
		case m_or:	return num(x | y);
		case m_xor: return num(x ^ y);
		case m_shl: return y >= 64 ? num(0) : num(x << y);
		case m_shr: return y >= 64 ? num(0) : num(mask(x, ls) >> y);
		default:	return y >= 64 ? opaque() : num(uint64(sext(x, ls) >> y));
		}
	}

	case m_xdu:
	case m_xds:
	case m_low: {
		const ev_val_t a = value(f, ins.l);
		if (a.is_sym()) return a; // a pointer or index widened or cut

		if (ins.opcode == m_xds) return num(uint64(sext(a.num, ins.l.size)));

		return num(mask(a.num, ins.l.size));
	}

	case m_high: {
		const ev_val_t a = value(f, ins.l);
		if (a.is_sym()) return opaque();

		return num(a.num >> ((ins.l.size - size) * 8));
	}

	case m_neg:
	case m_bnot:
	case m_lnot: {
		const ev_val_t a = value(f, ins.l);
		if (ins.opcode == m_lnot && a.is_sym()) return num(0); // nonzero

		if (a.is_sym()) return opaque();
		if (ins.opcode == m_neg) return num(uint64(-int64(a.num)));
		if (ins.opcode == m_bnot) return num(~a.num);

		return num(mask(a.num, ins.l.size) == 0);
	}

	case m_call:
	case m_icall: call(f, ins); return opaque();

	default:	  {
		const rel_t r = relation(ins.opcode);
		if (r != NONE)
			return num(
				compare(value(f, ins.l), value(f, ins.r), r, ins.l.size));
		return opaque();
	}
	}
}

bool mc_eval_t::exec(frame_t& f) {
	int blk = 0;

	for (;;) {
		mblock_t* b = f.mba->get_mblock(blk);
		if (b == nullptr || b->type == BLT_STOP) return true;

		int next = -1;
		for (minsn_t* i = b->head; i != nullptr; i = i->next) {
			if (++steps_ > max_steps) return false;

			const mcode_t op = i->opcode;
			if (is_mcode_jcond(op)) {
				const int target = i->d.t == mop_b ? i->d.b : -1;
				if (cond(f, *i)) next = target;
				else {
					for (int k = 0; k < b->nsucc(); k++)
						if (b->succ(k) != target) next = b->succ(k);
					if (next < 0) next = target;
				}
				break;
			}

			if (op == m_goto) {
				if (i->l.t != mop_b) return true; // computed
				next = i->l.b;
				break;
			}

			if (op == m_jtbl) {
				const ev_val_t v = value(f, i->l);
				const mcases_t& c = *i->r.c;
				int dflt = -1;

				for (size_t k = 0; k < c.targets.size(); k++) {
					const svalvec_t& vals = c.values[k];
					if (vals.empty()) dflt = c.targets[k];

					for (sval_t x : vals) {
						if (v.is_num() && mask(uint64(x), i->l.size) ==
											  mask(v.num, i->l.size))
							next = c.targets[k];
					}

					if (next >= 0) break;
				}
				if (next < 0) next = dflt;
				if (next < 0) return true;

				break;
			}

			if (op == m_ijmp || op == m_ret) return true;

			if (op == m_stx) {
				store(
					value(f, i->d), value(f, i->l), i->l.size, i->ea, f.depth);
				continue;
			}

			if (op == m_call || op == m_icall) {
				call(f, *i);
				continue;
			}

			if (op == m_nop || op == m_push || op == m_pop) continue;

			assign(f, i->d, value(f, *i));
		}

		if (next < 0) {
			if (b->nsucc() == 0) return true;
			next = b->succ(0);
		}

		blk = next;
	}
}

bool mc_eval_t::run(ea_t func, const std::vector<ev_val_t>& args) {
	frame_t f;
	f.cf = rv::decompile_at(func);
	if (f.cf == nullptr || f.cf->mba == nullptr) return false;
	f.mba = f.cf->mba;

	for (size_t k = 0; k < args.size() && k < f.mba->argidx.size(); k++)
		f.vars[f.mba->argidx[k]] = args[k];

	steps_ = 0;
	return exec(f);
}

} // namespace rv
