// license:BSD-3-Clause

#include "av_video.h"
#include "av_draw.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#if defined(_M_X64)
#include <emmintrin.h>
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "mfuuid.lib")   // its identifiers only: the functions are looked up at run time (mf_api)

namespace vpmu_proc {

namespace {

template <class T> void release(T *&p)
{
	if (p) { p->Release(); p = nullptr; }
}

// Media Foundation's functions, looked up when the first video plays: the N editions of Windows come without it, and
// VPMU loads there too (a video then says why it does not play)
struct mf_api {
	HRESULT (WINAPI *startup)(ULONG, DWORD) = nullptr;
	HRESULT (WINAPI *shutdown)() = nullptr;
	HRESULT (WINAPI *create_attributes)(IMFAttributes **, UINT32) = nullptr;
	HRESULT (WINAPI *create_media_type)(IMFMediaType **) = nullptr;
	HRESULT (WINAPI *create_byte_stream)(IStream *, IMFByteStream **) = nullptr;
	HRESULT (WINAPI *create_source_reader)(IMFByteStream *, IMFAttributes *, IMFSourceReader **) = nullptr;
	// for a WebM's transparency (alpha_decoder): a decoder of Windows' own, fed by hand
	HRESULT (WINAPI *enum_transforms)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *) = nullptr;
	HRESULT (WINAPI *create_sample)(IMFSample **) = nullptr;
	HRESULT (WINAPI *create_memory_buffer)(DWORD, IMFMediaBuffer **) = nullptr;
	bool ok = false, alpha_ok = false;

	static const mf_api &get()
	{
		static const mf_api api;
		return api;
	}

private:
	mf_api()
	{
		const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const HMODULE rw = plat ? LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
		if (!plat || !rw) return;
		ok = find(plat, "MFStartup", startup) && find(plat, "MFShutdown", shutdown) && find(plat, "MFCreateAttributes", create_attributes)
			&& find(plat, "MFCreateMediaType", create_media_type) && find(plat, "MFCreateMFByteStreamOnStream", create_byte_stream)
			&& find(rw, "MFCreateSourceReaderFromByteStream", create_source_reader);
		alpha_ok = ok && find(plat, "MFTEnumEx", enum_transforms) && find(plat, "MFCreateSample", create_sample)
			&& find(plat, "MFCreateMemoryBuffer", create_memory_buffer);
	}
	template <class F> static bool find(HMODULE lib, const char *name, F &f)
	{
		f = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(lib, name)));
		return f != nullptr;
	}
};

} // namespace

} // namespace vpmu_proc

#include "av_video_gpu.h"

