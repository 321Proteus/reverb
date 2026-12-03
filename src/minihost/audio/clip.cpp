#include "clip.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rv::host::audio {

namespace {

/// @p s split at each ':'
std::vector<std::string> fields(const std::string& s) {
	std::vector<std::string> out(1);
	for (char c : s) {
		if (c == ':') out.emplace_back();
		else
			out.back() += c;
	}

	return out;
}

/**
 * @brief Field @p i of @p f as a number in [@p lo, @p hi], @p def when it's
 * missing or empty
 */
bool number(const std::vector<std::string>& f, size_t i, double def, double lo,
	double hi, double* out) {
	if (i >= f.size() || f[i].empty()) {
		*out = def;
		return true;
	}

	char* end = nullptr;
	*out = std::strtod(f[i].c_str(), &end);
	return end != f[i].c_str() && *end == 0 && *out >= lo && *out <= hi;
}

std::string format_num(double v) {
	char buf[32];
	std::snprintf(buf, sizeof(buf), "%g", v);
	return buf;
}

/// 0..127, or C4 (60), F#3, Bb2, H3 (= B3), C-1 (0). -1 when it's neither
int parse_key(const std::string& s) {
	if (s.empty()) return -1;

	if (std::isdigit((unsigned char)s[0])) {
		char* end = nullptr;
		const long k = std::strtol(s.c_str(), &end, 10);
		return *end == 0 && k <= 127 ? int(k) : -1;
	}

	static const int kSemi[] = { 9, 11, 0, 2, 4, 5, 7 };
	char letter = char(std::toupper((unsigned char)s[0]));
	if (letter == 'H') letter = 'B'; // European
	if (letter < 'A' || letter > 'G') return -1;

	int semi = kSemi[letter - 'A'];

	size_t i = 1;
	if (i < s.size() && s[i] == '#') semi++, i++;
	else if (i < s.size() && s[i] == 'b')
		semi--, i++;

	char* end = nullptr;
	const long oct = std::strtol(s.c_str() + i, &end, 10);
	if (end == s.c_str() + i || *end != 0) return -1;

	const long k = (oct + 1) * 12 + semi;
	return k >= 0 && k <= 127 ? int(k) : -1;
}

} // namespace

std::shared_ptr<const Clip> make_signal(
	const std::string& spec, double sample_rate, std::string* err) {
	const std::vector<std::string> f = fields(spec);
	const std::string& kind = f[0];
	const bool sine = kind == "sine";

	if (!sine && kind != "impulse" && kind != "noise") {
		*err = "unknown signal '" + kind + "': sine, impulse, noise or silence";
		return nullptr;
	}

	// sine has a frequency before the level
	const size_t max_fields = sine ? 4 : 3;
	double ms = 0, hz = 440, db = 0;
	const bool ok =
		f.size() <= max_fields && number(f, 1, 1000, 1, MAX_DURATION, &ms) &&
		(!sine || number(f, 2, 440, 1, sample_rate / 2, &hz)) &&
		number(f, sine ? 3 : 2, kind == "impulse" ? 0 : -12, -120, 0, &db);
	if (!ok) {
		*err = sine ? "usage: sine[:LEN_MS[:HZ[:DBFS]]], 1 to 60000 ms, 1 Hz "
					  "to half the sample rate, -120 to 0 dBFS"
					: kind + "[:LEN_MS[:DBFS]], 1 to 60000 ms, -120 to 0 dBFS";
		return nullptr;
	}

	auto c = std::make_shared<Clip>();
	c->frames = std::max<uint32_t>(1, uint32_t(ms / 1000.0 * sample_rate));
	c->name = kind + ":" + format_num(ms) +
			  (sine ? ":" + format_num(hz) : std::string()) + ":" +
			  format_num(db);

	constexpr double REPEAT_S = 1.0;
	double play_hz = hz;
	if (sine) {
		const double cycles = std::max(1.0, std::round(hz * REPEAT_S));
		const double n = std::round(cycles * sample_rate / hz);
		if (n < c->frames) {
			c->period = uint32_t(n);
			play_hz = cycles * sample_rate / n;
		}
	} else if (kind == "noise") {
		const uint32_t n = uint32_t(REPEAT_S * sample_rate);
		if (n < c->frames) c->period = n;
	}

	c->left.assign(c->stored(), 0.f);

	const float gain = float(std::pow(10.0, db / 20.0));
	float* out = c->left.data();
	const uint32_t count = c->stored();

	if (sine) {

		const double step = TWO_PI * play_hz / sample_rate;
		const double cs = std::cos(step), sn = std::sin(step);
		double re = 1.0, im = 0.0;
		for (uint32_t i = 0; i < count; i++) {
			if ((i & 4095) == 0) {
				const double ph =
					TWO_PI * std::fmod(play_hz * i / sample_rate, 1.0);
				re = std::cos(ph);
				im = std::sin(ph);
			}
			out[i] = gain * float(im);
			const double next = re * cs - im * sn;
			im = im * cs + re * sn;
			re = next;
		}
	} else if (kind == "impulse")
		out[0] = gain;
	else {
		uint32_t noise = 0x67676767;
		for (uint32_t i = 0; i < count; i++) {
			noise ^= noise << 13, noise ^= noise >> 17, noise ^= noise << 5;
			out[i] = gain * (float(noise) / 4294967296.f * 2.f - 1.f);
		}
	}
	c->right = c->left;
	return c;
}

std::shared_ptr<const Clip> make_note(
	const std::string& spec, double sample_rate, std::string* err) {
	const std::vector<std::string> f = fields(spec);
	const int key = parse_key(f[0]);
	double ms = 0, vel = 0;

	// At least 50 ms (shorter notes would crowd the block's  event list)
	if (key < 0 || f.size() > 3 || !number(f, 1, 1000, 50, MAX_DURATION, &ms) ||
		!number(f, 2, 0.8, 0, 1, &vel)) {
		*err = "usage: note KEY[:LEN_MS[:VELOCITY]], KEY 0..127 or a name "
			   "(C4 = 60, F#3, Bb2), 50 to 60000 ms, velocity 0..1";
		return nullptr;
	}

	auto c = std::make_shared<Clip>();
	c->frames = uint32_t(ms / 1000.0 * sample_rate);
	c->key = int16_t(key);
	c->velocity = float(vel);
	c->note_off = c->frames / 2;
	c->name = f[0] + ":" + format_num(ms) + ":" + format_num(vel);

	return c;
}

} // namespace rv::host::audio
