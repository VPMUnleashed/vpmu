// license:BSD-3-Clause

// VPMU - the sound a game's program plays, for PinMAME's (Windows). A game that runs as a program of its own (a Unity
// player, Godot, SDL2) looks for the computer's sound devices with Windows' device enumerator (MMDeviceEnumerator) and
// plays on the default one, past VPX: past its sound device, its volume and its mixer. Code of ours in that process
// calls into_ring() for the module that plays: from then on the module finds one device, ours. What it plays there is
// mixed to 44.1 kHz stereo and written into VPMU's ring (proc_sound_ring.h), which PinMAME's sound thread reads.
//
// The device is as Windows' own is, in shared mode: a stream's buffer empties as the ring is read. The ring is kept a few
// hundredths of a second full; one that ran empty is kept fuller from then on. PinMAME's sound is not quite real time
// (59.8 of its 60 pictures a second), and the game's pictures are: a stream is taken in real time, that little bit
// faster or slower than PinMAME reads, so the sound of a long clip stays with its picture. When nobody reads (PinMAME's
// sound off), the streams empty in real time and are dropped, so the game goes on. The process stands still while the
// machine is paused, and its sound with it.
//
// Only documented interfaces (mmdeviceapi.h, audioclient.h), as any program calls them; nothing of Windows' own sound
// is touched, and no other module of the process sees the device. Windows 7 and later. Header only: the hosts that use
// it are programs of their own.

#ifndef INC_PROC_SOUND_OUT
#define INC_PROC_SOUND_OUT

#ifdef _WIN32

#include "proc_sound_ring.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>
#include <propidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")

namespace vpmu_sound_out {

using log_fn = void (*)(const char *fmt, ...);
inline void no_log(const char *, ...) {}
inline log_fn g_log_line = &no_log;

constexpr uint32_t k_rate = vpmu_proc_sound::k_rate;

// ---------------------------------------------------------------------------- one stream a program plays

enum class sample_kind { f32, s16, s24, s32, u8 };

struct format {
	sample_kind kind = sample_kind::f32;
	unsigned channels = 2, rate = k_rate, frame = 8;
};

// what a program asks to play in; false: not one of ours
inline bool read_format(const WAVEFORMATEX *w, format &f)
{
	if (!w || !w->nChannels || w->nChannels > 16 || w->nSamplesPerSec < 4000 || w->nSamplesPerSec > 384000) return false;
	WORD tag = w->wFormatTag;
	if (tag == WAVE_FORMAT_EXTENSIBLE) {
		if (w->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) return false;
		// the sub-format's first two bytes are the plain format's tag
		tag = WORD(reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(w)->SubFormat.Data1);
	}
	if (tag == WAVE_FORMAT_IEEE_FLOAT && w->wBitsPerSample == 32) f.kind = sample_kind::f32;
	else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 16) f.kind = sample_kind::s16;
	else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 24) f.kind = sample_kind::s24;
	else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 32) f.kind = sample_kind::s32;
	else if (tag == WAVE_FORMAT_PCM && w->wBitsPerSample == 8) f.kind = sample_kind::u8;
	else return false;
	f.channels = w->nChannels;
	f.rate = w->nSamplesPerSec;
	f.frame = unsigned(w->nChannels) * w->wBitsPerSample / 8;
	return w->nBlockAlign == f.frame;
}

inline float sample_at(const uint8_t *p, sample_kind k)
{
	switch (k) {
	case sample_kind::f32: { float v; memcpy(&v, p, 4); return v; }
	case sample_kind::s16: { int16_t v; memcpy(&v, p, 2); return float(v) / 32768.0f; }
	case sample_kind::s24: return float(int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 24)) / 2147483648.0f;
	case sample_kind::s32: { int32_t v; memcpy(&v, p, 4); return float(v) / 2147483648.0f; }
	case sample_kind::u8: return (float(*p) - 128.0f) / 128.0f;
	}
	return 0;
}

// one frame as left and right: mono on both, the front pair of more channels with the centre and the others mixed in
inline void frame_at(const uint8_t *p, const format &f, float &l, float &r)
{
	const unsigned size = f.frame / f.channels;
	const auto ch = [&](unsigned i) { return sample_at(p + size_t(i) * size, f.kind); };
	l = ch(0);
	r = f.channels > 1 ? ch(1) : l;
	if (f.channels < 4) return;
	const float c = 0.7071f;
	if (f.channels == 4) { l += c * ch(2); r += c * ch(3); return; }        // the back pair
	l += c * ch(2);                                                         // the centre; 3 is the bass channel, left out
	r += c * ch(2);
	for (unsigned i = 4; i + 1 < f.channels; i += 2) { l += c * ch(i); r += c * ch(i + 1); }
}