namespace vpmu_proc {

namespace {

// a read-only stream over bytes kept elsewhere (an entry of the set's mapped zip): Media Foundation reads the
// video from there, nothing copied
class mem_stream : public IStream {
public:
	explicit mem_stream(const av_blob &b) : m_data(b.data), m_size(b.size), m_hold(b.hold) {}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
	{
		if (!out) return E_POINTER;
		if (iid == IID_IUnknown || iid == IID_IStream || iid == IID_ISequentialStream) {
			*out = static_cast<IStream *>(this);
			AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&m_ref)); }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const LONG r = InterlockedDecrement(&m_ref);
		if (!r) delete this;
		return ULONG(r);
	}
	HRESULT STDMETHODCALLTYPE Read(void *pv, ULONG cb, ULONG *read) override
	{
		if (!pv) return STG_E_INVALIDPOINTER;
		const uint64_t left = m_pos < m_size ? m_size - m_pos : 0;
		const ULONG n = ULONG(std::min<uint64_t>(cb, left));
		if (n) memcpy(pv, m_data + m_pos, n);
		m_pos += n;
		if (read) *read = n;
		return n < cb ? S_FALSE : S_OK;
	}
	HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
	HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newpos) override
	{
		int64_t base;
		switch (origin) {
		case STREAM_SEEK_SET: base = 0; break;
		case STREAM_SEEK_CUR: base = int64_t(m_pos); break;
		case STREAM_SEEK_END: base = int64_t(m_size); break;
		default: return STG_E_INVALIDFUNCTION;
		}
		const int64_t p = base + move.QuadPart;
		if (p < 0) return STG_E_INVALIDFUNCTION;
		m_pos = uint64_t(p);
		if (newpos) newpos->QuadPart = m_pos;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
	HRESULT STDMETHODCALLTYPE CopyTo(IStream *, ULARGE_INTEGER, ULARGE_INTEGER *, ULARGE_INTEGER *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
	HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
	HRESULT STDMETHODCALLTYPE Stat(STATSTG *st, DWORD) override
	{
		if (!st) return STG_E_INVALIDPOINTER;
		memset(st, 0, sizeof *st);
		st->type = STGTY_STREAM;
		st->cbSize.QuadPart = m_size;
		st->grfMode = STGM_READ;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE Clone(IStream **out) override
	{
		if (!out) return STG_E_INVALIDPOINTER;
		mem_stream *c = new mem_stream(*this);
		c->m_ref = 1;
		*out = c;
		return S_OK;
	}

private:
	mem_stream(const mem_stream &o) : m_data(o.m_data), m_size(o.m_size), m_pos(o.m_pos), m_hold(o.m_hold) {}
	LONG m_ref = 1;
	const uint8_t *m_data;
	uint64_t m_size, m_pos = 0;
	std::shared_ptr<const void> m_hold;
};

std::string hr_text(const char *what, HRESULT hr)
{
	char b[96];
	snprintf(b, sizeof b, "%s (0x%08lx)", what, (unsigned long)hr);
	return b;
}

// the decoders' threads still running: a video that is put away does not wait for its thread (it may be opening
// the file), which ends on its own; the display waits for them all when it stops (av_video::wait_all)
std::mutex g_live_mu;
std::condition_variable g_live_cv;
int g_live = 0;

// a plane at another size: each of its samples between the four nearest of the source's (a plane of its own size: a copy)
void scale_plane(const uint8_t *src, ptrdiff_t pitch, int step, int sw, int sh, uint8_t *dst, int dw, int dh)
{
	if (sw == dw && sh == dh) {
		for (int y = 0; y < dh; y++) {
			const uint8_t *s = src + ptrdiff_t(y) * pitch;
			uint8_t *d = dst + size_t(y) * size_t(dw);
			if (step == 1) memcpy(d, s, size_t(dw));
			else for (int x = 0; x < dw; x++) d[x] = s[x * step];
		}
		return;
	}
	const auto at = [](int i, int from, int to, int &lo, int &hi) {   // the source's place, its fraction in 1/256
		const int64_t p = std::max<int64_t>(0, ((2 * int64_t(i) + 1) * from * 256) / (2 * to) - 128);
		lo = std::min(int(p >> 8), from - 1);
		hi = std::min(lo + 1, from - 1);
		return int(p & 255);
	};
	std::vector<int> x0(size_t(dw), 0), x1(size_t(dw), 0), fx(size_t(dw), 0);
	for (int x = 0; x < dw; x++) {
		fx[size_t(x)] = at(x, sw, dw, x0[size_t(x)], x1[size_t(x)]);
		x0[size_t(x)] *= step;
		x1[size_t(x)] *= step;
	}
	for (int y = 0; y < dh; y++) {
		int y0 = 0, y1 = 0;
		const int fy = at(y, sh, dh, y0, y1);
		const uint8_t *a = src + ptrdiff_t(y0) * pitch, *b = src + ptrdiff_t(y1) * pitch;
		uint8_t *d = dst + size_t(y) * size_t(dw);
		for (size_t x = 0; x < size_t(dw); x++) {
			const int f = fx[x];
			const int top = a[x0[x]] * (256 - f) + a[x1[x]] * f, low = b[x0[x]] * (256 - f) + b[x1[x]] * f;
			d[x] = uint8_t((top * (256 - fy) + low * fy + 32768) >> 16);
		}
	}
}

// ------------------------------------------------------------ a WebM's video track
// VP8/VP9 with alpha in a WebM (AlphaMode 1 on its video track): each frame's transparency is a picture of a stream
// of its own, in the frame's BlockAdditional (BlockAddID 1), its Y plane the alpha. Windows' WebM reader shows the
// colour picture only: the transparency is read from the file here and decoded by Windows' decoder for the codec.
// And its frame rate: Windows' reader gives half the file's for a track with a DefaultDuration and FlagInterlaced 2
// (progressive), as GTF's 88 such files have it; the file's own is taken
struct webm_track {
	struct frame {
		const uint8_t *data = nullptr;   // in the file's bytes; null: this frame has none
		size_t size = 0;
	};
	std::string codec;            // the video track's: "V_VP9", "V_VP8"
	int w = 0, h = 0;
	bool alpha = false;           // AlphaMode 1
	uint64_t frame_ns = 0;        // DefaultDuration: a frame's time, in ns (0: not written)
	std::vector<frame> frames;    // one a block of the video track, in the file's order (= the frames' order: VP8
	                              // and VP9 put none out of order)
};

// an EBML number at p: its length in bytes (0: none there), value without the length's bits (keep: with them, as
// the ids are written); all_ones: the value bits all 1 (a size not written)
size_t ebml_num(const uint8_t *p, const uint8_t *end, uint64_t &v, bool keep, bool *all_ones = nullptr)
{
	if (p >= end) return 0;
	size_t n = 1;
	while (n <= 8 && !(p[0] & (0x80 >> (n - 1)))) n++;
	if (n > 8 || size_t(end - p) < n) return 0;
	const uint8_t mask = uint8_t((0x80 >> (n - 1)) - 1);
	v = keep ? p[0] : (p[0] & mask);
	bool ones = (p[0] & mask) == mask;
	for (size_t i = 1; i < n; i++) {
		v = (v << 8) | p[i];
		ones = ones && p[i] == 0xFF;
	}
	if (all_ones) *all_ones = ones;
	return n;
}

struct ebml_el {
	uint32_t id = 0;
	const uint8_t *data = nullptr, *end = nullptr;   // its contents (cut at its parent's end)
	bool unknown = false;                            // its size not written: up to its parent's end
};

bool ebml_at(const uint8_t *p, const uint8_t *end, ebml_el &e)
{
	uint64_t id = 0, size = 0;
	bool ones = false;
	const size_t a = ebml_num(p, end, id, true);
	if (!a || a > 4) return false;
	const size_t b = ebml_num(p + a, end, size, false, &ones);
	if (!b) return false;
	e.id = uint32_t(id);
	e.data = p + a + b;
	e.unknown = ones;
	e.end = ones || size > uint64_t(end - e.data) ? end : e.data + size;
	return true;
}

uint64_t ebml_uint(const ebml_el &e)
{
	uint64_t v = 0;
	for (const uint8_t *p = e.data; p < e.end && p < e.data + 8; p++) v = (v << 8) | *p;
	return v;
}

// the Segment's own children: where a Cluster of no written size ends
bool webm_level1(uint32_t id)
{
	return id == 0x1F43B675 || id == 0x1C53BB6B || id == 0x1254C367 || id == 0x1043A770 || id == 0x1941A469
		|| id == 0x114D9B74 || id == 0x1549A966 || id == 0x1654AE6B;
}

struct webm_block {
	uint64_t track = 0;
	webm_track::frame alpha;
};

bool webm_block_track(const ebml_el &e, uint64_t &track)
{
	const size_t n = ebml_num(e.data, e.end, track, false);
	return n && size_t(e.end - e.data) >= n + 3;   // the track, its time (2 bytes), its flags
}

// the video track (the first): its number (0: none)
uint64_t webm_tracks(const ebml_el &tracks, webm_track &out)
{
	for (const uint8_t *p = tracks.data; p < tracks.end;) {
		ebml_el te;
		if (!ebml_at(p, tracks.end, te)) break;
		p = te.end;
		if (te.id != 0xAE) continue;   // TrackEntry
		uint64_t num = 0, type = 0, w = 0, h = 0, mode = 0, frame_ns = 0;
		std::string codec;
		for (const uint8_t *q = te.data; q < te.end;) {
			ebml_el c;
			if (!ebml_at(q, te.end, c)) break;
			q = c.end;
			if (c.id == 0xD7) num = ebml_uint(c);
			else if (c.id == 0x83) type = ebml_uint(c);
			else if (c.id == 0x23E383) frame_ns = ebml_uint(c);   // DefaultDuration
			else if (c.id == 0x86) codec.assign(reinterpret_cast<const char *>(c.data), strnlen(reinterpret_cast<const char *>(c.data), size_t(c.end - c.data)));
			else if (c.id == 0xE0) {   // Video
				for (const uint8_t *r = c.data; r < c.end;) {
					ebml_el v;
					if (!ebml_at(r, c.end, v)) break;
					r = v.end;
					if (v.id == 0xB0) w = ebml_uint(v);
					else if (v.id == 0xBA) h = ebml_uint(v);
					else if (v.id == 0x53C0) mode = ebml_uint(v);
				}
			}
		}
		if (type == 1 && num) {
			out.codec = codec;
			out.w = int(std::min<uint64_t>(w, 16384));
			out.h = int(std::min<uint64_t>(h, 16384));
			out.alpha = mode == 1;
			out.frame_ns = frame_ns;
			return num;
		}
	}
	return 0;
}

// a Cluster's blocks; where the Segment goes on (a Cluster of no written size: at the next of the Segment's children)
const uint8_t *webm_cluster(const ebml_el &cl, std::vector<webm_block> &blocks)
{
	for (const uint8_t *p = cl.data; p < cl.end;) {
		ebml_el e;
		if (!ebml_at(p, cl.end, e)) return cl.end;
		if (cl.unknown && webm_level1(e.id)) return p;
		p = e.end;
		webm_block b;
		if (e.id == 0xA3) {   // SimpleBlock: no BlockAdditions
			if (webm_block_track(e, b.track)) blocks.push_back(b);
		} else if (e.id == 0xA0) {   // BlockGroup
			bool have = false;
			for (const uint8_t *q = e.data; q < e.end;) {
				ebml_el g;
				if (!ebml_at(q, e.end, g)) break;
				q = g.end;
				if (g.id == 0xA1) have = webm_block_track(g, b.track);
				else if (g.id == 0x75A1) {   // BlockAdditions
					for (const uint8_t *r = g.data; r < g.end;) {
						ebml_el m;
						if (!ebml_at(r, g.end, m)) break;
						r = m.end;
						if (m.id != 0xA6) continue;   // BlockMore
						uint64_t add_id = 1;
						webm_track::frame f;
						for (const uint8_t *s = m.data; s < m.end;) {
							ebml_el x;
							if (!ebml_at(s, m.end, x)) break;
							s = x.end;
							if (x.id == 0xEE) add_id = ebml_uint(x);
							else if (x.id == 0xA5 && x.end > x.data) {
								f.data = x.data;
								f.size = size_t(x.end - x.data);
							}
						}
						if (add_id == 1 && f.data) b.alpha = f;
					}
				}
			}
			if (have) blocks.push_back(b);
		}
	}
	return cl.end;
}

// false: not a WebM (Matroska) with a video track
bool read_webm_alpha(const uint8_t *data, size_t size, webm_track &out)
{
	const uint8_t *end = data + size;
	uint64_t vtrack = 0;
	std::vector<webm_block> blocks;
	for (const uint8_t *p = data; p < end;) {
		ebml_el seg;
		if (!ebml_at(p, end, seg)) break;
		p = seg.end;
		if (seg.id != 0x18538067) continue;   // the EBML header before the Segment
		for (const uint8_t *q = seg.data; q < seg.end;) {
			ebml_el c;
			if (!ebml_at(q, seg.end, c)) break;
			if (c.id == 0x1F43B675) {
				q = webm_cluster(c, blocks);
				continue;
			}
			if (c.id == 0x1654AE6B && !vtrack) vtrack = webm_tracks(c, out);
			q = c.end;
		}
		break;
	}
	if (!vtrack) return false;
	for (const webm_block &b : blocks)
		if (b.track == vtrack) out.frames.push_back(b.alpha);
	return true;
}

// the transparency's own stream, decoded by Windows' decoder for the codec (the one its WebM reader uses for the
// colour picture), the frames in turn; the Y plane of each is the alpha
class alpha_decoder {
public:
	explicit alpha_decoder(webm_track wa) : m_wa(std::move(wa))
	{
		size_t k = 0;
		for (const webm_track::frame &f : m_wa.frames) {
			m_out_of.push_back(f.data ? int64_t(k) : -1);
			if (f.data) {
				m_in.push_back(f);
				k++;
			}
		}
	}
	~alpha_decoder()
	{
		if (m_t) m_t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
		release(m_sample);
		release(m_t);
		if (m_act) m_act->ShutdownObject();
		release(m_act);
	}
	alpha_decoder(const alpha_decoder &) = delete;
	alpha_decoder &operator=(const alpha_decoder &) = delete;

	// empty: it decodes; else why not
	std::string open(const mf_api &api)
	{
		if (!api.alpha_ok) return "this Windows' Media Foundation has no decoders to call";
		if (m_in.empty()) return "the file has no transparency pictures";
		const bool vp8 = m_wa.codec == "V_VP8";
		if (!vp8 && m_wa.codec != "V_VP9") return "its codec (" + m_wa.codec + ") is not VP8 or VP9";
		if (m_wa.w <= 0 || m_wa.h <= 0) return "the file gives no picture size";
		const GUID sub = vp8 ? MFVideoFormat_VP80 : MFVideoFormat_VP90;
		const MFT_REGISTER_TYPE_INFO in { MFMediaType_Video, sub };
		IMFActivate **acts = nullptr;
		UINT32 n = 0;
		const HRESULT hr = api.enum_transforms(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
			&in, nullptr, &acts, &n);
		if (FAILED(hr)) return hr_text("Windows lists no decoders", hr);
		std::string error = n ? std::string() : std::string("this Windows has no ") + (vp8 ? "VP8" : "VP9") + " decoder of its own to call";
		for (UINT32 i = 0; i < n; i++) {
			if (!m_t) {
				IMFTransform *t = nullptr;
				const HRESULT ha = acts[i]->ActivateObject(IID_PPV_ARGS(&t));
				const std::string e = SUCCEEDED(ha) ? setup(api, t, sub) : hr_text("its decoder does not start", ha);
				if (e.empty()) {
					m_t = t;
					m_act = acts[i];
					continue;   // kept
				}
				error = e;
				release(t);
				acts[i]->ShutdownObject();
			}
			acts[i]->Release();
		}
		CoTaskMemFree(acts);
		return m_t ? std::string() : error;
	}

	// a loop's start: the stream again from its first picture (a key frame)
	void restart()
	{
		if (!m_t || m_failed) return;
		m_t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
		m_t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		m_fed = m_got = 0;
		m_drained = false;
	}

	// colour frame i (in the file's order, from the pass's start) given its transparency: premultiplied, as the
	// display's pictures are. Empty: done; else why it stopped (the frames after it stay opaque)
	std::string apply(const mf_api &api, size_t i, av_bitmap &bm)
	{
		if (m_failed) return std::string();
		if (i < m_out_of.size() && m_out_of[i] >= 0) {
			const std::string e = decode_up_to(api, m_out_of[i]);
			if (!e.empty()) {
				m_failed = true;
				return e;
			}
		}
		// a frame without a picture of its own (or past the file's last): the last one's
		if (!m_have || bm.w <= 0 || bm.h <= 0 || bm.px.size() != size_t(bm.w) * size_t(bm.h)) return std::string();
		const uint8_t *a = m_plane.data();
		if (m_pw != bm.w || m_ph != bm.h) {
			m_scaled.resize(bm.px.size());
			scale_plane(m_plane.data(), m_pw, 1, m_pw, m_ph, m_scaled.data(), bm.w, bm.h);
			a = m_scaled.data();
		}
		bool opaque = true;
		size_t p = 0;
#if defined(_M_X64)
		// four at a time, the plain code's results exactly: n / 255 is (n + 1 + (n >> 8)) >> 8 for any n here
		const __m128i zero = _mm_setzero_si128(), n127 = _mm_set1_epi16(127), one = _mm_set1_epi16(1), rgb = _mm_set1_epi32(0x00FFFFFF);
		for (; p + 4 <= bm.px.size(); p += 4) {
			int four;
			memcpy(&four, a + p, 4);
			if (four == -1) continue;
			opaque = false;
			const __m128i a16 = _mm_unpacklo_epi8(_mm_cvtsi32_si128(four), zero), aa = _mm_unpacklo_epi16(a16, a16);
			const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i *>(&bm.px[p]));
			__m128i lo = _mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(c, zero), _mm_unpacklo_epi32(aa, aa)), n127);
			__m128i hi = _mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(c, zero), _mm_unpackhi_epi32(aa, aa)), n127);
			lo = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(lo, one), _mm_srli_epi16(lo, 8)), 8);
			hi = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(hi, one), _mm_srli_epi16(hi, 8)), 8);
			const __m128i out = _mm_or_si128(_mm_and_si128(_mm_packus_epi16(lo, hi), rgb), _mm_slli_epi32(_mm_unpacklo_epi16(a16, zero), 24));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(&bm.px[p]), out);
		}
