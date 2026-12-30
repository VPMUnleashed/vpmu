// license:BSD-3-Clause

// VPMU - the sound a game's program plays through DirectSound, for PinMAME's (Windows): the older programs' way, SDL
// 1.2's (pygame) and the maker's PinMAME's (Bride of Pinbot 2.0's original game). As proc_sound_out.h, whose device it
// plays on: the program gets a DirectSound of ours, whose buffers the device reads as they loop.
//
// What those programs use is here: a primary buffer that only takes a format and a volume, and secondary buffers, looped
// or played once, locked and written ahead of the play position. No 3D, no effects, no capture.

#ifndef INC_PROC_SOUND_DSOUND
#define INC_PROC_SOUND_DSOUND

#ifdef _WIN32

#include "proc_sound_out.h"

#include <mmsystem.h>
#include <dsound.h>

namespace vpmu_sound_out {

// dsound.h gives its interfaces' ids only as symbols of dxguid.lib
template <> inline IID iid_of<IDirectSound>() { return { 0x279afa83, 0x4981, 0x11ce, { 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60 } }; }
template <> inline IID iid_of<IDirectSoundBuffer>() { return { 0x279afa85, 0x4981, 0x11ce, { 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60 } }; }

// A buffer's bytes, read in a circle
class loop final : public source {
public:
	loop(const format &f, unsigned bytes) : m_f(f), m_frames(std::max(bytes / f.frame, 1u)), m_data(size_t(m_frames) * f.frame), m_new(f.rate)
	{
		memset(m_data.data(), f.kind == sample_kind::u8 ? 128 : 0, m_data.size());
	}

	const format &form() const { return m_f; }
	unsigned bytes() const { return m_frames * m_f.frame; }
	uint8_t *data() { return m_data.data(); }
	std::mutex &lock() { return m_mu; }

	void play(bool looped)
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_looped = looped;
		running = true;
	}
	bool looped() const { return m_looped; }
	void seek(unsigned byte)
	{
		std::lock_guard<std::mutex> l(m_mu);
		m_at = byte / m_f.frame % m_frames;
	}
	unsigned position() const { std::lock_guard<std::mutex> l(m_mu); return m_at * m_f.frame; }
	void gain(float g) { m_gain = g; }

	unsigned add(float *lr, unsigned n, double pace) override
	{
		std::lock_guard<std::mutex> l(m_mu);
		const float g = m_gain;
		for (unsigned i = 0; i < n; i++)
			if (!m_new.add(lr + 2 * size_t(i), pace, g, [this](float &a, float &b) { return next(a, b); })) return i;
		return n;
	}

private:
	bool next(float &a, float &b)
	{
		if (!running) return false;
		frame_at(m_data.data() + size_t(m_at) * m_f.frame, m_f, a, b);
		if (++m_at == m_frames) {
			m_at = 0;
			if (!m_looped) running = false;
		}
		return true;
	}

	mutable std::mutex m_mu;
	const format m_f;
	const unsigned m_frames;
	std::vector<uint8_t> m_data;
	unsigned m_at = 0;                  // the play position, in frames
	resampler m_new;
	std::atomic<bool> m_looped { false };
	std::atomic<float> m_gain { 1.0f };
};

class ds_buffer final : public object<IDirectSoundBuffer> {
public:
	// the primary one: only its format and its volume, which is for all buffers
	explicit ds_buffer(DWORD flags) : m_flags(flags) { m_w = { WAVE_FORMAT_PCM, 2, k_rate, k_rate * 4, 4, 16, 0 }; }
	ds_buffer(DWORD flags, const format &f, const WAVEFORMATEX &w, unsigned bytes) : m_flags(flags), m_w(w), m_loop(std::make_shared<loop>(f, bytes))
	{
		m_w.cbSize = 0;
		device::get().add(m_loop);
	}
	~ds_buffer() override { if (m_loop) { m_loop->running = false; device::get().remove(m_loop); } }

	HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS c) override
	{
		if (!c) return DSERR_INVALIDPARAM;
		c->dwFlags = m_flags;
		c->dwBufferBytes = m_loop ? m_loop->bytes() : 0;
		c->dwUnlockTransferRate = 0;
		c->dwPlayCpuOverhead = 0;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD play, LPDWORD write) override
	{
		const DWORD at = m_loop ? m_loop->position() : 0;
		if (play) *play = at;
		// what may be written: from 10 ms ahead, as the device takes a few hundred frames at a time
		if (write) *write = m_loop ? (at + m_loop->form().rate / 100 * m_loop->form().frame) % m_loop->bytes() : 0;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX w, DWORD size, LPDWORD written) override
	{
		const DWORD n = std::min<DWORD>(size, sizeof m_w);
		if (w) memcpy(w, &m_w, n);
		if (written) *written = w ? n : DWORD(sizeof m_w);
		return w || written ? DS_OK : DSERR_INVALIDPARAM;
	}
	HRESULT STDMETHODCALLTYPE GetVolume(LPLONG v) override { if (!v) return DSERR_INVALIDPARAM; *v = m_volume; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetPan(LPLONG v) override { if (!v) return DSERR_INVALIDPARAM; *v = 0; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD v) override { if (!v) return DSERR_INVALIDPARAM; *v = m_w.nSamplesPerSec; return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD s) override
	{
		if (!s) return DSERR_INVALIDPARAM;
		const bool on = m_loop ? m_loop->running.load() : m_on;
		*s = on ? DSBSTATUS_PLAYING | (!m_loop || m_loop->looped() ? DSBSTATUS_LOOPING : 0) : 0;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
	HRESULT STDMETHODCALLTYPE Lock(DWORD at, DWORD n, LPVOID *p1, LPDWORD n1, LPVOID *p2, LPDWORD n2, DWORD flags) override
	{
		if (!p1 || !n1) return DSERR_INVALIDPARAM;
		*p1 = nullptr;
		*n1 = 0;
		if (p2) *p2 = nullptr;
		if (n2) *n2 = 0;
		if (!m_loop) return DSERR_PRIOLEVELNEEDED;
		const DWORD size = m_loop->bytes();
		if (flags & DSBLOCK_FROMWRITECURSOR) GetCurrentPosition(nullptr, &at);
		if (flags & DSBLOCK_ENTIREBUFFER) n = size;
		if (at >= size || n > size) return DSERR_INVALIDPARAM;
		*p1 = m_loop->data() + at;
		*n1 = std::min(n, size - at);
		if (n > *n1 && p2 && n2) {
			*p2 = m_loop->data();
			*n2 = n - *n1;
		}
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE Play(DWORD, DWORD, DWORD flags) override
	{
		m_on = true;
		if (m_loop) m_loop->play((flags & DSBPLAY_LOOPING) != 0);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD at) override
	{
		if (!m_loop) return DSERR_INVALIDCALL;
		if (at >= m_loop->bytes()) return DSERR_INVALIDPARAM;
		m_loop->seek(at);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX w) override { if (!w) return DSERR_INVALIDPARAM; if (!m_loop) { m_w = *w; m_w.cbSize = 0; } return DS_OK; }
	HRESULT STDMETHODCALLTYPE SetVolume(LONG v) override
	{
		if (v > DSBVOLUME_MAX || v < DSBVOLUME_MIN) return DSERR_INVALIDPARAM;
		m_volume = v;
		if (m_loop) m_loop->gain(v <= DSBVOLUME_MIN ? 0.0f : std::pow(10.0f, float(v) / 2000.0f));
		else device::get().level(v <= DSBVOLUME_MIN ? 0.0f : std::pow(10.0f, float(v) / 2000.0f));
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE SetPan(LONG) override { return DSERR_CONTROLUNAVAIL; }
	HRESULT STDMETHODCALLTYPE SetFrequency(DWORD) override { return DSERR_CONTROLUNAVAIL; }
	HRESULT STDMETHODCALLTYPE Stop() override { m_on = false; if (m_loop) m_loop->running = false; return DS_OK; }
	HRESULT STDMETHODCALLTYPE Unlock(LPVOID, DWORD, LPVOID, DWORD) override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE Restore() override { return DS_OK; }

private:
	const DWORD m_flags;
	WAVEFORMATEX m_w = {};
	std::shared_ptr<loop> m_loop;
	std::atomic<LONG> m_volume { 0 };
	std::atomic<bool> m_on { false };
};

class ds_device final : public object<IDirectSound> {
public:
	HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER *out, LPUNKNOWN outer) override
	{
		if (!d || !out) return DSERR_INVALIDPARAM;
		*out = nullptr;
		if (outer) return DSERR_NOAGGREGATION;
		if (d->dwFlags & DSBCAPS_PRIMARYBUFFER) { *out = new ds_buffer(d->dwFlags); return DS_OK; }
		format f;
		if (!d->lpwfxFormat || !read_format(d->lpwfxFormat, f)) return DSERR_BADFORMAT;
		if (d->dwBufferBytes < f.frame || d->dwBufferBytes > DSBSIZE_MAX) return DSERR_INVALIDPARAM;
		*out = new ds_buffer(d->dwFlags, f, *d->lpwfxFormat, d->dwBufferBytes);
		g_log_line("[sound] the game's DirectSound buffer: %u Hz, %u channels, %u bits, %.0f ms", f.rate, f.channels, f.frame / f.channels * 8,
			1000.0 * double(d->dwBufferBytes / f.frame) / f.rate);
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS c) override
	{
		if (!c || c->dwSize < sizeof(DSCAPS)) return DSERR_INVALIDPARAM;
		const DWORD size = c->dwSize;
		memset(c, 0, sizeof(DSCAPS));
		c->dwSize = size;
		c->dwFlags = DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY16BIT | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY16BIT | DSCAPS_CONTINUOUSRATE | DSCAPS_CERTIFIED;
		c->dwMinSecondarySampleRate = 4000;
		c->dwMaxSecondarySampleRate = 200000;
		c->dwPrimaryBuffers = 1;
		return DS_OK;
	}
	HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER, LPDIRECTSOUNDBUFFER *out) override { if (out) *out = nullptr; return DSERR_UNSUPPORTED; }
	HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE Compact() override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD c) override { if (!c) return DSERR_INVALIDPARAM; *c = DSSPEAKER_STEREO; return DS_OK; }
	HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { return DS_OK; }
	HRESULT STDMETHODCALLTYPE Initialize(LPCGUID) override { return DS_OK; }
};