// Frames at another rate: each new one from the 16 around its moment (a windowed sinc, worked out for 512 moments between
// two frames and on a line between those)
class resampler {
public:
	explicit resampler(unsigned rate) : m_step(double(rate) / double(k_rate)), m_c(size_t(k_moments + 1) * k_taps)
	{
		constexpr double pi = 3.14159265358979323846;
		const double cut = std::min(1.0, double(k_rate) / double(rate));    // nothing the new rate cannot hold
		for (int m = 0; m <= k_moments; m++) {
			float *c = m_c.data() + size_t(m) * k_taps;
			double sum = 0;
			for (int i = 0; i < k_taps; i++) {
				const double x = i - (k_taps / 2 - 1) - double(m) / k_moments, w = x / (k_taps / 2);
				const double window = std::fabs(w) < 1 ? 0.42 + 0.5 * std::cos(pi * w) + 0.08 * std::cos(2 * pi * w) : 0;
				const double v = window * (std::fabs(x) < 1e-9 ? cut : std::sin(pi * cut * x) / (pi * x));
				c[i] = float(v);
				sum += v;
			}
			for (int i = 0; i < k_taps; i++) c[i] = float(c[i] / sum);
		}
	}

	void clear() { std::fill(std::begin(m_x), std::end(m_x), 0.0f); m_pos = 1; }

	// the next frame, added to lr; take(l, r) gives the stream's next one, false when it has none
	template <class Take> bool add(float *lr, double pace, float gain, Take &&take)
	{
		while (m_pos >= 1.0) {
			float l, r;
			if (!take(l, r)) return false;
			// kept twice, so the last 16 always lie in a row
			m_x[2 * m_at] = m_x[2 * (m_at + k_taps)] = l;
			m_x[2 * m_at + 1] = m_x[2 * (m_at + k_taps) + 1] = r;
			m_at = (m_at + 1) % k_taps;
			m_pos -= 1.0;
		}
		const double at = m_pos * k_moments;
		const int m = int(at);
		const float t = float(at - m), *c = m_c.data() + size_t(m) * k_taps, *d = c + k_taps, *x = m_x + 2 * m_at;
		float l = 0, r = 0;
		for (int i = 0; i < k_taps; i++) {
			const float k = c[i] + t * (d[i] - c[i]);
			l += k * x[2 * i];
			r += k * x[2 * i + 1];
		}
		lr[0] += gain * l;
		lr[1] += gain * r;
		m_pos += m_step * pace;
		return true;
	}

private:
	static constexpr int k_taps = 16, k_moments = 512;
	const double m_step;
	std::vector<float> m_c;
	float m_x[4 * k_taps] = {};
	int m_at = 0;
	double m_pos = 1;
};

// What a program plays: the device takes it while it runs, and sets its event each time it took some
struct source {
	virtual ~source() = default;
	// n frames more of it into the mix, taken this much faster than they are played (1: as fast); the frames that were there
	virtual unsigned add(float *lr, unsigned n, double pace) = 0;
	std::atomic<bool> running { false };

	bool has_event() const { std::lock_guard<std::mutex> l(m_event_mu); return m_event != nullptr; }
	void event(HANDLE e) { std::lock_guard<std::mutex> l(m_event_mu); m_event = e; }
	// under the lock, so that never after event(nullptr): the program may close its event then
	void signal() const { std::lock_guard<std::mutex> l(m_event_mu); if (m_event) SetEvent(m_event); }

private:
	mutable std::mutex m_event_mu;
	HANDLE m_event = nullptr;
};

// A stream's buffer: a first-in-first-out of its own frames, read as 44.1 kHz stereo
class stream final : public source {
public:
	stream(const format &f, unsigned frames) : m_f(f), m_size(frames), m_data(size_t(frames) * f.frame), m_new(f.rate) {}

	const format &form() const { return m_f; }
	unsigned size() const { return m_size; }
	unsigned padding() const { std::lock_guard<std::mutex> l(m_mu); return m_fill; }
	uint64_t played() const { std::lock_guard<std::mutex> l(m_mu); return m_played; }

