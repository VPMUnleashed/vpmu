// license:BSD-3-Clause

// vpmu_unity's sound: the Windows audio interfaces Unity plays through (MMDevice, WASAPI in shared mode), with one
// output device whose "speaker" is the ring in spooky_video. Nothing is heard from the game itself.

#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "spooky_video.h"

namespace {

spooky_video *g_shared;
constexpr UINT32 RATE = spooky_video::AUDIO_HZ, BUFFER = RATE / 25; // 40 ms
constexpr REFERENCE_TIME PERIOD = 100000;                           // 10 ms
constexpr wchar_t ID[] = L"{0.0.0.00000000}.{56504d55-0000-4000-8000-53504f4f4b59}", NAME[] = L"VPMU";

void mix_format(WAVEFORMATEXTENSIBLE &f)
{
	memset(&f, 0, sizeof(f));
	f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	f.Format.nChannels = 2;
	f.Format.nSamplesPerSec = RATE;
	f.Format.wBitsPerSample = 32;
	f.Format.nBlockAlign = 8;
	f.Format.nAvgBytesPerSec = RATE * 8;
	f.Format.cbSize = sizeof(f) - sizeof(f.Format);
	f.Samples.wValidBitsPerSample = 32;
	f.dwChannelMask = 3; // front left and right
	f.SubFormat = { 3, 0, 0x10, { 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71 } }; // IEEE float
}

wchar_t *com_string(const wchar_t *s)
{
	const size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
	wchar_t *r = static_cast<wchar_t *>(CoTaskMemAlloc(n));
	if (r) memcpy(r, s, n);
	return r;
}

template <typename I> class object : public I
{
public:
	virtual ~object() = default;
	ULONG STDMETHODCALLTYPE AddRef() override { return ++m_count; }
	ULONG STDMETHODCALLTYPE Release() override { const ULONG n = --m_count; if (!n) delete this; return n; }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
	{
		if (!out) return E_POINTER;
		if (iid != __uuidof(IUnknown) && iid != __uuidof(I)) { *out = nullptr; return E_NOINTERFACE; }
		*out = static_cast<I *>(this);
		AddRef();
		return S_OK;
	}
private:
	std::atomic<ULONG> m_count{ 1 };
};

// The stream: the game fills it, a clock empties it
class client;
class render : public object<IAudioRenderClient>
{
public:
	explicit render(client *c);
	~render() override;
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 frames, BYTE **data) override;
	HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames, DWORD flags) override;
private:
	client *m_client;
	std::vector<BYTE> m_data;
};

class client : public object<IAudioClient>
{
public:
	~client() override { Stop(); }

	HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME, REFERENCE_TIME, const WAVEFORMATEX *f, LPCGUID) override
	{
		if (!f) return E_POINTER;
		if (mode != AUDCLNT_SHAREMODE_SHARED) return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
		if (IsFormatSupported(mode, f, nullptr) != S_OK) return AUDCLNT_E_UNSUPPORTED_FORMAT;
		m_channels = f->nChannels;
		m_float = f->wBitsPerSample == 32;
		m_block = f->nBlockAlign;
		m_events = (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
		m_ready = true;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32 *n) override { *n = BUFFER; return m_ready ? S_OK : AUDCLNT_E_NOT_INITIALIZED; }
	HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME *t) override { *t = PERIOD; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32 *n) override { std::lock_guard<std::mutex> g(m_lock); *n = m_padding; return S_OK; }
	HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE, const WAVEFORMATEX *f, WAVEFORMATEX **closest) override
	{
		if (closest) *closest = nullptr;
		if (!f) return E_POINTER;
		if (f->nSamplesPerSec == RATE && f->nChannels >= 1 && f->nChannels <= 8 && (f->wBitsPerSample == 32 || f->wBitsPerSample == 16)) return S_OK;
		if (closest) GetMixFormat(closest);
		return closest ? S_FALSE : AUDCLNT_E_UNSUPPORTED_FORMAT;
	}
	HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX **f) override
	{
		WAVEFORMATEXTENSIBLE *x = static_cast<WAVEFORMATEXTENSIBLE *>(CoTaskMemAlloc(sizeof(*x)));
		if (!x) return E_OUTOFMEMORY;
		mix_format(*x);
		*f = &x->Format;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME *usual, REFERENCE_TIME *least) override
	{
		if (usual) *usual = PERIOD;
		if (least) *least = PERIOD;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Start() override
	{
		if (m_thread) return AUDCLNT_E_NOT_STOPPED;
		m_run = true;
		m_thread = CreateThread(nullptr, 0, [](void *p) -> DWORD { static_cast<client *>(p)->clock(); return 0; }, this, 0, nullptr);
		return m_thread ? S_OK : E_FAIL;
	}
	HRESULT STDMETHODCALLTYPE Stop() override
	{
		if (!m_thread) return S_FALSE;
		m_run = false;
		WaitForSingleObject(m_thread, 1000);
		CloseHandle(m_thread);
		m_thread = nullptr;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Reset() override { std::lock_guard<std::mutex> g(m_lock); m_padding = 0; return S_OK; }
	HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE h) override { m_event = h; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetService(REFIID iid, void **out) override
	{
		if (iid != __uuidof(IAudioRenderClient)) { *out = nullptr; return E_NOINTERFACE; }
		*out = new render(this);
		return S_OK;
	}

	UINT32 block() const { return m_block; }
	bool room(UINT32 frames) { std::lock_guard<std::mutex> g(m_lock); return m_padding + frames <= BUFFER; }
	void play(const BYTE *data, UINT32 frames) // null: silence
	{
		std::lock_guard<std::mutex> g(m_lock);
		uint32_t at = g_shared->audio.load(std::memory_order_relaxed);
		for (UINT32 i = 0; i < frames; i++, at++)
			for (int c = 0; c < 2; c++) {
				int16_t v = 0;
				if (data) {
					const BYTE *p = data + size_t(i) * m_block + size_t(std::min<int>(c, m_channels - 1)) * (m_float ? 4 : 2);
					if (m_float) { float f; memcpy(&f, p, 4); v = int16_t(std::lrint(std::clamp(f, -1.f, 1.f) * 32767.f)); }
					else memcpy(&v, p, 2);
				}
				g_shared->sound[at % spooky_video::AUDIO_FRAMES][c] = v;
			}
		g_shared->audio.store(at, std::memory_order_release);
		m_padding += frames;
	}

private:
	void clock()
	{
		LARGE_INTEGER hz, t0, t;
		QueryPerformanceFrequency(&hz);
		QueryPerformanceCounter(&t0);
		uint64_t played = 0;
		while (m_run) {
			Sleep(5);
			QueryPerformanceCounter(&t);
			const uint64_t due = uint64_t(t.QuadPart - t0.QuadPart) * RATE / uint64_t(hz.QuadPart);
			{
				std::lock_guard<std::mutex> g(m_lock);
				m_padding -= UINT32(std::min<uint64_t>(m_padding, due - played));
			}
			played = due;
			if (m_events && m_event) SetEvent(m_event);
		}
	}

	std::mutex m_lock;
	UINT32 m_padding = 0, m_block = 8;
	int m_channels = 2;
	bool m_float = true, m_events = false, m_ready = false;
	std::atomic<bool> m_run{ false };
	HANDLE m_thread = nullptr, m_event = nullptr;
};

render::render(client *c) : m_client(c) { c->AddRef(); }
render::~render() { m_client->Release(); }
HRESULT STDMETHODCALLTYPE render::GetBuffer(UINT32 frames, BYTE **data)
{
	if (!m_client->room(frames)) { *data = nullptr; return AUDCLNT_E_BUFFER_TOO_LARGE; }
	m_data.resize(size_t(std::max<UINT32>(frames, 1)) * m_client->block());
	*data = m_data.data();
	return S_OK;
}
HRESULT STDMETHODCALLTYPE render::ReleaseBuffer(UINT32 frames, DWORD flags)
{
	if (frames) m_client->play(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : m_data.data(), frames);
	return S_OK;
}

class properties : public object<IPropertyStore>
{
public:
	HRESULT STDMETHODCALLTYPE GetCount(DWORD *n) override { *n = 0; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetAt(DWORD, PROPERTYKEY *) override { return E_INVALIDARG; }
	HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY key, PROPVARIANT *v) override
	{
		static const GUID device = { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }; // the names
		static const GUID engine = { 0xf19f064d, 0x082c, 0x4e27, { 0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c } }; // the format
		memset(v, 0, sizeof(*v));
		if (key.fmtid == device) { v->vt = VT_LPWSTR; v->pwszVal = com_string(NAME); }
		else if (key.fmtid == engine) {
			auto *f = static_cast<WAVEFORMATEXTENSIBLE *>(CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
			mix_format(*f);
			v->vt = VT_BLOB;
			v->blob.cbSize = sizeof(*f);
			v->blob.pBlobData = reinterpret_cast<BYTE *>(f);
		}
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return E_ACCESSDENIED; }
	HRESULT STDMETHODCALLTYPE Commit() override { return S_OK; }
};

class device : public object<IMMDevice>, public IMMEndpoint
{
public:
	ULONG STDMETHODCALLTYPE AddRef() override { return object<IMMDevice>::AddRef(); }
	ULONG STDMETHODCALLTYPE Release() override { return object<IMMDevice>::Release(); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
	{
		if (out && iid == __uuidof(IMMEndpoint)) { *out = static_cast<IMMEndpoint *>(this); AddRef(); return S_OK; }
		return object<IMMDevice>::QueryInterface(iid, out);
	}
	HRESULT STDMETHODCALLTYPE GetDataFlow(EDataFlow *f) override { *f = eRender; return S_OK; }
	HRESULT STDMETHODCALLTYPE Activate(REFIID iid, DWORD, PROPVARIANT *, void **out) override
	{
		if (iid != __uuidof(IAudioClient)) { *out = nullptr; return E_NOINTERFACE; }
		*out = static_cast<IAudioClient *>(new client);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD, IPropertyStore **out) override { *out = new properties; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetId(LPWSTR *out) override { *out = com_string(ID); return S_OK; }
	HRESULT STDMETHODCALLTYPE GetState(DWORD *s) override { *s = DEVICE_STATE_ACTIVE; return S_OK; }
};

class collection : public object<IMMDeviceCollection>
{
public:
	explicit collection(UINT n) : m_n(n) {}
	HRESULT STDMETHODCALLTYPE GetCount(UINT *n) override { *n = m_n; return S_OK; }
	HRESULT STDMETHODCALLTYPE Item(UINT i, IMMDevice **out) override
	{
		*out = i < m_n ? static_cast<IMMDevice *>(new device) : nullptr;
		return *out ? S_OK : E_INVALIDARG;
	}
private:
	UINT m_n;
};

class enumerator : public object<IMMDeviceEnumerator>
{
public:
	HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow flow, DWORD, IMMDeviceCollection **out) override { *out = new collection(flow == eCapture ? 0 : 1); return S_OK; }
	HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow flow, ERole, IMMDevice **out) override
	{
		*out = flow == eCapture ? nullptr : static_cast<IMMDevice *>(new device);
		return *out ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	}
	HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR, IMMDevice **out) override { *out = static_cast<IMMDevice *>(new device); return S_OK; }
	HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }
};

} // namespace

// S_FALSE: not an audio object, Windows makes it
HRESULT spooky_audio_create(REFCLSID what, REFIID iid, void **out, spooky_video *shared)
{
	if (what != __uuidof(MMDeviceEnumerator)) return S_FALSE;
	g_shared = shared;
	enumerator *e = new enumerator;
	const HRESULT r = e->QueryInterface(iid, out);
	e->Release();
	return r;
}