inline HRESULT WINAPI our_DirectSoundCreate(LPCGUID, LPDIRECTSOUND *out, LPUNKNOWN outer)
{
	if (!out) return DSERR_INVALIDPARAM;
	*out = nullptr;
	if (outer) return DSERR_NOAGGREGATION;
	*out = new ds_device;
	return DS_OK;
}

// SDL 1.2 looks DirectSoundCreate up by its name
inline FARPROC WINAPI our_GetProcAddress(HMODULE mod, LPCSTR name)
{
	if (reinterpret_cast<ULONG_PTR>(name) > 0xffff && !strcmp(name, "DirectSoundCreate")) return reinterpret_cast<FARPROC>(&our_DirectSoundCreate);
	return GetProcAddress(mod, name);
}

// The module's DirectSound into VPMU's ring of this name, as into_ring (proc_sound_out.h) does the newer way
inline bool dsound_into_ring(HMODULE mod, const std::string &ring, log_fn log)
{
	if (log) g_log_line = log;
	if (!mod || ring.empty()) return false;
	if (!device::get().open(ring)) { g_log_line("[sound] VPMU's sound ring %s is not there: this computer's sound out", ring.c_str()); return false; }
	const bool imported = hook_import(mod, "DirectSoundCreate", reinterpret_cast<void *>(&our_DirectSoundCreate));
	if (!imported && !hook_import(mod, "GetProcAddress", reinterpret_cast<void *>(&our_GetProcAddress))) {
		g_log_line("[sound] the program does not look for DirectSound as we know it: this computer's sound out");
		return false;
	}
	g_log_line("[sound] the game's DirectSound goes into PinMAME's (%s)", ring.c_str());
	return true;
}

} // namespace vpmu_sound_out

#endif // _WIN32
#endif