	void put(const uint8_t *p, unsigned n, bool silent)
	{
		std::lock_guard<std::mutex> l(m_mu);
		n = std::min(n, m_size - m_fill);
		for (unsigned done = 0; done < n;) {
			const unsigned at = (m_at + m_fill) % m_size, k = std::min(n - done, m_size - at);
			uint8_t *to = m_data.data() + size_t(at) * m_f.frame;
			if (silent) memset(to, m_f.kind == sample_kind::u8 ? 128 : 0, size_t(k) * m_f.frame);
			else memcpy(to, p + size_t(done) * m_f.frame, size_t(k) * m_f.frame);
			m_fill += k;
			done += k;
		}
	}

	void clear()
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_fill = 0;
		m_at = 0;
		m_played = 0;
		m_new.clear();
	}

	// what it has not written yet is silence
	unsigned add(float *lr, unsigned n, double pace) override
	{
		std::lock_guard<std::mutex> l(m_mu);
		for (unsigned i = 0; i < n; i++)
			if (!m_new.add(lr + 2 * size_t(i), pace, 1.0f, [this](float &a, float &b) { return m_fill && (take(a, b), true); })) return i;
		return n;
	}

private:
	void take(float &a, float &b)
	{
		frame_at(m_data.data() + size_t(m_at) * m_f.frame, m_f, a, b);
		m_at = (m_at + 1) % m_size;
		m_fill--;
		m_played++;
	}

	mutable std::mutex m_mu;
	const format m_f;
	const unsigned m_size;
	std::vector<uint8_t> m_data;
	unsigned m_at = 0, m_fill = 0;
	uint64_t m_played = 0;
	resampler m_new;
};

// ---------------------------------------------------------------------------- the device: the streams into the ring

class device {
public:
	static device &get() { static device *d = new device; return *d; }   // for the process's life

	bool open(const std::string &name)
	{
		std::lock_guard<std::mutex> l(m_mu);
		if (m_ring.is_open()) return true;
		if (m_ring.open(name) && m_ring.claim()) return true;
		m_ring.close();   // another process writes it: not open for a later call either
		return false;
	}

	void add(const std::shared_ptr<source> &c)
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_clients.push_back(c);
		if (!m_thread.joinable()) m_thread = std::thread([this] { run(); });
	}

	void remove(const std::shared_ptr<source> &c)
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_clients.erase(std::remove(m_clients.begin(), m_clients.end(), c), m_clients.end());
	}

	// for all that plays, 0 to 1
	void level(float v) { m_level = v; }

	// frames in the ring, not played yet
	unsigned queued() const { return unsigned(m_ring.queued()); }

