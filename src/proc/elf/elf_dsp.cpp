// license:BSD-3-Clause

// VPMU's ELF host - the sound device. The image's SDL2 has OSS's driver (SDL_AUDIODRIVER=dsp), which opens
// /dev/dsp, sets it up with OSS's ioctls and writes its mix there, a fragment at a time, each write waiting while
// the device's buffers are full. Here /dev/dsp is this computer's sound out (waveOut, the default device): its
// format, channels and rate as the game sets them, its writes queued in a few blocks of the fragment's size, a
// write waiting for the oldest block to finish when they are all queued, as the device paces the game's mixer on
// the cabinet. The game's volume (amixer's PCM percent, elf_stdio.cpp) scales the samples. VPMU_ELF_MUTE=1: no
// sound out (the writes keep their pace); every 10 s of sound the log has its loudest sample.
//
// When VPMU plays the game's sound (VPMU_PROC_SOUND names its ring, proc_sound_ring.h) and the game sets 44.1 kHz
// stereo 16-bit, the writes go into the ring instead, for PinMAME's sound: a write waits while the ring holds a
// fragment and 1024 frames more, as OSS's would while its fragments are full. When VPMU stops reading (no sound in
// PinMAME), the writes take their samples' time and are dropped, as with no sound out.

#include "elf_host.h"
#include "../proc_sound_ring.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

namespace elf_host {

extern std::atomic<int> g_master_volume;

namespace {

// OSS (linux/soundcard.h)
constexpr int k_afmt_u8 = 0x08, k_afmt_s16_le = 0x10;
constexpr uint64_t k_reset = 0x00005000, k_sync = 0x00005001, k_speed = 0xc0045002, k_stereo = 0xc0045003,
	k_getblksize = 0xc0045004, k_setfmt = 0xc0045005, k_channels = 0xc0045006, k_post = 0x00005008,
	k_subdivide = 0xc0045009, k_setfragment = 0xc004500a, k_getfmts = 0x8004500b, k_getospace = 0x8010500c,
	k_nonblock = 0x0000500e, k_getcaps = 0x8004500f, k_gettrigger = 0x80045010, k_settrigger = 0x40045010,
	k_getodelay = 0x80045017, k_getversion = 0x80044d76;
constexpr int k_cap_trigger = 0x1000, k_cap_batch = 0x200;
constexpr int k_blocks = 3;

struct block {
	WAVEHDR hdr = {};
	std::vector<uint8_t> data;
	bool queued = false;
};

} // namespace

struct dsp_device {
	std::mutex mu;
	int fmt = k_afmt_u8, channels = 1, rate = 8000;   // OSS's defaults
	unsigned frag_shift = 12, frags = 2;
	HWAVEOUT out = nullptr;
	HANDLE done = nullptr;
	block blocks[k_blocks];
	int next = 0;
	size_t fill = 0;           // bytes in blocks[next], not queued yet
	uint64_t written = 0, logged = 0;
	int peak = 0;
	bool failed = false;
	// VPMU's ring (VPMU_PROC_SOUND): looked for at the first write of a format
	vpmu_proc_sound::ring ring;
	bool ring_checked = false, ring_mode = false, reader_gone = false;
	uint64_t reader_seen = 0;
	ULONGLONG reader_at = 0;
	std::vector<int16_t> scratch;

	size_t frag_bytes() const { return size_t(1) << frag_shift; }
	size_t frame_bytes() const { return size_t(channels) * (fmt == k_afmt_s16_le ? 2 : 1); }

	void close_out()
	{
		if (!out) return;
		waveOutReset(out);
		for (block &b : blocks) {
			if (b.hdr.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &b.hdr, sizeof b.hdr);
			b.hdr = {};
			b.queued = false;
		}
		waveOutClose(out);
		out = nullptr;
		next = 0;
		fill = 0;
	}

