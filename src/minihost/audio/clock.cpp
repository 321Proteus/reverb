#include "audio.hpp"
#include <chrono>
#include <thread>

namespace rv::host::audio {

namespace {

// A device without the sound reads a block on every tick of a clock
class ClockOutput : public Output {
public:
	ClockOutput(Stream& stream, uint32_t block_size)
		: stream_(stream), frames_(block_size), scratch_(block_size * 2) {
		thread_ = std::thread(&ClockOutput::run, this);
	}

	~ClockOutput() override {
		quit_ = true;
		thread_.join();
	}

	std::string describe() const override { return "none, paced by the clock"; }
	bool audible() const override { return false; }

private:
	void run() {
		using clock = std::chrono::steady_clock;
		const auto period = std::chrono::duration_cast<clock::duration>(
			std::chrono::duration<double>(frames_ / stream_.sample_rate()));
		auto next = clock::now();

		while (!quit_) {
			stream_.read(scratch_.data(), frames_, 2);
			next += period;
			const auto now = clock::now();
			if (now < next) std::this_thread::sleep_until(next);

			// Don't race to catch up after a long stop (e.g. a breakpoint)
			else if (now - next > std::chrono::milliseconds(100))
				next = now;
		}
	}

	Stream& stream_;
	uint32_t frames_;
	std::vector<float> scratch_;
	std::atomic<bool> quit_{ false };
	std::thread thread_;
};

} // namespace

std::unique_ptr<Output> open_clock(Stream& stream, uint32_t block_size) {
	return std::make_unique<ClockOutput>(stream, block_size);
}

} // namespace rv::host::audio