private:
	static double now()
	{
		LARGE_INTEGER c, f;
		QueryPerformanceCounter(&c);
		QueryPerformanceFrequency(&f);
		return double(c.QuadPart) / double(f.QuadPart);
	}

	void run()
	{
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
		// a timer to the millisecond where Windows has one (10, version 1803 and later), else its usual one at 1 ms
		HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
		if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
		constexpr unsigned most = 4096;
		// taken in small steps, each with its event, as a sound card does: a program may write one period an event and no
		// more (SDL2), and PinMAME reads the ring a picture's worth at once
		constexpr unsigned step = 256;
		std::vector<float> mix(most * 2);
		std::vector<int16_t> out(most * 2);
		uint64_t read_seen = m_ring.read_count();
		double read_at = now(), dropped_at = now(), told_at = now();
		bool gone = true, filling = true;
		unsigned depth = 1536;     // about 35 ms: PinMAME reads a picture's worth (735) at a time
		uint64_t dry = 0, sent = 0;
		float peak = 0;
		double ticked = now(), owed = 0, slow = 0;     // real time less what was taken, seconds, and its mean
		for (;;) {
			LARGE_INTEGER due;
			due.QuadPart = -30000;     // 3 ms
			SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
			WaitForSingleObject(timer, 20);
			std::vector<std::shared_ptr<source>> clients;
			{
				std::lock_guard<std::mutex> l(m_mu);
				for (const auto &c : m_clients) if (c->running) clients.push_back(c);
			}
			const double t = now(), passed = t - ticked;
			ticked = t;
			const uint64_t r = m_ring.read_count();
			if (r != read_seen) {
				read_seen = r;
				read_at = t;
				if (gone) g_log_line("[sound] PinMAME reads the game's sound");
				gone = false;
			} else if (!m_ring.queued()) {
				read_at = t;           // nothing there to read
			} else if (!gone && t - read_at > 0.25) {
				gone = true;
				dropped_at = t;
				g_log_line("[sound] PinMAME does not read the game's sound: dropped, in real time");
			}
			if (clients.empty()) { dropped_at = t; filling = true; continue; }
			unsigned want;
			if (gone) {
				// a first reader finds a full ring; the rest goes as time does
				const uint64_t q = m_ring.queued();
				if (filling && q < depth) {
					want = std::min(depth - unsigned(q), step);
					dropped_at = t;
				} else {
					filling = false;
					want = unsigned(std::min(double(most), (t - dropped_at) * k_rate));
					dropped_at += double(want) / k_rate;
					if (t - dropped_at > 0.2) dropped_at = t;
				}
			} else {
				const uint64_t q = m_ring.queued();
				if (!q && !filling) { dry++; if (depth < 4096) depth += 256; }
				want = q < depth ? std::min(depth - unsigned(q), q < step ? 2 * step : step) : 0;
				if (q >= depth) filling = false;
			}
			want = std::min(want, most);
			// taken as fast as time goes, whatever PinMAME reads: at most 0.6 % faster or slower, which nobody hears; after a
			// stall there is nothing to make good, for what starts from then on is in time
			if (filling || gone || std::fabs(owed) > 0.15) owed = slow = 0;
			else owed += passed;
			slow += (owed - slow) * std::min(1.0, passed / 2.0);
			const double pace = 1.0 + std::clamp(slow * 0.2, -0.006, 0.006);
			owed -= want * pace / k_rate;
			if (want) {
				std::fill(mix.begin(), mix.begin() + size_t(want) * 2, 0.0f);
				for (const auto &c : clients) c->add(mix.data(), want, pace);
				const float level = m_level;
				for (size_t i = 0; i < size_t(want) * 2; i++) {
					const float v = level * mix[i];
					peak = std::max(peak, std::fabs(v));   // over 1: what is cut
					out[i] = int16_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
				}
				if (!gone || m_ring.queued() < depth) sent += m_ring.write(out.data(), want);
				for (const auto &c : clients) c->signal();
			}
			if (t - told_at >= 10.0) {
				told_at = t;
				g_log_line("[sound] %.1f s sent, the loudest sample of the last 10 s %.3f, the ring empty %llu times, kept at %.0f ms, taken at %.4f", double(sent) / k_rate, peak,
					(unsigned long long)dry, 1000.0 * depth / k_rate, pace);
				peak = 0;
			}
		}
	}

	mutable std::mutex m_mu;
	vpmu_proc_sound::ring m_ring;
	std::vector<std::shared_ptr<source>> m_clients;
	std::thread m_thread;
	std::atomic<float> m_level { 1.0f };
};

// ---------------------------------------------------------------------------- Windows' interfaces to it

constexpr wchar_t k_device_id[] = L"{0.0.0.00000000}.{8f1a4c52-6d3b-4f0e-9b7c-2e5d10a3f7b6}";
constexpr wchar_t k_device_name[] = L"Speakers (PinMAME)";

template <class T> inline IID iid_of() { return __uuidof(T); }

template <class First, class... More>
class object : public First, public More... {
public:
	virtual ~object() = default;
	ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG n = --m_refs;
		if (!n) delete this;
		return n;
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if (!out) return E_POINTER;
		*out = nullptr;
		if (id == __uuidof(IUnknown) || id == iid_of<First>()) *out = static_cast<First *>(this);
		else (void)std::initializer_list<int> { (!*out && id == iid_of<More>() ? (*out = static_cast<More *>(this), 0) : 0)... };
		if (!*out && !other(id, out)) return E_NOINTERFACE;
		AddRef();
		return S_OK;
	}

protected:
	virtual bool other(REFIID, void **) { return false; }

private:
	std::atomic<ULONG> m_refs { 1 };
};

inline std::string id_text(REFIID id)
{
	wchar_t w[48] = L"";
	StringFromGUID2(id, w, 48);
	char s[48] = "";
	for (int i = 0; i < 47 && w[i]; i++) s[i] = char(w[i]);
	return s;
}

