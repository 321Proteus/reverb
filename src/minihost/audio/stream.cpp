#include "audio.hpp"
#include <algorithm>
#include <cmath>

namespace rv::host::audio {

static float db_to_gain(double db) { return float(std::pow(10.0, db / 20.0)); }

Stream::Stream(double sample_rate, uint32_t block_size) : rate_(sample_rate) {
	const uint64_t want =
		std::max<uint64_t>(4ull * block_size, uint64_t(sample_rate / 20));

	uint64_t frames = 1;
	while (frames < want)
		frames <<= 1;

	buf_.assign(frames * 2, 0.f);
	mask_ = frames - 1;

	ahead_ = uint32_t(std::min<uint64_t>(frames,
		std::max<uint64_t>(2ull * block_size, uint64_t(sample_rate / 50))));

	target_gain_ = db_to_gain(DEFAULT_VOLUME);
	fade_step_ = float(1.0 / (0.005 * sample_rate));		// 5 ms back in
	decay_ = float(std::exp(-1.0 / (0.002 * sample_rate))); // ~2 ms out
	smooth_ = float(1.0 - std::exp(-1.0 / (0.01 * sample_rate))); // volume
}

uint32_t Stream::queued() const {
	return uint32_t(write_pos_.load(std::memory_order_relaxed) -
					read_pos_.load(std::memory_order_acquire));
}

uint32_t Stream::writable() const {
	const uint64_t used = write_pos_.load(std::memory_order_relaxed) -
						  read_pos_.load(std::memory_order_acquire);
	return uint32_t(mask_ + 1 - used);
}

uint32_t Stream::write(const float* left, const float* right, uint32_t frames) {
	uint64_t w = write_pos_.load(std::memory_order_relaxed);
	uint32_t bad = 0;

	for (uint32_t i = 0; i < frames; i++, w++) {
		float l = left[i], r = right[i];
		if (!std::isfinite(l)) l = 0.f, bad++;
		if (!std::isfinite(r)) r = 0.f, bad++;
		float* f = &buf_[(w & mask_) * 2];
		f[0] = l;
		f[1] = r;
	}

	write_pos_.store(w, std::memory_order_release);
	return bad;
}

void Stream::read(float* out, uint32_t frames, uint32_t channels) {
	uint64_t r = read_pos_.load(std::memory_order_relaxed);
	const uint64_t avail = write_pos_.load(std::memory_order_acquire) - r;
	const uint32_t n = uint32_t(std::min<uint64_t>(avail, frames));
	const float target = muted_ ? 0.f : target_gain_.load();

	// Once per dry spell
	if (n < frames && !dry_ && flowing_) underruns_++;
	dry_ = n < frames;

	for (uint32_t i = 0; i < frames; i++, out += channels) {
		float l, rr;

		if (i < n) {
			const float* f = &buf_[((r + i) & mask_) * 2];
			fade_ = std::min(1.f, fade_ + fade_step_);
			l = f[0] * fade_;
			rr = f[1] * fade_;
			last_[0] = l;
			last_[1] = rr;
		} else {

			// Nothing queued (paused, or stopped in the debugger)
			fade_ = 0.f;
			last_[0] *= decay_;
			last_[1] *= decay_;
			l = last_[0];
			rr = last_[1];
		}

		gain_ += (target - gain_) * smooth_;
		l = std::clamp(l * gain_, -1.f, 1.f);
		rr = std::clamp(rr * gain_, -1.f, 1.f);

		if (channels == 1) {
			out[0] = 0.5f * (l + rr);
		} else {
			out[0] = l;
			out[1] = rr;
			for (uint32_t c = 2; c < channels; c++)
				out[c] = 0.f;
		}
	}

	read_pos_.store(r + n, std::memory_order_release);
}

void Stream::set_volume_db(double db) {
	db = std::clamp(db, -90.0, 0.0);
	volume_db_ = db;
	target_gain_ = db_to_gain(db);
}

} // namespace rv::host::audio