#endif
		for (; p < bm.px.size(); p++) {
			const uint32_t al = a[p];
			if (al == 255) continue;
			opaque = false;
			const uint32_t c = bm.px[p], r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
			bm.px[p] = (al << 24) | (((r * al + 127) / 255) << 16) | (((g * al + 127) / 255) << 8) | ((b * al + 127) / 255);
		}
		bm.opaque = opaque;
		return std::string();
	}

private:
	std::string setup(const mf_api &api, IMFTransform *t, const GUID &sub)
	{
		IMFAttributes *ta = nullptr;
		if (SUCCEEDED(t->GetAttributes(&ta)) && ta) {
			ta->SetUINT32(MF_LOW_LATENCY, TRUE);   // each picture out as it goes in
			ta->Release();
		}
		IMFMediaType *it = nullptr;
		HRESULT hr = api.create_media_type(&it);
		if (FAILED(hr)) return hr_text("no input format for its decoder", hr);
		it->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		it->SetGUID(MF_MT_SUBTYPE, sub);
		MFSetAttributeSize(it, MF_MT_FRAME_SIZE, UINT32(m_wa.w), UINT32(m_wa.h));
		it->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
		hr = t->SetInputType(0, it, 0);
		it->Release();
		if (FAILED(hr)) return hr_text("its decoder takes no such pictures", hr);
		hr = pick_output(t);
		if (FAILED(hr)) return hr_text("its decoder gives no planes", hr);
		t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
		t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		return std::string();
	}

	// planes out, the Y plane first (NV12 or I420): the alpha
	HRESULT pick_output(IMFTransform *t)
	{
		HRESULT last = MF_E_INVALIDMEDIATYPE;
		for (DWORD i = 0;; i++) {
			IMFMediaType *ot = nullptr;
			const HRESULT hr = t->GetOutputAvailableType(0, i, &ot);
			if (hr == MF_E_NO_MORE_TYPES) return last;
			if (FAILED(hr)) return hr;
			GUID g {};
			ot->GetGUID(MF_MT_SUBTYPE, &g);
			if (g == MFVideoFormat_NV12 || g == MFVideoFormat_IYUV || g == MFVideoFormat_I420 || g == MFVideoFormat_YV12) {
				last = t->SetOutputType(0, ot, 0);
				if (SUCCEEDED(last)) {
					UINT32 w = 0, h = 0, stride = 0;
					MFGetAttributeSize(ot, MF_MT_FRAME_SIZE, &w, &h);
					m_fw = int(w);
					m_fh = int(h);
					m_stride = SUCCEEDED(ot->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? LONG(stride) : LONG(w);
					m_vx = m_vy = 0;
					m_vw = std::min(m_fw, m_wa.w);
					m_vh = std::min(m_fh, m_wa.h);
					MFVideoArea area {};
					if (SUCCEEDED(ot->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&area), sizeof area, nullptr))
						&& area.Area.cx > 0 && area.Area.cy > 0) {
						m_vx = std::max<int>(0, area.OffsetX.value);
						m_vy = std::max<int>(0, area.OffsetY.value);
						m_vw = std::min<int>(area.Area.cx, m_fw - m_vx);
						m_vh = std::min<int>(area.Area.cy, m_fh - m_vy);
					}
					release(m_sample);   // its size may have changed
					ot->Release();
					return S_OK;
				}
			}
			ot->Release();
		}
	}

	// the stream's pictures in until picture k is out (its plane in m_plane)
	std::string decode_up_to(const mf_api &api, int64_t k)
	{
		while (m_got <= k) {
			const int o = pull(api);
			if (o < 0) return "its decoder stopped";
			if (o > 0) {
				m_got++;
				continue;
			}
			if (m_fed < m_in.size()) {
				const std::string e = feed(api, m_in[m_fed]);
				if (!e.empty()) return e;
				m_fed++;
			} else if (!m_drained) {
				m_t->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
				m_drained = true;
			} else {
				return std::string();   // no more out: the last picture stays
			}
		}
		return std::string();
	}

	std::string feed(const mf_api &api, const webm_track::frame &f)
	{
		if (f.size > 0x7fffffff) return "a transparency picture too large";
		IMFMediaBuffer *buf = nullptr;
		IMFSample *s = nullptr;
		HRESULT hr = api.create_memory_buffer(DWORD(f.size), &buf);
		if (SUCCEEDED(hr)) {
			BYTE *p = nullptr;
			hr = buf->Lock(&p, nullptr, nullptr);
			if (SUCCEEDED(hr)) {
				memcpy(p, f.data, f.size);
				buf->Unlock();
				buf->SetCurrentLength(DWORD(f.size));
				hr = api.create_sample(&s);
			}
		}
		if (SUCCEEDED(hr)) hr = s->AddBuffer(buf);
		if (SUCCEEDED(hr)) {
			s->SetSampleTime(LONGLONG(m_fed) * 400000);   // the times are not used: the pictures go out in turn
			s->SetSampleDuration(400000);
			hr = m_t->ProcessInput(0, s, 0);
			if (hr == MF_E_NOTACCEPTING) {   // a picture still to take out first
				const int o = pull(api);
				if (o > 0) m_got++;
				hr = o < 0 ? E_FAIL : m_t->ProcessInput(0, s, 0);
			}
		}
		release(s);
		release(buf);
		return FAILED(hr) ? hr_text("its decoder takes no more pictures", hr) : std::string();
	}

	// a picture out (its plane in m_plane, the latest): 1, 0 none until more go in, -1 an error
	int pull(const mf_api &api)
	{
		for (int tries = 0; tries < 4; tries++) {
			MFT_OUTPUT_STREAM_INFO si {};
			if (FAILED(m_t->GetOutputStreamInfo(0, &si))) return -1;
			const bool own = !(si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES));
			if (own && !m_sample) {
				IMFMediaBuffer *buf = nullptr;
				if (FAILED(api.create_memory_buffer(si.cbSize ? si.cbSize : DWORD(m_fw) * DWORD(m_fh) * 3 / 2, &buf))) return -1;
				if (FAILED(api.create_sample(&m_sample))) {
					buf->Release();
					return -1;
				}
				m_sample->AddBuffer(buf);
				buf->Release();
			}
			MFT_OUTPUT_DATA_BUFFER ob {};
			ob.dwStreamID = 0;
			ob.pSample = own ? m_sample : nullptr;
			DWORD status = 0;
			const HRESULT hr = m_t->ProcessOutput(0, 1, &ob, &status);
			release(ob.pEvents);
			IMFSample *got = ob.pSample;
			if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
				if (!own) release(got);
				if (FAILED(pick_output(m_t))) return -1;
				continue;
			}
			if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
				if (!own) release(got);
				return 0;
			}
			if (FAILED(hr) || !got) {
				if (!own) release(got);
				return -1;
			}
			const bool ok = copy_plane(got);
			if (!own) release(got);
			return ok ? 1 : -1;
		}
		return -1;
	}

	bool copy_plane(IMFSample *s)
	{
		IMFMediaBuffer *buf = nullptr;
		if (FAILED(s->ConvertToContiguousBuffer(&buf))) return false;
		BYTE *scan0 = nullptr, *p = nullptr;
		LONG pitch = 0;
		DWORD len = 0;
		IMF2DBuffer *b2 = nullptr;
		bool locked2d = false, locked = false;
		if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
			locked2d = true;
		} else if (SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
			locked = true;
			pitch = m_stride ? m_stride : LONG(m_fw);
			scan0 = pitch < 0 ? p + size_t(-pitch) * size_t(m_fh - 1) : p;
			if (uint64_t(pitch < 0 ? -pitch : pitch) * uint64_t(m_fh) > len) scan0 = nullptr;
		}
		const bool ok = scan0 && m_vw > 0 && m_vh > 0;
		if (ok) {
			m_pw = m_vw;
			m_ph = m_vh;
			m_plane.resize(size_t(m_pw) * size_t(m_ph));
			for (int y = 0; y < m_ph; y++)
				memcpy(&m_plane[size_t(y) * size_t(m_pw)], scan0 + ptrdiff_t(y + m_vy) * pitch + m_vx, size_t(m_pw));
			m_have = true;
		}
		if (locked2d) b2->Unlock2D();
		if (locked) buf->Unlock();
		release(b2);
		buf->Release();
		return ok;
	}

	webm_track m_wa;
	std::vector<webm_track::frame> m_in;   // the transparency pictures, in turn
	std::vector<int64_t> m_out_of;         // colour frame i's picture among them (-1: none)
	IMFActivate *m_act = nullptr;
	IMFTransform *m_t = nullptr;
	IMFSample *m_sample = nullptr;         // the decoder's output, when it wants one given
	size_t m_fed = 0;
	int64_t m_got = 0;
	bool m_drained = false, m_failed = false, m_have = false;
	int m_fw = 0, m_fh = 0, m_vx = 0, m_vy = 0, m_vw = 0, m_vh = 0, m_pw = 0, m_ph = 0;
	LONG m_stride = 0;
	std::vector<uint8_t> m_plane, m_scaled;
};

