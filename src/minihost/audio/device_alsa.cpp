#include "audio.hpp"
#include "minihost/host.hpp"
#include <dlfcn.h>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

/**
 * @file device_alsa.cpp
 * @brief open_device() implementation on Linux
 * ALSA's default PCM, which goes through
 * PipeWire or PulseAudio when one runs, and converts the rate and format
 * itself (the plug layer)
 * libasound is loaded at runtime.
 */
namespace rv::host::audio {

namespace {

// The few declarations of <alsa/asoundlib.h> used here
struct snd_pcm_t;
using snd_pcm_uframes_t = unsigned long;
using snd_pcm_sframes_t = long;
using snd_lib_error_handler_t = void (*)(
	const char*, int, const char*, int, const char*, ...);

constexpr int SND_PCM_STREAM_PLAYBACK = 0;
constexpr int SND_PCM_ACCESS_RW_INTERLEAVED = 3;
constexpr int SND_PCM_FORMAT_FLOAT_LE = 14;
constexpr unsigned kLatencyUs = 40000;

struct Alsa {
	int (*pcm_open)(snd_pcm_t**, const char*, int, int);
	int (*pcm_set_params)(
		snd_pcm_t*, int, int, unsigned, unsigned, int, unsigned);
	int (*pcm_get_params)(snd_pcm_t*, snd_pcm_uframes_t*, snd_pcm_uframes_t*);
	snd_pcm_sframes_t (*pcm_writei)(snd_pcm_t*, const void*, snd_pcm_uframes_t);
	int (*pcm_recover)(snd_pcm_t*, int, int);
	int (*pcm_drop)(snd_pcm_t*);
	int (*pcm_close)(snd_pcm_t*);
	const char* (*strerror)(int);
	int (*lib_error_set_handler)(snd_lib_error_handler_t);
};

void quiet(const char*, int, const char*, int, const char*, ...) {}

/// libasound's functions, loaded once; null with the reason in @p err
const Alsa* alsa(std::string* err) {
	static Alsa a;
	static std::string error;
	static const bool loaded = [] {
		void* lib = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
		if (!lib) {
			error = "libasound.so.2 not found";
			return false;
		}

		bool ok = true;
		auto get = [&](auto& fn, const char* name) {
			fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
				dlsym(lib, name));
			if (!fn) ok = false;
		};

		get(a.pcm_open, "snd_pcm_open");
		get(a.pcm_set_params, "snd_pcm_set_params");
		get(a.pcm_get_params, "snd_pcm_get_params");
		get(a.pcm_writei, "snd_pcm_writei");
		get(a.pcm_recover, "snd_pcm_recover");
		get(a.pcm_drop, "snd_pcm_drop");
		get(a.pcm_close, "snd_pcm_close");
		get(a.strerror, "snd_strerror");
		get(a.lib_error_set_handler, "snd_lib_error_set_handler");

		if (!ok) {
			error = "libasound.so.2 lacks a function";
			return false;
		}

		// ALSA's own messages would go to stderr
		a.lib_error_set_handler(&quiet);
		return true;
	}();

	if (!loaded && err) *err = error;
	return loaded ? &a : nullptr;
}

class AlsaOutput : public Output {
public:
	AlsaOutput(Stream& stream, const Alsa& a) : stream_(stream), a_(a) {}

	~AlsaOutput() override {
		quit_ = true;
		if (thread_.joinable()) thread_.join();
		if (pcm_) {
			a_.pcm_drop(pcm_);
			a_.pcm_close(pcm_);
		}
	}

	bool open(std::string* err) {
		int r = a_.pcm_open(&pcm_, "default", SND_PCM_STREAM_PLAYBACK, 0);
		if (r < 0) {
			pcm_ = nullptr;
			return fail(err, "Can't open \"default\"", r);
		}

		// Interleaved stereo float at the plugin's rate, resampled if needed
		r = a_.pcm_set_params(pcm_, SND_PCM_FORMAT_FLOAT_LE,
			SND_PCM_ACCESS_RW_INTERLEAVED, 2, unsigned(stream_.sample_rate()),
			1, kLatencyUs);
		if (r < 0) return fail(err, "snd_pcm_set_params", r);

		snd_pcm_uframes_t buffer = 0, period = 0;
		if (a_.pcm_get_params(pcm_, &buffer, &period) < 0 || period == 0)
			period = 256;
		period_ = uint32_t(period);
		scratch_.assign(period_ * 2, 0.f);

		thread_ = std::thread(&AlsaOutput::run, this);
		return true;
	}

	std::string describe() const override { return "ALSA \"default\""; }
	bool audible() const override { return true; }

private:
	/// Blocking writes of a period each: ALSA paces the loop
	void run() {
		while (!quit_) {
			stream_.read(scratch_.data(), period_, 2);
			const float* p = scratch_.data();
			snd_pcm_uframes_t left = period_;

			while (left > 0 && !quit_) {
				snd_pcm_sframes_t n = a_.pcm_writei(pcm_, p, left);
				if (n < 0) {
					// Underruns (e.g. after a breakpoint) and suspends
					const int r = a_.pcm_recover(pcm_, int(n), 1);
					if (r < 0) {
						rv_host_log("audio output stopped: %s", a_.strerror(r));
						return;
					}
					continue;
				}
				p += n * 2;
				left -= snd_pcm_uframes_t(n);
			}
		}
	}

	bool fail(std::string* err, const char* what, int r) {
		if (err) *err = std::string(what) + ": " + a_.strerror(r);
		return false;
	}

	Stream& stream_;
	const Alsa& a_;
	snd_pcm_t* pcm_ = nullptr;
	uint32_t period_ = 256;
	std::vector<float> scratch_;
	std::atomic<bool> quit_{ false };
	std::thread thread_;
};

} // namespace

std::unique_ptr<Output> open_device(Stream& stream, std::string* err) {
	const Alsa* a = alsa(err);
	if (!a) return nullptr;
	auto out = std::make_unique<AlsaOutput>(stream, *a);
	if (!out->open(err)) return nullptr;
	return out;
}

/// "default" has no rate of its own: the plugin's is converted
double device_rate() { return 0; }

} // namespace rv::host::audio
