#include "audio.hpp"
#include "minihost/host.hpp"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <cstdio>
#include <future>
#include <thread>

/**
 * @file device_win.cpp
 * @brief open_device() implementation on Windows
 * WASAPI in shared mode on the default render endpoint
 * with Windows converting the stream's rate and channels to the mix
 * format
 */
namespace rv::host::audio {

namespace {

/// PKEY_Device_FriendlyName, without linking propsys for it
const PROPERTYKEY kFriendlyName = {
	{ 0xa45c254e, 0xdf1c, 0x4efd,
		{ 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
	14
};

/// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT, without ksmedia.h's GUID linkage
const GUID kFloatFormat = { 0x00000003, 0x0000, 0x0010,
	{ 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

const REFERENCE_TIME kBufferTime = 200000; // 20 ms, in 100 ns units

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

template <class T> void release(T*& p) {
	if (p) p->Release();
	p = nullptr;
}

std::string hr_text(const char* what, HRESULT hr) {
	char buf[96];
	std::snprintf(buf, sizeof(buf), "%s failed: 0x%08lx", what,
		static_cast<unsigned long>(hr));
	return buf;
}

std::string narrow(const wchar_t* w) {
	const int n =
		WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
	if (n <= 1) return {};
	std::string s(size_t(n - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
	return s;
}

IMMDevice* default_endpoint(std::string* err) {
	IMMDeviceEnumerator* en = nullptr;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
		CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
	if (FAILED(hr)) {
		if (err) *err = hr_text("the device enumerator", hr);
		return nullptr;
	}

	IMMDevice* dev = nullptr;
	hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
	en->Release();
	if (FAILED(hr) && err)
		*err = hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
				   ? "no output device"
				   : hr_text("the default endpoint", hr);
	return SUCCEEDED(hr) ? dev : nullptr;
}

std::string friendly_name(IMMDevice* dev) {
	std::string name = "the default output";
	IPropertyStore* props = nullptr;
	if (FAILED(dev->OpenPropertyStore(STGM_READ, &props))) return name;

	PROPVARIANT v;
	PropVariantInit(&v);
	if (SUCCEEDED(props->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR)
		name = narrow(v.pwszVal);
	PropVariantClear(&v);
	props->Release();
	return name;
}

/// The mix format's rate; on the calling thread, which has COM
double mix_rate(IMMDevice* dev) {
	IAudioClient* client = nullptr;
	if (FAILED(dev->Activate(
			__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client)))
		return 0;
	WAVEFORMATEX* mix = nullptr;
	double rate = 0;
	if (SUCCEEDED(client->GetMixFormat(&mix))) {
		rate = mix->nSamplesPerSec;
		CoTaskMemFree(mix);
	}
	client->Release();
	return rate;
}

class WinOutput : public Output {
public:
	explicit WinOutput(Stream& stream) : stream_(stream) {}

	~WinOutput() override {
		quit_ = true;
		if (thread_.joinable()) thread_.join();
	}

	/// Opens the device on the render thread and waits for the outcome
	bool open(std::string* err) {
		std::promise<bool> opened;
		auto result = opened.get_future();
		thread_ = std::thread(&WinOutput::run, this, &opened);
		if (result.get()) return true;
		thread_.join();
		if (err) *err = error_;
		return false;
	}

	std::string describe() const override {
		char buf[64] = "";
		if (mix_rate_ > 0 && mix_rate_ != stream_.sample_rate())
			std::snprintf(buf, sizeof(buf), " (%.0f Hz, converted)", mix_rate_);
		return "\"" + name_ + "\"" + buf;
	}

	bool audible() const override { return true; }

private:
	void run(std::promise<bool>* opened) {
		const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

		const bool ok = start();
		opened->set_value(ok); // `opened` is gone after this
		if (ok) loop();

		if (client_) client_->Stop();
		release(render_);
		release(client_);
		release(dev_);
		if (event_) CloseHandle(event_);
		if (SUCCEEDED(co)) CoUninitialize();
	}

	bool start() {
		dev_ = default_endpoint(&error_);
		if (!dev_) return false;
		name_ = friendly_name(dev_);
		mix_rate_ = mix_rate(dev_);

		HRESULT hr = dev_->Activate(
			__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client_);
		if (FAILED(hr)) return fail("IMMDevice::Activate", hr);

		// Interleaved stereo float at the plugin's rate: Windows converts
		WAVEFORMATEXTENSIBLE f = {};
		f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
		f.Format.nChannels = 2;
		f.Format.nSamplesPerSec = DWORD(stream_.sample_rate());
		f.Format.wBitsPerSample = 32;
		f.Format.nBlockAlign = 2 * sizeof(float);
		f.Format.nAvgBytesPerSec =
			f.Format.nSamplesPerSec * f.Format.nBlockAlign;
		f.Format.cbSize = sizeof(f) - sizeof(WAVEFORMATEX);
		f.Samples.wValidBitsPerSample = 32;
		f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
		f.SubFormat = kFloatFormat;

		hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
			AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
				AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
				AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
			kBufferTime, 0, &f.Format, nullptr);
		if (FAILED(hr)) return fail("IAudioClient::Initialize", hr);

		event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (!event_)
			return fail("CreateEvent", HRESULT_FROM_WIN32(GetLastError()));
		hr = client_->SetEventHandle(event_);
		if (FAILED(hr)) return fail("IAudioClient::SetEventHandle", hr);

		hr = client_->GetBufferSize(&frames_);
		if (FAILED(hr)) return fail("IAudioClient::GetBufferSize", hr);
		hr =
			client_->GetService(__uuidof(IAudioRenderClient), (void**)&render_);
		if (FAILED(hr)) return fail("IAudioClient::GetService", hr);

		// Starts on silence, as the stream is empty yet
		BYTE* data = nullptr;
		if (SUCCEEDED(render_->GetBuffer(frames_, &data)))
			render_->ReleaseBuffer(frames_, AUDCLNT_BUFFERFLAGS_SILENT);

		hr = client_->Start();
		if (FAILED(hr)) return fail("IAudioClient::Start", hr);
		return true;
	}

	void loop() {
		while (!quit_) {
			// Timed, so that quit_ is seen without a buffer request
			if (WaitForSingleObject(event_, 100) != WAIT_OBJECT_0) continue;

			UINT32 padding = 0;
			HRESULT hr = client_->GetCurrentPadding(&padding);
			if (SUCCEEDED(hr)) {
				const UINT32 n = frames_ - padding;
				BYTE* data = nullptr;
				if (n == 0) continue;

				hr = render_->GetBuffer(n, &data);
				if (SUCCEEDED(hr)) {
					stream_.read(reinterpret_cast<float*>(data), n, 2);
					hr = render_->ReleaseBuffer(n, 0);
				}
			}

			if (FAILED(hr)) {
				// e.g. AUDCLNT_E_DEVICE_INVALIDATED: the device was unplugged
				rv_host_log("audio output stopped: 0x%08lx; restart the "
							"minihost to use the new default device",
					static_cast<unsigned long>(hr));
				return;
			}
		}
	}

	bool fail(const char* what, HRESULT hr) {
		error_ = hr_text(what, hr);
		return false;
	}

	Stream& stream_;
	std::thread thread_;
	std::atomic<bool> quit_{ false };

	// Set up by the render thread before open() returns
	std::string error_, name_;
	double mix_rate_ = 0;

	IMMDevice* dev_ = nullptr;
	IAudioClient* client_ = nullptr;
	IAudioRenderClient* render_ = nullptr;
	HANDLE event_ = nullptr;
	UINT32 frames_ = 0;
};

} // namespace

std::unique_ptr<Output> open_device(Stream& stream, std::string* err) {
	auto out = std::make_unique<WinOutput>(stream);
	if (!out->open(err)) return nullptr;
	return out;
}

double device_rate() {
	// On a thread of its own, to keep COM off the main thread
	double rate = 0;
	std::thread([&rate] {
		const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (IMMDevice* dev = default_endpoint(nullptr)) {
			rate = mix_rate(dev);
			dev->Release();
		}
		if (SUCCEEDED(co)) CoUninitialize();
	}).join();

	return rate;
}

} // namespace rv::host::audio
