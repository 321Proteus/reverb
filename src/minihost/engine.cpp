#include "engine.hpp"
#include "crash.hpp"
#include "detect.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>

namespace rv::host {

// Threads

static thread_local bool t_main = false;
static thread_local bool t_audio = false;

bool on_main_thread() { return t_main; }
bool on_audio_thread() { return t_audio; }
void mark_main_thread() { t_main = true; }

// Channels

void Channels::resize(uint32_t channels, uint32_t frames) {
	data_.assign(channels, std::vector<float>(frames, 0.f));
	ptrs_.resize(channels);
	for (uint32_t c = 0; c < channels; c++)
		ptrs_[c] = data_[c].data();
}

void Channels::fill(
	const float* const* stereo, uint32_t frames, uint32_t from, uint32_t to) {
	to = std::min<uint32_t>(to, uint32_t(data_.size()));
	for (uint32_t c = from; c < to; c++)
		std::copy(stereo[(c - from) % 2], stereo[(c - from) % 2] + frames,
			data_[c].begin());
}

void Channels::clear(uint32_t frames) {
	for (auto& ch : data_)
		std::fill(ch.begin(), ch.begin() + frames, 0.f);
}

void Channels::copy_to(float* const* stereo, uint32_t frames) const {
	if (data_.empty()) return;
	const float* l = data_[0].data();
	const float* r = data_.size() > 1 ? data_[1].data() : l;
	std::copy(l, l + frames, stereo[0]);
	std::copy(r, r + frames, stereo[1]);
}

float Channels::peak(uint32_t frames) const {
	float p = 0.f;
	for (const auto& ch : data_)
		for (uint32_t i = 0; i < frames; i++)
			p = std::max(p, std::fabs(ch[i]));
	return p;
}

// Engine

static const char* const kTargetNames[] = { "main", "side", "note" };

static double to_db(float v) {
	return v > 0.f ? 20.0 * std::log10(v) : -INFINITY;
}

Engine::Engine(PluginHost& host, const EngineOptions& opts)
	: host_(host), opts_(opts) {}

Engine::~Engine() { stop(); }

bool Engine::start() {
	const ProcessSetup& s = opts_.setup;
	step("activate");
	if (!host_.activate(s)) {
		rv_host_log("the plugin can't be activated: not processing");
		return false;
	}

	active_ = true;
	for (auto* v : { &main_l_, &main_r_, &side_l_, &side_r_ })
		v->assign(s.block_size, 0.f);
	main_in_[0] = main_l_.data();
	main_in_[1] = main_r_.data();
	side_in_[0] = side_l_.data();
	side_in_[1] = side_r_.data();
	out_l_.assign(s.block_size, 0.f);
	out_r_.assign(s.block_size, 0.f);
	out_[0] = out_l_.data();
	out_[1] = out_r_.data();

	if (opts_.realtime) {
		stream_ = std::make_unique<audio::Stream>(s.sample_rate, s.block_size);
		std::string why = "turned off";
		if (opts_.audio) output_ = audio::open_device(*stream_, &why);
		if (!output_) {
			output_ = audio::open_clock(*stream_, s.block_size);
			output_name_ = "none (" + why + "), paced by the clock";
			rv_host_log("audio output: %s", output_name_.c_str());
		} else {
			output_name_ = output_->describe();
			rv_host_log("audio output: %s, at %.0f dB", output_name_.c_str(),
				stream_->volume_db());
		}
	}

	quit_ = false;
	thread_ = std::thread(&Engine::thread_main, this);

	rv_host_log("activated at %.0f Hz, %u frames per block", s.sample_rate,
		s.block_size);
	rv_host_log("The input is silent by default: use 'signal' and 'note' to "
				"play something "
				"(see --help)");
	return true;
}

void Engine::stop() {
	if (thread_.joinable()) {
		quit_ = true;
		thread_.join();
	}
	// The output reads the stream: it goes first
	output_.reset();
	stream_.reset();

	if (active_) {
		step("deactivate");
		host_.deactivate();
		active_ = false;
		rv_host_log("deactivated after %llu blocks",
			(unsigned long long)blocks_.load());
	}
}

Engine::Progress Engine::progress(Target t) const {
	Progress out;
	std::lock_guard<std::mutex> lock(input_mutex_);
	const Player& p = shown_[t];
	if (!p.playing || !p.clip) return out;

	out.playing = true;
	out.pos = p.pos;
	out.frames = p.clip->frames;
	out.source = p.clip->source.empty() ? p.clip->name : p.clip->source;
	return out;
}

void Engine::describe() const {
	if (!active_) {
		rv_host_log("not processing");
		return;
	}

	const int64_t b = budget_;
	char state[48];

	if (b < 0) std::snprintf(state, sizeof(state), "playing");
	else if (b == 0)
		std::snprintf(state, sizeof(state), "paused");
	else
		std::snprintf(state, sizeof(state), "%lld blocks to go", (long long)b);

	rv_host_log("engine %s, %llu blocks run, output peak %.1f dBFS", state,
		(unsigned long long)blocks_.load(), to_db(peak_.load()));

	{
		std::string line = "input:";
		std::lock_guard<std::mutex> lock(input_mutex_);

		for (int t = 0; t < TARGETS; t++) {
			const Player& p = shown_[t];
			line += std::string(t ? ", " : " ") + kTargetNames[t] + " ";

			if (!p.playing) {
				line += "silent";
				continue;
			}

			line += p.clip->name;
			char buf[48];

			if (p.passes == 0) {
				std::snprintf(buf, sizeof(buf), " (pass %lld, looping)",
					(long long)p.pass);
			} else if (p.passes > 1) {
				std::snprintf(buf, sizeof(buf), " (pass %lld of %lld)",
					(long long)p.pass, (long long)p.passes);
			} else {
				buf[0] = 0;
			}

			line += buf;
		}
		rv_host_log("%s", line.c_str());
	}

	if (!stream_) rv_host_log("audio output: none (not in real time)");
	else if (!output_->audible())
		rv_host_log("audio output: %s", output_name_.c_str());
	else
		rv_host_log("audio output: %s, %g dB%s, %llu underruns",
			output_name_.c_str(), stream_->volume_db(),
			stream_->muted() ? ", muted" : "",
			(unsigned long long)stream_->underruns());
}

// Input

void Engine::queue(InputCommand c) {
	std::lock_guard<std::mutex> lock(input_mutex_);
	pending_.push_back(std::move(c));
}

void Engine::play(Target t, std::shared_ptr<const audio::Clip> clip) {
	if (clip) rv_host_log("%s: %s", kTargetNames[t], clip->name.c_str());
	else
		rv_host_log("%s: stopped", kTargetNames[t]);

	std::lock_guard<std::mutex> lock(input_mutex_);
	last_target_ = clip ? t : (last_target_ == t ? -1 : last_target_);
	pending_.push_back({ InputCommand::PLAY, t, std::move(clip), 1 });
}

void Engine::loop(int64_t n) {
	std::lock_guard<std::mutex> lock(input_mutex_);
	if (last_target_ < 0) {
		rv_host_log("nothing to loop: play a 'signal' or a 'note' first");
		return;
	}
	if (n > 0)
		rv_host_log("%s: %lld times", kTargetNames[last_target_], (long long)n);
	else
		rv_host_log("%s: looping until 'endloop'", kTargetNames[last_target_]);
	pending_.push_back(
		{ InputCommand::LOOP, Target(last_target_), nullptr, n });
}

void Engine::end_loop() {
	rv_host_log("loops end after their current pass");
	queue({ InputCommand::END_LOOP, MAIN, nullptr, 0 });
}

void Engine::apply_input_commands() {
	// Never waits on a command thread: what's queued now waits a block
	std::unique_lock<std::mutex> lock(input_mutex_, std::try_to_lock);
	if (!lock.owns_lock()) return;

	for (InputCommand& c : pending_) {
		Player& p = players_[c.target];
		switch (c.kind) {
		case InputCommand::PLAY:
			p.clip = std::move(c.clip);
			p.playing = p.clip != nullptr;
			p.pos = 0;
			p.pass = p.passes = 1;
			break;

		case InputCommand::LOOP:
			if (!p.clip) break;
			p.passes = c.n > 0 ? c.n : 0;
			if (!p.playing) { // start over
				p.playing = true;
				p.pos = 0;
				p.pass = 1;
			}
			break;

		case InputCommand::END_LOOP:
			for (Player& q : players_)
				q.passes = q.pass;
			break;
		}
	}
	pending_.clear();
}

void Engine::render(Player& p, float* l, float* r, uint32_t frames,
	std::vector<NoteEvent>* notes) {
	uint32_t i = 0;
	while (i < frames && p.playing) {
		const audio::Clip& c = *p.clip;
		const uint32_t n = std::min(frames - i, c.frames - p.pos);

		if (c.is_note()) {
			if (p.pos == 0) {
				notes->push_back({ i, c.key, c.velocity, true });
				p.sounding = true;
			}
			if (c.note_off >= p.pos && c.note_off < p.pos + n) {
				notes->push_back(
					{ i + (c.note_off - p.pos), c.key, 0.f, false });
				p.sounding = false;
			}
		} else {
			// A repeating clip wraps around its stored audio
			const uint32_t len = c.stored();
			for (uint32_t done = 0; done < n;) {
				const uint32_t at = (p.pos + done) % len;
				const uint32_t k = std::min(n - done, len - at);
				std::copy_n(c.left.data() + at, k, l + i + done);
				std::copy_n(c.right.data() + at, k, r + i + done);
				done += k;
			}
		}

		i += n;
		p.pos += n;
		if (p.pos == c.frames) {
			p.pos = 0;
			if (p.passes != 0 && p.pass >= p.passes) p.playing = false;
			else
				p.pass++;
		}
	}

	if (l) {
		std::fill(l + i, l + frames, 0.f);
		std::fill(r + i, r + frames, 0.f);
	}
}

void Engine::make_block(uint32_t frames, std::vector<NoteEvent>* notes) {
	notes->clear();

	// A note replaced or stopped while on is let go first
	Player& np = players_[NOTE];
	const int16_t old_key = np.clip ? np.clip->key : -1;
	apply_input_commands();
	if (np.sounding && (!np.playing || np.pos == 0)) {
		notes->push_back({ 0, old_key, 0.f, false });
		np.sounding = false;
	}

	render(players_[MAIN], main_l_.data(), main_r_.data(), frames, nullptr);
	render(players_[SIDE], side_l_.data(), side_r_.data(), frames, nullptr);
	render(np, nullptr, nullptr, frames, notes);

	if (std::unique_lock<std::mutex> lock(input_mutex_, std::try_to_lock);
		lock.owns_lock())
		std::copy(players_, players_ + TARGETS, shown_);
}

bool Engine::wait_for_room() {
	// Up to ahead() queued - the ring holds more, but eech frame is a
	// frame later that an input command is out
	const uint32_t frames = opts_.setup.block_size;
	const uint32_t limit = std::max(stream_->ahead(), frames);
	while (!quit_) {
		const uint32_t queued = stream_->queued();
		if (queued + frames <= limit && stream_->writable() >= frames)
			return true;

		// Half the time the output takes to read the extra frames
		const uint32_t want = queued + frames;
		const uint32_t over = want > limit ? want - limit : 1;
		const double us = 1e6 * over / opts_.setup.sample_rate;
		std::this_thread::sleep_for(
			std::chrono::microseconds(int64_t(std::max(500.0, us / 2))));
	}
	return false;
}

void Engine::thread_main() {
	t_audio = true;
	prepare_thread_for_crashes();
	const ProcessSetup s = opts_.setup;
	std::vector<NoteEvent> notes;

	int64_t pos = 0;
	float wnd_peak = 0.f, last_wnd_peak = 0.f;
	int64_t wnd_frames = 0;

	bool log_first = false;
	bool log_bad = false;

	while (!quit_) {
		const int64_t b = budget_;
		if (b == 0) {
			if (stream_) stream_->set_flowing(false);
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			continue;
		}

		if (!started_) {
			step("start");
			if (!host_.start_processing()) {
				rv_host_log("start_processing was refused, pausing");
				budget_ = 0;
				continue;
			}
			started_ = true;
		}

		if (stream_ && !wait_for_room()) break;

		if (pos == 0) step("process");
		make_block(s.block_size, &notes);
		std::fill(out_l_.begin(), out_l_.end(), 0.f);
		std::fill(out_r_.begin(), out_r_.end(), 0.f);
		const Block block{ s.block_size, pos, s.sample_rate, opts_.tempo,
			main_in_, side_in_, notes.data(), notes.size(), out_ };
		const float peak = host_.process(block);

		if (stream_ &&
			stream_->write(out_l_.data(), out_r_.data(), s.block_size) &&
			!log_bad) {
			rv_host_log("block %llu: the output has NaN or infinite samples, "
						"silenced (only the first is logged)",
				(unsigned long long)blocks_.load());
			log_bad = true;
		}
		if (stream_) stream_->set_flowing(true);

		pos += s.block_size;
		blocks_++;

		// The peak of the last full second and the one under way, so that a
		// short run reports one too
		wnd_peak = std::max(wnd_peak, peak);
		wnd_frames += s.block_size;
		peak_ = std::max(last_wnd_peak, wnd_peak);

		if (wnd_frames >= int64_t(s.sample_rate)) {
			last_wnd_peak = wnd_peak;
			wnd_peak = 0.f;
			wnd_frames = 0;
		}

		if (!log_first) {
			rv_host_log(
				"first block processed, output peak %.1f dBFS", to_db(peak));
			log_first = true;
		}

		if (b > 0) {
			int64_t cur = b;
			// Only count down a budget nobody changed meanwhile
			if (budget_.compare_exchange_strong(cur, b - 1) && b == 1)
				rv_host_log("ran the requested blocks, paused");
		}
	}

	if (started_) {
		step("stop");
		host_.stop_processing();
		started_ = false;
	}
}

} // namespace rv::host
