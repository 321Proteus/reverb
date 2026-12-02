#include "audio.hpp"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <cctype>
#include <cstdio>

/**
 * @file device_mac.cpp
 * @brief open_device() implementation on macOS
 * The default output AudioUnit, which follows
 * the system's default device and converts the stream's sample rate to the
 * device's
 */
namespace rv::host::audio {

namespace {

/** @brief An OSStatus for the log: its four characters when it has them */
std::string status_text(OSStatus s) {
	const uint32_t u = uint32_t(s);
	const char c[4] = { char(u >> 24), char(u >> 16), char(u >> 8), char(u) };
	char buf[32];

	bool ok = 1;
	for (int i = 0; i <= 3; i++)
		if (!std::isprint(i)) {
			ok = 0;
			break;
		}

	if (ok)
		std::snprintf(buf, sizeof(buf), "'%c%c%c%c'", c[0], c[1], c[2], c[3]);
	else
		std::snprintf(buf, sizeof(buf), "%d", int(s));

	return buf;
}

AudioObjectID default_device() {
	const AudioObjectPropertyAddress addr = {
		kAudioHardwarePropertyDefaultOutputDevice,
		kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
	};

	AudioObjectID dev = kAudioObjectUnknown;
	UInt32 size = sizeof(dev);

	if (AudioObjectGetPropertyData(
			kAudioObjectSystemObject, &addr, 0, nullptr, &size, &dev) != noErr)
		return kAudioObjectUnknown;

	return dev;
}

std::string device_name(AudioObjectID dev) {
	const AudioObjectPropertyAddress addr = { kAudioObjectPropertyName,
		kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };

	CFStringRef name = nullptr;
	UInt32 size = sizeof(name);

	if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, &name) !=
			noErr ||
		!name)
		return "The default output";

	char buf[256];
	std::string out =
		CFStringGetCString(name, buf, sizeof(buf), kCFStringEncodingUTF8)
			? buf
			: "the default output";
	CFRelease(name);

	return out;
}

double nominal_rate(AudioObjectID dev) {
	const AudioObjectPropertyAddress addr = {
		kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal,
		kAudioObjectPropertyElementMain
	};

	Float64 rate = 0;
	UInt32 size = sizeof(rate);

	if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, &rate) !=
		noErr)
		return 0;

	return rate;
}

class MacOutput : public Output {
public:
	explicit MacOutput(Stream& stream) : stream_(stream) {}

	~MacOutput() override {
		if (!unit_) return;
		if (started_) AudioOutputUnitStop(unit_);
		AudioUnitUninitialize(unit_);
		AudioComponentInstanceDispose(unit_);
	}

	bool open(std::string* err) {
		const AudioObjectID dev = default_device();
		if (dev == kAudioObjectUnknown) return fail(err, "No output device");

		name_ = device_name(dev);
		device_rate_ = nominal_rate(dev);

		AudioComponentDescription desc = {};
		desc.componentType = kAudioUnitType_Output;
		desc.componentSubType = kAudioUnitSubType_DefaultOutput;
		desc.componentManufacturer = kAudioUnitManufacturer_Apple;
		AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
		if (!comp) return fail(err, "No default output unit");

		OSStatus s = AudioComponentInstanceNew(comp, &unit_);
		if (s != noErr) return fail(err, "AudioComponentInstanceNew", s);

		AudioStreamBasicDescription f = {};

		f.mSampleRate = stream_.sample_rate();
		f.mFormatID = kAudioFormatLinearPCM;
		f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
		f.mChannelsPerFrame = 2;
		f.mBitsPerChannel = 32;
		f.mFramesPerPacket = 1;
		f.mBytesPerFrame = f.mBytesPerPacket = 2 * sizeof(float);

		s = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat,
			kAudioUnitScope_Input, 0, &f, sizeof(f));
		if (s != noErr) return fail(err, "The stream format", s);

		AURenderCallbackStruct cb = { &MacOutput::render, this };
		s = AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback,
			kAudioUnitScope_Input, 0, &cb, sizeof(cb));
		if (s != noErr) return fail(err, "The render callback", s);

		s = AudioUnitInitialize(unit_);
		if (s != noErr) return fail(err, "AudioUnitInitialize", s);
		s = AudioOutputUnitStart(unit_);
		if (s != noErr) return fail(err, "AudioOutputUnitStart", s);
		started_ = true;
		return true;
	}

	std::string describe() const override {
		char buf[64] = "";
		if (device_rate_ > 0 && device_rate_ != stream_.sample_rate())
			std::snprintf(
				buf, sizeof(buf), " (%.0f Hz, converted)", device_rate_);
		return "\"" + name_ + "\"" + buf;
	}

	bool audible() const override { return true; }

private:
	bool fail(std::string* err, const char* what, OSStatus s = noErr) {
		if (err)
			*err = s == noErr
					   ? what
					   : std::string(what) + " failed: " + status_text(s);
		return false;
	}

	/// On CoreAudio's I/O thread
	static OSStatus render(void* self, AudioUnitRenderActionFlags*,
		const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {

		AudioBuffer& b = io->mBuffers[0]; // interleaved

		static_cast<MacOutput*>(self)->stream_.read(
			static_cast<float*>(b.mData), frames, 2);

		return noErr;
	}

	Stream& stream_;
	AudioComponentInstance unit_ = nullptr;
	bool started_ = false;
	std::string name_;
	double device_rate_ = 0;
};

} // namespace

std::unique_ptr<Output> open_device(Stream& stream, std::string* err) {
	auto out = std::make_unique<MacOutput>(stream);
	if (!out->open(err)) return nullptr;

	return out;
}

double device_rate() {
	const AudioObjectID dev = default_device();
	return dev == kAudioObjectUnknown ? 0 : nominal_rate(dev);
}

} // namespace rv::host::audio