// a video's frames, their memory used again: a new 4 or 8 MB block a frame costs more than filling it
class frame_pool {
public:
	static std::shared_ptr<av_bitmap> take(const std::shared_ptr<frame_pool> &pool, size_t pixels)
	{
		std::unique_ptr<av_bitmap> bm(new av_bitmap);
		{
			std::lock_guard<std::mutex> lk(pool->m_mu);
			if (!pool->m_free.empty()) {
				bm->px = std::move(pool->m_free.back());
				pool->m_free.pop_back();
			}
		}
		bm->px.resize(pixels);
		return std::shared_ptr<av_bitmap>(bm.release(), [pool](av_bitmap *b) {
			{
				std::lock_guard<std::mutex> lk(pool->m_mu);
				if (pool->m_free.size() < 3) pool->m_free.push_back(std::move(b->px));
			}
			delete b;
		});
	}

private:
	std::mutex m_mu;
	std::vector<std::vector<uint32_t>> m_free;
};

class mf_decoder {
public:
	mf_decoder(const av_blob &file, const std::string &ext, bool loop, int yuv_w, int yuv_h, bool see_through)
		: m_file(file), m_ext(ext), m_loop(loop), m_yw(yuv_w), m_yh(yuv_h), m_see(see_through && !yuv_w) {}
	static void start(const std::shared_ptr<mf_decoder> &self)
	{
		{
			std::lock_guard<std::mutex> lk(g_live_mu);
			g_live++;
		}
		std::thread([self] {
			self->run();
			std::lock_guard<std::mutex> lk(g_live_mu);
			g_live--;
			g_live_cv.notify_all();
		}).detach();
	}
	void quit()
	{
		{
			std::lock_guard<std::mutex> lk(m_mu);
			m_quit = true;
		}
		m_cv.notify_all();
	}
	double fps() const { return m_fps.load(); }
	double duration() const { return m_duration.load(); }
	void size(int &w, int &h) const
	{
		w = m_pw.load();
		h = m_ph.load();
	}
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms)
	{
		std::unique_lock<std::mutex> lk(m_mu);
		if (wait_ms > 0) m_cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [this] { return !m_q.empty() || m_done || m_quit; });
		if (!m_q.empty()) {
			frame = m_q.front().frame;
			pass_start = m_q.front().pass_start;
			m_q.pop_front();
			m_cv.notify_all();
			return 1;
		}
		if (m_done) {
			error = m_error;
			return -1;
		}
		return 0;
	}
	std::string note() const
	{
		std::lock_guard<std::mutex> lk(m_mu);
		return m_note;
	}
	void want(int w, int h) { m_want = w > 0 && h > 0 ? (uint64_t(uint32_t(w)) << 32) | uint32_t(h) : 0; }
	bool on_gpu() const { return m_on_gpu; }

