/**
 * @file progress.cpp
 * @brief Analysis progress in the wait box
 */
#include "progress.hpp"
#include "core/log.hpp"
#include <ida.hpp>
#include <kernwin.hpp>

namespace rv::ui {

namespace {

/** @brief The innermost stage shown, null when the box is closed */
progress_t* g_top = nullptr;

/** @brief Set by Cancel, until the outermost stage opens the box again */
bool g_cancelled = false;

/** @brief Least time between two refreshes of the box */
constexpr uint64 REFRESH_NS = 100'000'000;

} // namespace

progress_t::progress_t(const char* text, size_t total)
	: text_(text), total_(total) {
	start_ = get_nsec_stamp();
	if (batch) return;

	parent_ = g_top;
	g_top = this;
	last_ = get_nsec_stamp();

	if (parent_ == nullptr) {
		g_cancelled = false;
		show_wait_box("REverb: %s", text_.c_str());
	} else {
		show();
	}
}

progress_t::progress_t(const char* text, size_t total, own_t)
	: text_(text), total_(total), own_(true) {
	start_ = get_nsec_stamp();
	if (batch) return;

	last_ = get_nsec_stamp();
	show_wait_box("REverb: %s", text_.c_str());
}

progress_t::~progress_t() {
	const uint64 took = get_nsec_stamp() - start_;
	if (took >= 1'000'000'000)
		rv_log("Timing: %s took %.1f s (%u steps)", text_.c_str(),
			double(took) / 1e9, unsigned(done_));

	if (batch) return;
	if (own_) {
		if (own_cancelled_) clr_cancelled();
		hide_wait_box();
		return;
	}

	if (g_top != this) return;

	g_top = parent_;
	if (parent_ != nullptr) parent_->show();
	else
		hide_wait_box();
}

void progress_t::show() {
	qstring msg;
	msg.sprnt("REverb: %s", text_.c_str());
	if (total_ != 0)
		msg.cat_sprnt(" (%u/%u)", unsigned(done_), unsigned(total_));
	else if (done_ != 0)
		msg.cat_sprnt(" (%u)", unsigned(done_));
	replace_wait_box("%s", msg.c_str());
}

bool progress_t::step(size_t n) {
	done_ += n;
	if (batch) return true;
	if (own_ ? own_cancelled_ : g_cancelled) return false;

	const uint64 now = get_nsec_stamp();
	if (now - last_ < REFRESH_NS) return true;
	last_ = now;

	show();
	if (user_cancelled()) {
		if (own_) {
			own_cancelled_ = true;
			rv_log("Cancelled: %s", text_.c_str());
			return false;
		}

		g_cancelled = true;
		rv_log("Analysis cancelled during: %s", text_.c_str());
		return false;
	}
	return true;
}

void progress_t::set_total(size_t total) { total_ = total; }

bool progress_t::cancelled() { return g_cancelled; }

} // namespace rv::ui