	bool open_out()
	{
		if (out) return true;
		if (failed) return false;
		if (const char *m = getenv("VPMU_ELF_MUTE"); m && !strcmp(m, "1")) {
			log("[elf] /dev/dsp: muted (VPMU_ELF_MUTE), %d Hz, %d channels", rate, channels);
			failed = true;
			return false;
		}
		if (!done) done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		WAVEFORMATEX wf = {};
		wf.wFormatTag = WAVE_FORMAT_PCM;
		wf.nChannels = WORD(channels);
		wf.nSamplesPerSec = DWORD(rate);
		wf.wBitsPerSample = WORD(fmt == k_afmt_s16_le ? 16 : 8);
		wf.nBlockAlign = WORD(wf.nChannels * wf.wBitsPerSample / 8);
		wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
		const MMRESULT r = waveOutOpen(&out, WAVE_MAPPER, &wf, DWORD_PTR(done), 0, CALLBACK_EVENT);
		if (r != MMSYSERR_NOERROR) {
			log("[elf] /dev/dsp: no sound out (waveOutOpen %u for %d Hz, %d channels, %d bits)", unsigned(r), rate,
				channels, int(wf.wBitsPerSample));
			out = nullptr;
			failed = true;
			return false;
		}
		const size_t size = std::max<size_t>(frag_bytes(), 1024) / frame_bytes() * frame_bytes();
		for (block &b : blocks) {
			b.data.assign(size, 0);
			b.hdr = {};
			b.queued = false;
		}
		next = 0;
		fill = 0;
		log("[elf] /dev/dsp: sound out at %d Hz, %d channels, %d bits, %u blocks of %zu bytes", rate, channels,
			int(wf.wBitsPerSample), unsigned(k_blocks), size);
		return true;
	}

	// the ring's when VPMU plays the sound and the format is its own; once for each format the game sets
	bool use_ring()
	{
		if (ring_checked) return ring_mode;
		ring_checked = true;
		ring_mode = false;
		const char *name = getenv("VPMU_PROC_SOUND");
		if (!name || !*name) return false;
		if (!(fmt == k_afmt_s16_le && channels == 2 && rate == int(vpmu_proc_sound::k_rate))) {
			log("[elf] /dev/dsp: %d Hz, %d channels, %d bits is not PinMAME's sound: this computer's sound out", rate,
				channels, fmt == k_afmt_s16_le ? 16 : 8);
			return false;
		}
		if (!ring.is_open() && !ring.open(name)) { log("[elf] /dev/dsp: VPMU's sound ring %s is not there", name); return false; }
		if (!ring.claim()) { log("[elf] /dev/dsp: another program plays into VPMU's sound: this computer's sound out"); return false; }
		ring_mode = true;
		reader_seen = ring.read_count();
		reader_at = GetTickCount64();
		log("[elf] /dev/dsp: into PinMAME's sound, 44100 Hz stereo, fragments of %zu bytes", frag_bytes());
		return true;
	}

	// what a write may leave queued in the ring: a fragment, and 1024 frames more
	uint64_t ring_depth() const { return std::max<uint64_t>(frag_bytes() / 4, 1024) + 1024; }

	int64_t write_ring(const uint8_t *p, size_t n)
	{
		const size_t frames = n / 4;
		scratch.assign(reinterpret_cast<const int16_t *>(p), reinterpret_cast<const int16_t *>(p) + frames * 2);
		scale(reinterpret_cast<uint8_t *>(scratch.data()), frames * 4);
		size_t sent = 0;
		while (sent < frames) {
			const uint64_t q = ring.queued();
			const uint64_t depth = ring_depth();
			if (q < depth) {
				sent += ring.write(scratch.data() + sent * 2, std::min<size_t>(frames - sent, size_t(depth - q)));
				continue;
			}
			// full: VPMU reads at PinMAME's pace. Not read for a while: no sound in PinMAME, so as with no sound out
			const ULONGLONG now = GetTickCount64();
			const uint64_t r = ring.read_count();
			if (r != reader_seen) {
				reader_seen = r;
				reader_at = now;
				if (reader_gone) log("[elf] /dev/dsp: PinMAME reads the sound again");
				reader_gone = false;
			}
			if (now - reader_at > 500) {
				if (!reader_gone) log("[elf] /dev/dsp: PinMAME does not read the sound: dropped, at its pace");
				reader_gone = true;
				Sleep(DWORD(1000.0 * double(frames - sent) / double(rate)));
				return int64_t(n);
			}
			Sleep(1);
		}
		return int64_t(n);
	}

