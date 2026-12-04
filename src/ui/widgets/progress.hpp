#pragma once

/**
 * @file progress.hpp
 * @brief Progress of the long analysis stages in IDA's wait box.
 */
#include <pro.h>

namespace rv::ui {

/**
 * @brief One analysis stage shown in IDA's wait box, with a Cancel button
 *
 * The outermost stage opens the box and the last one to end closes it. A
 * nested stage replaces the text and gives it back to its parent when it ends:
 *
 *     progress_t p("Labeling constructors", cands.size());
 *     for (ea_t f : cands) {
 *         if (!p.step()) break; // cancelled
 *         ...
 *     }
 *
 * The box is refreshed at most every 100 ms, which is also when Cancel is
 * checked. A stage that takes over a second logs its duration, in batch mode
 * too.
 *
 * A stage of its own (`progress_t::OWN`) is a side job that may run inside
 * an analysis. It opens a wait box of its own, and its Cancel stops only it
 */
class progress_t {
public:
	/**
	 * @param text  What the stage does, shown as `REverb: <text> (x/total)`
	 * @param total Number of steps, 0 if unknown (a count is shown instead)
	 */
	explicit progress_t(const char* text, size_t total = 0);

	/** @brief Tag for a stage with its own wait box and Cancel */
	struct own_t {};
	static constexpr own_t OWN{};

	/** @brief A stage of its own */
	progress_t(const char* text, size_t total, own_t);
	~progress_t();

	progress_t(const progress_t&) = delete;
	progress_t& operator=(const progress_t&) = delete;

	/**
	 * @brief Advances the stage by @p n steps
	 *
	 * @return false once the user cancelled the analysis (or this stage, for
	 * a stage of its own)
	 */
	bool step(size_t n = 1);

	/** @brief Changes the number of steps */
	void set_total(size_t total);

	/** @brief Whether the user cancelled the current analysis */
	static bool cancelled();

private:
	qstring text_;
	size_t done_ = 0, total_ = 0;
	uint64 last_ = 0;  ///< When the box was last refreshed, ns
	uint64 start_ = 0; ///< When the stage began, ns
	progress_t* parent_ = nullptr;
	bool own_ = false; ///< A stage of its own
	bool own_cancelled_ = false;

	/** @brief Shows the text of this stage */
	void show();
};

} // namespace rv::ui
