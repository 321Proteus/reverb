#pragma once

#include <hexrays.hpp>
#include <map>
#include <vector>

/**
 * @file eval.hpp
 * @brief Evaluating a function's microcode for given argument values
 *
 * Runs the microcode Hex-Rays keeps with the decompiled function, block by
 * block, with some arguments known numbers and the others symbols. Reports
 * the memory stores it went through. A selector that the code reaches
 * through switches, if-chains, ranges or loops is followed exactly, as long
 * as it is a number.
 *
 * What is not a number is a symbol plus an offset: an argument, a load from a
 * symbolic address (`*(a1 + 0x40)`), or an opaque value (a call's result).
 * Branches on symbols are decided as if a symbol is a large nonzero value
 * unequal to any other: counts and pointers loaded from an object pass their
 * checks. Direct calls taking a symbol derived from an argument are followed.
 */

namespace rv {

/** @brief A number, or a symbol plus a byte offset */
struct ev_val_t {
	enum kind_t : uchar { NUM, SYM } kind = NUM;
	int sym = -1;	///< SYM: the symbol
	uint64 num = 0; ///< NUM: the value, SYM: the offset

	static ev_val_t number(uint64 v) { return { NUM, -1, v }; }
	static ev_val_t symbol(int s, int64 off = 0) {
		return { SYM, s, uint64(off) };
	}
	bool is_num() const { return kind == NUM; }
	bool is_sym() const { return kind == SYM; }
	int64 off() const { return int64(num); }

	bool operator==(const ev_val_t& o) const {
		return kind == o.kind && sym == o.sym && num == o.num;
	}
};

/** @brief What a symbol stands for */
struct ev_sym_t {
	enum kind_t : uchar {
		INPUT,	///< an argument given to run()
		LOAD,	///< *(base + off), or *(off) with base -1
		OPAQUE, ///< anything else
	} kind = OPAQUE;
	int input = -1; ///< INPUT: its number
	int base = -1;	///< LOAD: the address's symbol, -1 for an absolute one
	int64 off = 0;	///< LOAD: the address's offset
};

/** @brief A store the evaluation went through */
struct ev_store_t {
	ev_val_t addr;
	ev_val_t val;
	int size = 0;
	ea_t ea = BADADDR; ///< the instruction
	int depth = 0;	   ///< calls followed to get there
};

/**
 * @brief One evaluation context: the symbols, memory and stores of one or
 * more runs
 */
class mc_eval_t {
public:
	/** Instructions executed before a run gives up, in all frames */
	int max_steps = 20000;
	/** Direct calls followed below the function run */
	int max_depth = 2;

	/** @brief A new input symbol, to pass as an argument */
	ev_val_t input(int number);

	const ev_sym_t& sym(int s) const { return syms_[size_t(s)]; }

	/** @brief The input a symbol is derived from by loads, or -1 */
	int root_input(int s) const;

	/**
	 * @brief Evaluates the function from its entry
	 *
	 * @param args its arguments, in order (missing ones are opaque)
	 * @return false if it could not be decompiled or ran out of steps
	 */
	bool run(ea_t func, const std::vector<ev_val_t>& args);

	/** @brief The stores of the runs so far */
	const std::vector<ev_store_t>& stores() const { return stores_; }

	/** @brief Forgets the stores and memory, keeping the symbols */
	void reset();

private:
	struct frame_t;

	std::vector<ev_sym_t> syms_;
	std::map<std::pair<int, int64>, int> loads_; ///< (base, off) -> LOAD sym
	std::map<std::pair<int, int64>, ev_val_t> mem_;
	std::vector<ev_store_t> stores_;
	int steps_ = 0;

	int new_sym(const ev_sym_t& s);
	ev_val_t opaque();
	ev_val_t load(const ev_val_t& addr);
	void store(
		const ev_val_t& addr, const ev_val_t& v, int size, ea_t ea, int depth);

	bool exec(frame_t& f);
	ev_val_t value(frame_t& f, const mop_t& op);
	ev_val_t value(frame_t& f, const minsn_t& ins);
	void assign(frame_t& f, const mop_t& dst, const ev_val_t& v);
	void call(frame_t& f, const minsn_t& ins);
	bool cond(frame_t& f, const minsn_t& ins);
};

} // namespace rv