	// the volume: amixer's percent as a share of the samples' level
	void scale(uint8_t *p, size_t n) const
	{
		const int v = std::clamp(g_master_volume.load(), 0, 100);
		if (v == 100) return;
		if (fmt == k_afmt_s16_le) {
			int16_t *s = reinterpret_cast<int16_t *>(p);
			for (size_t i = 0; i < n / 2; i++) s[i] = int16_t(int(s[i]) * v / 100);
		} else {
			for (size_t i = 0; i < n; i++) p[i] = uint8_t(128 + (int(p[i]) - 128) * v / 100);
		}
	}

	// waits for blocks[next] to be free
	void wait_free()
	{
		block &b = blocks[next];
		while (b.queued && !(b.hdr.dwFlags & WHDR_DONE)) WaitForSingleObject(done, 200);
		if (b.hdr.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(out, &b.hdr, sizeof b.hdr);
		b.queued = false;
	}

	void queue_next()
	{
		block &b = blocks[next];
		scale(b.data.data(), fill);
		b.hdr = {};
		b.hdr.lpData = reinterpret_cast<LPSTR>(b.data.data());
		b.hdr.dwBufferLength = DWORD(fill);
		waveOutPrepareHeader(out, &b.hdr, sizeof b.hdr);
		waveOutWrite(out, &b.hdr, sizeof b.hdr);
		b.queued = true;
		next = (next + 1) % k_blocks;
		fill = 0;
	}

	void measure(const uint8_t *p, size_t n)
	{
		if (fmt == k_afmt_s16_le) {
			const int16_t *s = reinterpret_cast<const int16_t *>(p);
			for (size_t i = 0; i < n / 2; i++) peak = std::max(peak, std::abs(int(s[i])));
		} else {
			for (size_t i = 0; i < n; i++) peak = std::max(peak, std::abs(int(p[i]) - 128) << 8);
		}
		const uint64_t per10 = uint64_t(frame_bytes()) * uint64_t(rate) * 10;
		written += n;
		if (written >= logged + per10) {
			logged = written;
			log("[elf] /dev/dsp: %.0f s of sound, its loudest sample %d (of 32767)", double(logged) / double(per10 / 10), peak);
			peak = 0;
		}
	}

	int64_t write(const uint8_t *p, size_t n)
	{
		std::lock_guard<std::mutex> l(mu);
		measure(p, n);
		if (use_ring()) return write_ring(p, n);
		if (!open_out()) {
			// no sound out: the time the samples would take, so the game's mixer keeps its pace
			const double ms = 1000.0 * double(n) / double(frame_bytes() * size_t(rate));
			Sleep(DWORD(ms));
			return int64_t(n);
		}
		size_t left = n;
		while (left) {
			if (fill == 0) wait_free();
			block &b = blocks[next];
			const size_t k = std::min(left, b.data.size() - fill);
			memcpy(b.data.data() + fill, p, k);
			fill += k;
			p += k;
			left -= k;
			if (fill == b.data.size()) queue_next();
		}
		return int64_t(n);
	}

	// bytes queued and not played yet
	size_t queued_bytes()
	{
		size_t q = fill;
		for (block &b : blocks) if (b.queued && !(b.hdr.dwFlags & WHDR_DONE)) q += b.hdr.dwBufferLength;
		return q;
	}

	int ioctl(uint64_t req, void *arg)
	{
		std::lock_guard<std::mutex> l(mu);
		int *v = static_cast<int *>(arg);
		switch (req) {
		case k_reset: close_out(); ring_checked = false; return 0;
		case k_sync: case k_post:
			if (out && fill) queue_next();
			return 0;
		case k_getfmts: if (v) *v = k_afmt_u8 | k_afmt_s16_le; return 0;
		case k_setfmt:
			if (!v) return fail(L_EFAULT);
			if (*v == k_afmt_u8 || *v == k_afmt_s16_le) { if (*v != fmt) { close_out(); ring_checked = false; } fmt = *v; }
			*v = fmt;
			return 0;
		case k_channels: case k_stereo: {
			if (!v) return fail(L_EFAULT);
			const int c = req == k_stereo ? (*v ? 2 : 1) : std::clamp(*v, 1, 2);
			if (c != channels) { close_out(); ring_checked = false; }
			channels = c;
			*v = req == k_stereo ? (channels == 2) : channels;
			return 0;
		}
		case k_speed:
			if (!v) return fail(L_EFAULT);
			if (*v >= 4000 && *v <= 192000 && *v != rate) { close_out(); ring_checked = false; rate = *v; }
			*v = rate;
			return 0;
		case k_setfragment:
			if (!v) return fail(L_EFAULT);
			frag_shift = std::clamp(unsigned(*v & 0xffff), 8u, 16u);
			frags = std::clamp(unsigned(*v >> 16), 2u, 64u);
			close_out();
			return 0;
		case k_getblksize: if (v) *v = int(frag_bytes()); return 0;
		case k_subdivide: return 0;
		case k_getospace: {
			// audio_buf_info: fragments free, fragments in all, fragment size, bytes free
			if (!v) return fail(L_EFAULT);
			const size_t total = ring_mode ? size_t(ring_depth()) * 4 : size_t(k_blocks) * frag_bytes();
			const size_t q = std::min(ring_mode ? size_t(ring.queued()) * 4 : queued_bytes(), total);
			v[0] = int((total - q) / frag_bytes());
			v[1] = int(total / frag_bytes());
			v[2] = int(frag_bytes());
			v[3] = int(total - q);
			return 0;
		}
		case k_getodelay: if (v) *v = int(ring_mode ? size_t(ring.queued()) * 4 : queued_bytes()); return 0;
		case k_getcaps: if (v) *v = k_cap_trigger | k_cap_batch | 1; return 0;
		case k_gettrigger: if (v) *v = 2; return 0;   // PCM_ENABLE_OUTPUT
		case k_settrigger: return 0;
		case k_nonblock: return 0;
		case k_getversion: if (v) *v = 0x030000; return 0;
		}
		log("[elf] /dev/dsp: ioctl 0x%llx not done", (unsigned long long)req);
		return fail(L_EINVAL);
	}

	~dsp_device()
	{
		{
			std::lock_guard<std::mutex> l(mu);
			if (out && fill) queue_next();
			// what is queued plays out, as a closed OSS device drains
			for (int i = 0; i < 50 && out && queued_bytes(); i++) WaitForSingleObject(done, 20);
			close_out();
			for (int i = 0; i < 50 && ring_mode && !reader_gone && ring.queued(); i++) Sleep(20);
			if (ring_mode) ring.release();
		}
		if (done) CloseHandle(done);
	}
};

std::shared_ptr<dsp_device> dsp_open() { return std::make_shared<dsp_device>(); }
int64_t dsp_write(dsp_device &d, const void *buf, size_t n) { return d.write(static_cast<const uint8_t *>(buf), n); }
int dsp_ioctl(dsp_device &d, uint64_t req, void *arg) { return d.ioctl(req, arg); }

} // namespace elf_host
