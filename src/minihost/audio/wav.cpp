#include "clip.hpp"
#include "minihost/host.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>

/**
 * @file wav.cpp
 * @brief load_wav(): RIFF/WAVE files as clips
 */
namespace rv::host::audio {

namespace {

constexpr uint16_t FORMAT_PCM = 1, FORMAT_FLOAT = 3, FORMAT_EXTENSIBLE = 0xFFFE;

uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t u32(const uint8_t* p) {
	return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
		   uint32_t(p[3]) << 24;
}

/// One sample at @p p, as -1..1
float sample(const uint8_t* p, uint16_t format, uint16_t bits) {
	if (format == FORMAT_FLOAT) {
		if (bits == 32) {
			uint32_t u = u32(p);
			float f;
			std::memcpy(&f, &u, 4);
			return f;
		}

		const uint64_t u = uint64_t(u32(p)) | uint64_t(u32(p + 4)) << 32;
		double d;
		std::memcpy(&d, &u, 8);

		return float(d);
	}

	switch (bits) {
	case 8:	 return (int(p[0]) - 128) / 128.f; // unsigned
	case 16: return int16_t(u16(p)) / 32768.f;
	case 24: // into the top three bytes of an int32
		return int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 |
					   uint32_t(p[2]) << 24) /
			   2147483648.f;
	default: return int32_t(u32(p)) / 2147483648.f;
	}
}

std::string base_name(const std::string& path) {
	const size_t sep = path.find_last_of("/\\");
	return sep == std::string::npos ? path : path.substr(sep + 1);
}

} // namespace

std::shared_ptr<const Clip> load_wav(const std::string& path,
	double sample_rate, std::string* err, double gain_db) {

	std::FILE* f = std::fopen(path.c_str(), "rb");
	if (!f) {
		*err = "can't open '" + path + "'";
		return nullptr;
	}

	std::vector<uint8_t> file;
	uint8_t buf[65536];

	for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) {
		file.insert(file.end(), buf, buf + n);
		if (file.size() > (1u << 30)) break; // more than any 600 s clip
	}

	std::fclose(f);

	const std::string name = base_name(path);
	auto fail = [&](const char* why) {
		*err = name + ": " + why;
		return nullptr;
	};

	if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) != 0 ||
		std::memcmp(file.data() + 8, "WAVE", 4) != 0)
		return fail("not a WAV file (RIFF/WAVE)");

	// fmt first, then data, others skipped
	const uint8_t* fmt = nullptr;
	const uint8_t* data = nullptr;

	size_t data_size = 0;

	for (size_t pos = 12; pos + 8 <= file.size();) {
		const uint8_t* ch = file.data() + pos;
		size_t size = u32(ch + 4);
		const size_t room = file.size() - pos - 8;

		if (!std::memcmp(ch, "fmt ", 4) && size >= 16 && size <= room)
			fmt = ch + 8;
		else if (!std::memcmp(ch, "data", 4)) {
			// Streamed files leave the size 0 or ~0, the rest of the file
			data = ch + 8;
			data_size = size == 0 || size > room ? room : size;
			break;
		}

		pos += 8 + size + (size & 1);
	}

	if (!fmt) return fail("no fmt chunk");
	if (!data) return fail("no data chunk");

	uint16_t format = u16(fmt);
	const uint16_t channels = u16(fmt + 2);
	const uint32_t rate = u32(fmt + 4);
	const uint16_t align = u16(fmt + 12);
	const uint16_t bits = u16(fmt + 14);

	if (format == FORMAT_EXTENSIBLE && u32(fmt - 4) >= 40)
		format = u16(fmt + 24); // the sub-format GUID starts with the code

	const bool pcm = format == FORMAT_PCM &&
					 (bits == 8 || bits == 16 || bits == 24 || bits == 32);
	const bool flt = format == FORMAT_FLOAT && (bits == 32 || bits == 64);
	if (!pcm && !flt)
		return fail("Only 8, 16, 24 or 32-bit PCM and 32 or 64-bit float "
					"are supported");
	if (channels == 0 || align < channels * (bits / 8))
		return fail("Bad channel count or block align");

	uint32_t frames = uint32_t(data_size / align);
	if (frames == 0) return fail("No samples");

	const uint32_t max = uint32_t(MAX_DURATION * rate);
	const bool cut = frames > max;
	if (cut) frames = max;

	auto c = std::make_shared<Clip>();
	c->name = name;
	c->source = path;
	c->frames = frames;
	if (gain_db != 0.0) {
		char g[32];
		std::snprintf(g, sizeof(g), " (%+.1f dB)", gain_db);
		c->name += g;
	}
	c->left.resize(frames);
	c->right.resize(frames);

	// Mono to both sides; past two channels, the first two
	const size_t step = bits / 8;
	for (uint32_t i = 0; i < frames; i++) {
		const uint8_t* p = data + size_t(i) * align;
		c->left[i] = sample(p, format, bits);
		c->right[i] =
			channels > 1 ? sample(p + step, format, bits) : c->left[i];
	}

	if (gain_db != 0.0) {
		const float g = float(std::pow(10.0, gain_db / 20.0));
		for (uint32_t i = 0; i < frames; i++) {
			c->left[i] *= g;
			c->right[i] *= g;
		}
	}

	rv_host_log("%s: %u Hz, %u channel%s, %u-bit %s, %.2f s (%u frames)%s%s",
		name.c_str(), rate, channels, channels == 1 ? "" : "s", bits,
		flt ? "float" : "PCM", frames / double(rate), frames,
		cut ? " (cut at 600 s)" : "",
		rate != uint32_t(sample_rate) ? ", played as is at the plugin's rate"
									  : "");

	return c;
}

} // namespace rv::host::audio