private:
	void set_note(const std::string &n)
	{
		std::lock_guard<std::mutex> lk(m_mu);
		if (m_note.empty()) m_note = n;
	}

	struct item {
		std::shared_ptr<const av_bitmap> frame;
		bool pass_start;
	};

	void run()
	{
		const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const mf_api &api = mf_api::get();
		std::string error;
		if (!api.ok) {
			error = "this Windows has no Media Foundation (an N edition: Windows' Media Feature Pack adds it)";
		} else {
			const HRESULT mf = api.startup(MF_VERSION, MFSTARTUP_LITE);
			error = SUCCEEDED(mf) ? decode(api) : hr_text("Media Foundation does not start", mf);
			if (SUCCEEDED(mf)) api.shutdown();
		}
		if (SUCCEEDED(co)) CoUninitialize();
		std::lock_guard<std::mutex> lk(m_mu);
		m_error = error;
		m_done = true;
		m_cv.notify_all();
	}

	// the output's size, rows and visible part, after the reader's type is set or changed
	bool read_type(IMFSourceReader *r)
	{
		IMFMediaType *t = nullptr;
		if (FAILED(r->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &t))) return false;
		UINT32 w = 0, h = 0;
		MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &h);
		m_w = int(w);
		m_h = int(h);
		UINT32 stride = 0;
		if (SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) m_stride = LONG(stride);
		else m_stride = LONG(w) * (m_yw ? 1 : 4);
		MFVideoArea area {};
		m_ax = m_ay = 0;
		m_aw = m_w;
		m_ah = m_h;
		if (SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&area), sizeof area, nullptr))
			&& area.Area.cx > 0 && area.Area.cy > 0) {
			m_ax = area.OffsetX.value;
			m_ay = area.OffsetY.value;
			m_aw = std::min<int>(area.Area.cx, m_w - m_ax);
			m_ah = std::min<int>(area.Area.cy, m_h - m_ay);
		}
		GUID sub {};
		m_nv12 = SUCCEEDED(t->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == MFVideoFormat_NV12;
		UINT32 range = 0;
		m_full = SUCCEEDED(t->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &range)) && range == MFNominalRange_0_255;
		UINT32 num = 0, den = 0;
		if (m_file_fps > 0) m_fps = m_file_fps;   // a WebM's own
		else if (SUCCEEDED(MFGetAttributeRatio(t, MF_MT_FRAME_RATE, &num, &den)) && num && den) m_fps = double(num) / den;
		t->Release();
		m_pw = m_aw;
		m_ph = m_ah;
		return m_w > 0 && m_h > 0 && m_aw > 0 && m_ah > 0;
	}

	bool bt709() const { return m_see && m_ah > av_video::k_sd; }

	// a row of a frame's planes (Y, then U and V a byte each in turn at half the size) as pixels, by BT.601's matrix
	// or BT.709's
	static void nv12_row(const uint8_t *y, const uint8_t *uv, uint32_t *out, int w, bool full, bool hd)
	{
		// times 8192: Y; red's V, green's U and V, blue's U
		static const int k[4][5] = { { 9539, 13075, 3209, 6660, 16525 }, { 8192, 11485, 2819, 5850, 14516 },
			{ 9539, 14686, 1747, 4366, 17305 }, { 8192, 12901, 1535, 3835, 15201 } };
		const int *of = k[(hd ? 2 : 0) + (full ? 1 : 0)];
		const int from = full ? 0 : 16, ky = of[0], rv = of[1], gu = of[2], gv = of[3], bu = of[4];
		int x = 0;
#if defined(_M_X64)
		const __m128i zero = _mm_setzero_si128(), low = _mm_set1_epi16(255), half = _mm_set1_epi16(8), mid = _mm_set1_epi16(128), black = _mm_set1_epi16(short(from));
		const __m128i Ky = _mm_set1_epi16(short(ky)), Rv = _mm_set1_epi16(short(rv)), Gu = _mm_set1_epi16(short(gu)), Gv = _mm_set1_epi16(short(gv)), Bu = _mm_set1_epi16(short(bu));
		for (; x + 8 <= w; x += 8) {
			const __m128i c = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(uv + x));
			__m128i u = _mm_and_si128(c, low), v = _mm_srli_epi16(c, 8);
			u = _mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi16(u, u), mid), 7);
			v = _mm_slli_epi16(_mm_sub_epi16(_mm_unpacklo_epi16(v, v), mid), 7);
			__m128i l = _mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(y + x)), zero);
			l = _mm_add_epi16(_mm_mulhi_epi16(_mm_slli_epi16(_mm_sub_epi16(l, black), 7), Ky), half);
			const __m128i r = _mm_srai_epi16(_mm_add_epi16(l, _mm_mulhi_epi16(v, Rv)), 4);
			const __m128i g = _mm_srai_epi16(_mm_sub_epi16(_mm_sub_epi16(l, _mm_mulhi_epi16(u, Gu)), _mm_mulhi_epi16(v, Gv)), 4);
			const __m128i b = _mm_srai_epi16(_mm_add_epi16(l, _mm_mulhi_epi16(u, Bu)), 4);
			const __m128i bg = _mm_unpacklo_epi8(_mm_packus_epi16(b, b), _mm_packus_epi16(g, g));
			const __m128i ra = _mm_unpacklo_epi8(_mm_packus_epi16(r, r), _mm_set1_epi8(-1));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(out + x), _mm_unpacklo_epi16(bg, ra));
			_mm_storeu_si128(reinterpret_cast<__m128i *>(out + x + 4), _mm_unpackhi_epi16(bg, ra));
		}