inline WAVEFORMATEX *mix_format()
{
	auto *w = static_cast<WAVEFORMATEXTENSIBLE *>(CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
	if (!w) return nullptr;
	memset(w, 0, sizeof *w);
	w->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	w->Format.nChannels = 2;
	w->Format.nSamplesPerSec = k_rate;
	w->Format.wBitsPerSample = 32;
	w->Format.nBlockAlign = 8;
	w->Format.nAvgBytesPerSec = k_rate * 8;
	w->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	w->Samples.wValidBitsPerSample = 32;
	w->dwChannelMask = 3;      // front left, front right
	w->SubFormat = { WAVE_FORMAT_IEEE_FLOAT, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
	return &w->Format;
}

class render_client final : public object<IAudioRenderClient> {
public:
	explicit render_client(std::shared_ptr<stream> c) : m_c(std::move(c)), m_room(size_t(m_c->size()) * m_c->form().frame) {}
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 frames, BYTE **data) override
	{
		if (!data) return E_POINTER;
		*data = nullptr;
		if (m_out) return AUDCLNT_E_OUT_OF_ORDER;
		if (frames > m_c->size() - m_c->padding()) return AUDCLNT_E_BUFFER_TOO_LARGE;
		if (!frames) return S_OK;
		m_out = frames;
		*data = m_room.data();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames, DWORD flags) override
	{
		if (!frames) { m_out = 0; return S_OK; }
		if (!m_out) return AUDCLNT_E_OUT_OF_ORDER;
		if (frames > m_out) return AUDCLNT_E_INVALID_SIZE;
		m_c->put(m_room.data(), frames, (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
		m_out = 0;
		return S_OK;
	}

private:
	std::shared_ptr<stream> m_c;
	std::vector<BYTE> m_room;
	UINT32 m_out = 0;
};

class audio_clock final : public object<IAudioClock> {
public:
	explicit audio_clock(std::shared_ptr<stream> c) : m_c(std::move(c)) {}
	HRESULT STDMETHODCALLTYPE GetFrequency(UINT64 *f) override
	{
		if (!f) return E_POINTER;
		*f = m_c->form().rate;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetPosition(UINT64 *pos, UINT64 *at) override
	{
		if (!pos) return E_POINTER;
		// what left the stream less what still waits in the ring
		const uint64_t p = m_c->played(), q = uint64_t(device::get().queued()) * m_c->form().rate / k_rate;
		*pos = p > q ? p - q : 0;
		if (at) {
			LARGE_INTEGER c, f;
			QueryPerformanceCounter(&c);
			QueryPerformanceFrequency(&f);
			*at = UINT64(double(c.QuadPart) * 1e7 / double(f.QuadPart));
		}
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *c) override
	{
		if (!c) return E_POINTER;
		*c = AUDIOCLOCK_CHARACTERISTIC_FIXED_FREQ;
		return S_OK;
	}

private:
	std::shared_ptr<stream> m_c;
};

class audio_client final : public object<IAudioClient> {
public:
	~audio_client() override { if (m_c) { m_c->running = false; m_c->event(nullptr); device::get().remove(m_c); } }

	HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME length, REFERENCE_TIME, const WAVEFORMATEX *w, LPCGUID) override
	{
		if (m_c) return AUDCLNT_E_ALREADY_INITIALIZED;
		if (!w) return E_POINTER;
		if (mode != AUDCLNT_SHAREMODE_SHARED) return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
		format f;
		if (!read_format(w, f)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
		m_events = (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
		// as Windows' shared mode: at least two periods and a little, at most two seconds
		const double secs = std::clamp(double(length) / 1e7, 0.022, 2.0);
		m_c = std::make_shared<stream>(f, unsigned(std::ceil(secs * f.rate)));
		device::get().add(m_c);
		g_log_line("[sound] the game's stream: %u Hz, %u channels, %u bits, a buffer of %.0f ms%s", f.rate, f.channels, f.frame / f.channels * 8,
			1000.0 * m_c->size() / f.rate, m_events ? ", with its event" : "");
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32 *n) override
	{
		if (!n) return E_POINTER;
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		*n = m_c->size();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME *t) override
	{
		if (!t) return E_POINTER;
		*t = REFERENCE_TIME(double(device::get().queued()) * 1e7 / k_rate);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32 *n) override
	{
		if (!n) return E_POINTER;
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		*n = m_c->padding();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE mode, const WAVEFORMATEX *w, WAVEFORMATEX **closest) override
	{
		if (closest) *closest = nullptr;
		if (!w) return E_POINTER;
		if (mode != AUDCLNT_SHAREMODE_SHARED) return AUDCLNT_E_UNSUPPORTED_FORMAT;
		format f;
		if (read_format(w, f)) return S_OK;
		if (!closest) return AUDCLNT_E_UNSUPPORTED_FORMAT;
		*closest = mix_format();
		return *closest ? S_FALSE : E_OUTOFMEMORY;
	}
	HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX **w) override
	{
		if (!w) return E_POINTER;
		*w = mix_format();
		return *w ? S_OK : E_OUTOFMEMORY;
	}
	HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME *usual, REFERENCE_TIME *least) override
	{
		if (!usual && !least) return E_POINTER;
		if (usual) *usual = 100000;
		if (least) *least = 100000;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Start() override
	{
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		if (m_events && !m_c->has_event()) return AUDCLNT_E_EVENTHANDLE_NOT_SET;
		if (m_c->running.exchange(true)) return AUDCLNT_E_NOT_STOPPED;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Stop() override
	{
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		return m_c->running.exchange(false) ? S_OK : S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE Reset() override
	{
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		if (m_c->running) return AUDCLNT_E_NOT_STOPPED;
		m_c->clear();
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE e) override
	{
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		if (!m_events) return AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED;
		if (!e) return E_INVALIDARG;
		m_c->event(e);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetService(REFIID id, void **out) override
	{
		if (!out) return E_POINTER;
		*out = nullptr;
		if (!m_c) return AUDCLNT_E_NOT_INITIALIZED;
		if (id == __uuidof(IAudioRenderClient)) *out = static_cast<IAudioRenderClient *>(new render_client(m_c));
		else if (id == __uuidof(IAudioClock)) *out = static_cast<IAudioClock *>(new audio_clock(m_c));
		if (*out) return S_OK;
		g_log_line("[sound] a service we do not have: %s", id_text(id).c_str());
		return E_NOINTERFACE;
	}

private:
	std::shared_ptr<stream> m_c;
	bool m_events = false;
};

class property_store final : public object<IPropertyStore> {
public:
	HRESULT STDMETHODCALLTYPE GetCount(DWORD *n) override { if (!n) return E_POINTER; *n = 0; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetAt(DWORD, PROPERTYKEY *) override { return E_INVALIDARG; }
	HRESULT STDMETHODCALLTYPE GetValue(REFPROPERTYKEY key, PROPVARIANT *v) override
	{
		if (!v) return E_POINTER;
		memset(v, 0, sizeof *v);
		// the device's names (functiondiscoverykeys_devpkey.h): its friendly name (14), its description (2)
		static const GUID names = { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } };
		if (key.fmtid == names && (key.pid == 14 || key.pid == 2)) {
			auto *s = static_cast<wchar_t *>(CoTaskMemAlloc(sizeof k_device_name));
			if (!s) return E_OUTOFMEMORY;
			memcpy(s, k_device_name, sizeof k_device_name);
			v->vt = VT_LPWSTR;
			v->pwszVal = s;
		}
		return S_OK;       // any other: empty, as Windows answers a value a device does not have
	}
	HRESULT STDMETHODCALLTYPE SetValue(REFPROPERTYKEY, REFPROPVARIANT) override { return E_ACCESSDENIED; }
	HRESULT STDMETHODCALLTYPE Commit() override { return S_OK; }
};

class endpoint final : public object<IMMDevice, IMMEndpoint> {
public:
	HRESULT STDMETHODCALLTYPE Activate(REFIID id, DWORD, PROPVARIANT *, void **out) override
	{
		if (!out) return E_POINTER;
		*out = nullptr;
		if (id == __uuidof(IAudioClient)) { *out = static_cast<IAudioClient *>(new audio_client); return S_OK; }
		g_log_line("[sound] an interface our device does not have: %s", id_text(id).c_str());
		return E_NOINTERFACE;
	}
	HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD, IPropertyStore **out) override
	{
		if (!out) return E_POINTER;
		*out = new property_store;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetId(LPWSTR *out) override
	{
		if (!out) return E_POINTER;
		*out = static_cast<LPWSTR>(CoTaskMemAlloc(sizeof k_device_id));
		if (!*out) return E_OUTOFMEMORY;
		memcpy(*out, k_device_id, sizeof k_device_id);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetState(DWORD *s) override { if (!s) return E_POINTER; *s = DEVICE_STATE_ACTIVE; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetDataFlow(EDataFlow *f) override { if (!f) return E_POINTER; *f = eRender; return S_OK; }
};

class collection final : public object<IMMDeviceCollection> {
public:
	explicit collection(UINT n) : m_n(n) {}
	HRESULT STDMETHODCALLTYPE GetCount(UINT *n) override { if (!n) return E_POINTER; *n = m_n; return S_OK; }
	HRESULT STDMETHODCALLTYPE Item(UINT i, IMMDevice **out) override
	{
		if (!out) return E_POINTER;
		*out = nullptr;
		if (i >= m_n) return E_INVALIDARG;
		*out = static_cast<IMMDevice *>(new endpoint);
		return S_OK;
	}

private:
	const UINT m_n;
};

class enumerator final : public object<IMMDeviceEnumerator> {
public:
	HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow flow, DWORD state, IMMDeviceCollection **out) override
	{
		if (!out) return E_POINTER;
		*out = new collection(flow != eCapture && (state & DEVICE_STATE_ACTIVE) ? 1 : 0);    // no microphone, as on the cabinet
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow flow, ERole, IMMDevice **out) override
	{
		if (!out) return E_POINTER;
		*out = nullptr;
		if (flow == eCapture) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
		*out = static_cast<IMMDevice *>(new endpoint);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR id, IMMDevice **out) override
	{
		if (!out || !id) return E_POINTER;
		*out = nullptr;
		if (wcscmp(id, k_device_id) != 0) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
		*out = static_cast<IMMDevice *>(new endpoint);
		return S_OK;
	}
	// the one device stays: there is never anything to tell
	HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient *) override { return S_OK; }
};

// ---------------------------------------------------------------------------- into a module

inline HRESULT WINAPI our_CoCreateInstance(REFCLSID cls, LPUNKNOWN outer, DWORD ctx, REFIID id, LPVOID *out)
{
	if (cls != __uuidof(MMDeviceEnumerator)) return CoCreateInstance(cls, outer, ctx, id, out);
	if (!out) return E_POINTER;
	*out = nullptr;
	if (outer) return CLASS_E_NOAGGREGATION;
	auto *e = new enumerator;
	const HRESULT r = e->QueryInterface(id, out);
	e->Release();
	return r;
}

// The module's import of CoCreateInstance, pointed at ours. False when it does not import it
inline bool hook_import(HMODULE mod, const char *name, void *ours)
{
	auto *base = reinterpret_cast<BYTE *>(mod);
	auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
	const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!dir.VirtualAddress) return false;
	bool hit = false;
	for (auto *imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); imp->Name; ++imp) {
		if (!imp->OriginalFirstThunk) continue;
		auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->OriginalFirstThunk);
		auto *addrs = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
		for (; names->u1.AddressOfData; ++names, ++addrs) {
			if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
			auto *ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
			if (strcmp(reinterpret_cast<const char *>(ibn->Name), name) != 0) continue;
			DWORD old;
			VirtualProtect(&addrs->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
			addrs->u1.Function = reinterpret_cast<ULONG_PTR>(ours);
			VirtualProtect(&addrs->u1.Function, sizeof(void *), old, &old);
			hit = true;
		}
	}
	return hit;
}

// The module's sound into VPMU's ring of this name. False, with the module as it was, when it cannot be: it plays on this
// computer's sound out then. To be called before the module looks for its device
inline bool into_ring(HMODULE mod, const std::string &ring, log_fn log)
{
	if (log) g_log_line = log;
	if (!mod || ring.empty()) return false;
	if (!device::get().open(ring)) { g_log_line("[sound] VPMU's sound ring %s is not there: this computer's sound out", ring.c_str()); return false; }
	if (!hook_import(mod, "CoCreateInstance", reinterpret_cast<void *>(&our_CoCreateInstance))) {
		g_log_line("[sound] the program does not look for its sound device as we know it: this computer's sound out");
		return false;
	}
	g_log_line("[sound] the game's sound goes into PinMAME's (%s)", ring.c_str());
	return true;
}

} // namespace vpmu_sound_out

#endif // _WIN32
#endif