#endif
		const auto byte = [](int v) { return uint32_t(std::max(0, std::min(255, (v + 4096) >> 13))); };
		for (; x < w; x++) {
			const int l = (y[x] - from) * ky, u = uv[x & ~1] - 128, v = uv[(x & ~1) + 1] - 128;
			out[x] = 0xFF000000u | byte(l + v * rv) << 16 | byte(l - u * gu - v * gv) << 8 | byte(l + u * bu);
		}
	}

	std::shared_ptr<av_bitmap> frame_of(IMFSample *s)
	{
		IMFMediaBuffer *buf = nullptr;
		if (FAILED(s->ConvertToContiguousBuffer(&buf))) return nullptr;
		auto bm = m_yw ? std::make_shared<av_bitmap>() : frame_pool::take(m_pool, size_t(m_aw) * size_t(m_ah));
		bm->w = m_yw ? m_yw : m_aw;
		bm->h = m_yw ? m_yh : m_ah;
		bm->opaque = true;
		if (m_yw) bm->yuv.resize(size_t(m_yw) * size_t(m_yh) * 3 / 2);
		BYTE *scan0 = nullptr;
		LONG pitch = 0;
		IMF2DBuffer *b2 = nullptr;
		BYTE *p = nullptr;
		DWORD len = 0;
		bool locked2d = false, locked = false;
		if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&scan0, &pitch))) {
			locked2d = true;
		} else if (SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
			locked = true;
			pitch = m_stride;
			scan0 = pitch < 0 ? p + size_t(-pitch) * size_t(m_h - 1) : p;
			const uint64_t rows = m_nv12 ? uint64_t(m_h) * 3 / 2 : uint64_t(m_h);
			if (uint64_t(pitch < 0 ? -pitch : pitch) * rows > len) scan0 = nullptr;
		}
		if (scan0 && m_yw) {   // NV12: the Y plane, then U and V a byte each in turn, at half the size
			const size_t ys = size_t(m_yw) * size_t(m_yh);
			const uint8_t *uv = scan0 + ptrdiff_t(pitch) * (m_h + m_ay / 2) + (m_ax & ~1);
			scale_plane(scan0 + ptrdiff_t(pitch) * m_ay + m_ax, pitch, 1, m_aw, m_ah, bm->yuv.data(), m_yw, m_yh);
			scale_plane(uv, pitch, 2, m_aw / 2, m_ah / 2, bm->yuv.data() + ys, m_yw / 2, m_yh / 2);
			scale_plane(uv + 1, pitch, 2, m_aw / 2, m_ah / 2, bm->yuv.data() + ys + ys / 4, m_yw / 2, m_yh / 2);
		} else if (scan0 && m_nv12) {
			for (int y = 0; y < m_ah; y++)
				nv12_row(scan0 + ptrdiff_t(pitch) * (y + m_ay) + m_ax, scan0 + ptrdiff_t(pitch) * (m_h + (y + m_ay) / 2) + (m_ax & ~1),
					&bm->px[size_t(y) * size_t(m_aw)], m_aw, m_full, bt709());
		} else if (scan0) {
			for (int y = 0; y < m_ah; y++) {
				const uint32_t *row = reinterpret_cast<const uint32_t *>(scan0 + ptrdiff_t(y + m_ay) * pitch) + m_ax;
				uint32_t *out = &bm->px[size_t(y) * size_t(m_aw)];
				for (int x = 0; x < m_aw; x++) out[x] = row[x] | 0xFF000000u;
			}
		}
		if (locked2d) b2->Unlock2D();
		if (locked) buf->Unlock();
		release(b2);
		buf->Release();
		return scan0 ? bm : nullptr;
	}

	// a frame sent to the graphics card, at the size it is shown at (a see-through one at its own: its transparency
	// goes on it first), its pixels to come (gpu_reader::take); null: why says what the card does not do
	std::shared_ptr<av_bitmap> send_frame(gpu_reader &gpu, IMFSample *s, bool own_size, std::string &why)
	{
		const uint64_t want = own_size ? 0 : m_want.load();
		const int w = want ? int(want >> 32) : m_aw, h = want ? int(want & 0xFFFFFFFFu) : m_ah;
		auto bm = frame_pool::take(m_pool, size_t(w) * size_t(h));
		bm->w = w;
		bm->h = h;
		if (bm->w != m_aw || bm->h != m_ah) {
			bm->own_w = m_aw;
			bm->own_h = m_ah;
		}
		bm->opaque = true;
		const RECT part { m_ax, m_ay, m_ax + m_aw, m_ay + m_ah };
		why = gpu.send(s, part, bm->w, bm->h, m_full, bt709());
		return why.empty() ? bm : nullptr;
	}

	// the file's reader, on the graphics card's device when there is one; empty: open
	std::string open_reader(const mf_api &api, gpu_device *gpu, IMFSourceReader *&r)
	{
		IMFByteStream *bs = nullptr;
		IMFAttributes *a = nullptr, *ba = nullptr;
		IMFMediaType *t = nullptr;
		mem_stream *s = new mem_stream(m_file);
		HRESULT hr = api.create_byte_stream(s, &bs);
		s->Release();
		if (FAILED(hr)) return hr_text("no byte stream for the video", hr);
		if (SUCCEEDED(bs->QueryInterface(IID_PPV_ARGS(&ba)))) {
			ba->SetString(MF_BYTESTREAM_CONTENT_TYPE, m_ext == "avi" ? L"video/avi" : m_ext == "mov" ? L"video/quicktime" : L"video/mp4");
			release(ba);
		}
		api.create_attributes(&a, 3);
		if (a && gpu) a->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, gpu->manager);
		else if (a) a->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
		// a game that asks for planes keeps up to 24 videos open ahead of their turn: Windows' decoder takes a set of
		// frames for each processor's thread, 100 MB a video on a large PC; without them it is 23 MB, and still 300
		// frames a second
		if (a && m_yw) a->SetUINT32(MF_LOW_LATENCY, TRUE);
		hr = api.create_source_reader(bs, a, &r);
		release(a);
		release(bs);
		if (FAILED(hr)) return hr_text("the video cannot be opened", hr);
		r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
		r->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
		hr = api.create_media_type(&t);
		if (FAILED(hr)) {
			release(r);
			return hr_text("no output format for the video", hr);
		}
		const bool planes = m_yw || gpu;
		t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
		hr = r->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, t);
		if (FAILED(hr) && !planes) {   // a decoder without them: Windows makes the pixels
			t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
			hr = r->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, t);
		}
		release(t);
		if (FAILED(hr) || !read_type(r)) {
			release(r);
			return hr_text(planes ? "the video does not decode to planes" : "the video does not decode to RGB", hr);
		}
		PROPVARIANT dur;
		PropVariantInit(&dur);
		if (SUCCEEDED(r->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dur)) && dur.vt == VT_UI8)
			m_duration = double(dur.uhVal.QuadPart) / 1e7;
		return std::string();
	}

	std::string decode(const mf_api &api)
	{
		std::string error;
		// a WebM's video track: its frame rate (read_type), its transparency
		webm_track wt;
		const bool webm = (m_ext == "webm" || m_ext == "mkv") && read_webm_alpha(m_file.data, m_file.size, wt);
		if (webm && wt.frame_ns >= 1000000 && wt.frame_ns <= 1000000000) m_file_fps = 1e9 / double(wt.frame_ns);
		// the graphics card first, for the display's own frames (a game's planes go to a process of its own); what it
		// does not take, or stops doing, the processor decodes from there on
		const uint32_t codec = webm ? 1 : 0;
		std::unique_ptr<gpu_reader> gpu;
		if (!m_yw && gpu_codecs::worth_it(codec)) {
			std::shared_ptr<gpu_device> dev = gpu_device::get();
			if (dev) gpu.reset(new gpu_reader(dev));
		}
		IMFSourceReader *r = nullptr;
		if (gpu && !open_reader(api, gpu->device().get(), r).empty()) {
			gpu.reset();
			gpu_codecs::result(codec, false);
		}
		if (!r) {
			error = open_reader(api, nullptr, r);
			if (!error.empty()) return error;
		}
		// a WebM's transparency, when it is asked for
		std::unique_ptr<alpha_decoder> alpha;
		if (m_see && webm && wt.alpha) {
			alpha.reset(new alpha_decoder(std::move(wt)));
			const std::string e = alpha->open(api);
			if (!e.empty()) {
				set_note("its transparency is not decoded (" + e + "): shown opaque");
				alpha.reset();
			}
		}
		bool pass_start = false, ended = false;   // ended: the pass's last sample is read
		uint64_t in_pass = 0, sample_no = 0;       // sample_no: the pass's samples given on, a frame of the file each
		uint64_t skip = 0;                         // those the graphics card gave before it stopped
		double last = 0;
		struct sent_t {
			std::shared_ptr<av_bitmap> f;
			LONGLONG ts;
		};
		std::deque<sent_t> sent;   // on the graphics card, in order
		// the card stops: the processor goes on from the first frame it has not given
		const auto to_processor = [&](const std::string &why) {
			release(r);
			sent.clear();
			gpu_codecs::result(codec, m_on_gpu);
			if (FAILED(gpu->device()->d->GetDeviceRemovedReason())) gpu_device::lost(gpu->device(), why);
			gpu.reset();
			if (m_on_gpu) set_note(why + ": the processor decodes the rest");
			m_on_gpu = false;
			skip = sample_no;
			ended = false;
			return open_reader(api, nullptr, r);
		};
		const auto give = [&](const std::shared_ptr<av_bitmap> &f, LONGLONG ts) {
			if (f && alpha) {
				const std::string e = alpha->apply(api, size_t(sample_no), *f);
				if (!e.empty()) set_note("its transparency stops at frame " + std::to_string(sample_no) + " (" + e + "): opaque after it");
			}
			sample_no++;
			if (!f) return;
			// without the frames kept back (MF_LOW_LATENCY) the frames come in order, but the first few with each
			// other's times
			f->at = double(ts) / 1e7;
			if (in_pass > 0 && f->at <= last && m_fps > 0) f->at = last + 1 / m_fps;
			last = f->at;
			std::lock_guard<std::mutex> lk(m_mu);
			m_q.push_back(item { f, pass_start });
			m_cv.notify_all();
			pass_start = false;
			in_pass++;
		};
		for (;;) {
			if (ended && sent.empty()) {
				if (!m_loop || in_pass == 0) break;
				PROPVARIANT pv;
				PropVariantInit(&pv);
				pv.vt = VT_I8;
				pv.hVal.QuadPart = 0;
				const HRESULT hr = r->SetCurrentPosition(GUID_NULL, pv);
				if (FAILED(hr) && !gpu) break;
				if (alpha) alpha->restart();
				pass_start = true;
				ended = false;
				in_pass = sample_no = skip = 0;
				if (FAILED(hr)) {
					error = to_processor(gpu_hr("the card does not start the video again", hr));
					if (!error.empty()) return error;
				}
			}
			{
				std::unique_lock<std::mutex> lk(m_mu);
				m_cv.wait(lk, [this] { return m_quit || m_q.size() < 4; });
				if (m_quit) break;
			}
			std::string stopped;   // the card's own trouble
			if (!sent.empty()) {
				bool got = false;
				stopped = gpu->take(sent.front().f->px.data(), ended || gpu->sent() == gpu_reader::k_most, got);
				if (got) {
					if (!m_on_gpu) {
						m_on_gpu = true;
						gpu_codecs::result(codec, true);
					}
					give(sent.front().f, sent.front().ts);
					sent.pop_front();
					continue;
				}
			}
			if (stopped.empty()) {
				DWORD flags = 0;
				LONGLONG ts = 0;
				IMFSample *smp = nullptr;
				const HRESULT hr = r->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &smp);
				if (gpu && (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR))) stopped = gpu_hr("the card stops decoding", hr);
				else if (FAILED(hr)) { error = hr_text("the video stops decoding", hr); break; }
				else {
					if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) read_type(r);
					if (smp && gpu) {
						std::shared_ptr<av_bitmap> f = send_frame(*gpu, smp, alpha != nullptr, stopped);
						if (f) sent.push_back(sent_t { f, ts });
					} else if (smp && skip) skip--;
					else if (smp) give(frame_of(smp), ts);
					if (flags & MF_SOURCE_READERF_ERROR) {
						release(smp);
						break;
					}
					ended = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
				}
				release(smp);
			}
			if (!stopped.empty()) {
				error = to_processor(stopped);
				if (!error.empty()) return error;
			}
		}
		release(r);
		return error;
	}

	av_blob m_file;
	std::string m_ext;
	bool m_loop;
	const int m_yw, m_yh;   // the size of the planes asked for; 0: RGB at the video's own
	const bool m_see;       // with its transparency
	mutable std::mutex m_mu;
	std::condition_variable m_cv;
	std::deque<item> m_q;
	bool m_quit = false, m_done = false;
	std::string m_error, m_note;
	std::atomic<double> m_fps { 0.0 }, m_duration { 0.0 };
	double m_file_fps = 0;   // a WebM's DefaultDuration's (0: Windows' reader's rate)
	std::atomic<uint64_t> m_want { 0 };   // the size its frames are shown at, w << 32 | h (0: its own)
	std::atomic<bool> m_on_gpu { false };
	std::shared_ptr<frame_pool> m_pool = std::make_shared<frame_pool>();
	bool m_nv12 = false, m_full = false;   // planes, not RGB; their full range
	std::atomic<int> m_pw { 0 }, m_ph { 0 };
	int m_w = 0, m_h = 0, m_ax = 0, m_ay = 0, m_aw = 0, m_ah = 0;
	LONG m_stride = 0;
};

class mf_video : public av_video {
public:
	explicit mf_video(std::shared_ptr<mf_decoder> d) : m_d(std::move(d)) {}
	~mf_video() override { m_d->quit(); }
	double fps() const override { return m_d->fps(); }
	double duration() const override { return m_d->duration(); }
	void size(int &w, int &h) const override { m_d->size(w, h); }
	std::string note() const override { return m_d->note(); }
	void want(int w, int h) override { m_d->want(w, h); }
	bool on_gpu() const override { return m_d->on_gpu(); }
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms) override
	{
		return m_d->next(frame, pass_start, error, wait_ms);
	}

private:
	std::shared_ptr<mf_decoder> m_d;
};

} // namespace

std::unique_ptr<av_video> av_video::open(const av_blob &file, const std::string &ext, bool loop, int yuv_w, int yuv_h, bool see_through)
{
	if (!file || yuv_w < 0 || yuv_h < 0 || (yuv_w & 1) || (yuv_h & 1) || !yuv_w != !yuv_h) return nullptr;
	auto d = std::make_shared<mf_decoder>(file, ext, loop, yuv_w, yuv_h, see_through);
	mf_decoder::start(d);
	return std::unique_ptr<av_video>(new mf_video(d));
}

bool av_video::wait_all(int ms)
{
	std::unique_lock<std::mutex> lk(g_live_mu);
	const bool none = g_live_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_live == 0; });
	if (none) gpu_device::put_away();
	return none;
}

std::string av_video::gpu() { return gpu_device::name(); }

} // namespace vpmu_proc

#elif !defined(VPMU_PROC_FFMPEG)

// Linux built with FFmpeg's headers: av_video_ffmpeg.cpp. Elsewhere no decoder

namespace vpmu_proc {

std::unique_ptr<av_video> av_video::open(const av_blob &, const std::string &, bool, int, int, bool)
{
	return nullptr;
}

std::string av_video::gpu() { return std::string(); }

bool av_video::wait_all(int)
{
	return true;
}

} // namespace vpmu_proc

#endif
