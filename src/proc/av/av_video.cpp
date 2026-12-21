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

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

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
	bool ok = false;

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
	}
	template <class F> static bool find(HMODULE lib, const char *name, F &f)
	{
		f = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(lib, name)));
		return f != nullptr;
	}
};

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

class mf_decoder {
public:
	mf_decoder(const av_blob &file, const std::string &ext, bool loop) : m_file(file), m_ext(ext), m_loop(loop) {}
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
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error)
	{
		std::lock_guard<std::mutex> lk(m_mu);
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

private:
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
		else m_stride = LONG(w) * 4;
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
		UINT32 num = 0, den = 0;
		if (SUCCEEDED(MFGetAttributeRatio(t, MF_MT_FRAME_RATE, &num, &den)) && num && den) m_fps = double(num) / den;
		t->Release();
		return m_w > 0 && m_h > 0 && m_aw > 0 && m_ah > 0;
	}

	std::shared_ptr<av_bitmap> frame_of(IMFSample *s)
	{
		IMFMediaBuffer *buf = nullptr;
		if (FAILED(s->ConvertToContiguousBuffer(&buf))) return nullptr;
		auto bm = std::make_shared<av_bitmap>();
		bm->w = m_aw;
		bm->h = m_ah;
		bm->opaque = true;
		bm->px.resize(size_t(m_aw) * size_t(m_ah));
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
			if (uint64_t(pitch < 0 ? -pitch : pitch) * uint64_t(m_h) > len) scan0 = nullptr;
		}
		if (scan0) {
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

	std::string decode(const mf_api &api)
	{
		IMFByteStream *bs = nullptr;
		IMFAttributes *a = nullptr, *ba = nullptr;
		IMFSourceReader *r = nullptr;
		IMFMediaType *t = nullptr;
		std::string error;
		mem_stream *s = new mem_stream(m_file);
		HRESULT hr = api.create_byte_stream(s, &bs);
		s->Release();
		if (FAILED(hr)) return hr_text("no byte stream for the video", hr);
		if (SUCCEEDED(bs->QueryInterface(IID_PPV_ARGS(&ba)))) {
			ba->SetString(MF_BYTESTREAM_CONTENT_TYPE, m_ext == "avi" ? L"video/avi" : m_ext == "mov" ? L"video/quicktime" : L"video/mp4");
			release(ba);
		}
		api.create_attributes(&a, 2);
		if (a) a->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
		hr = api.create_source_reader(bs, a, &r);
		release(a);
		release(bs);
		if (FAILED(hr)) return hr_text("the video cannot be opened", hr);
		r->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
		r->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);
		hr = api.create_media_type(&t);
		if (FAILED(hr)) {
			r->Release();
			return hr_text("no output format for the video", hr);
		}
		t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
		t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
		hr = r->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, t);
		release(t);
		if (FAILED(hr) || !read_type(r)) {
			r->Release();
			return hr_text("the video does not decode to RGB", hr);
		}
		bool pass_start = false;
		uint64_t in_pass = 0;
		for (;;) {
			{
				std::unique_lock<std::mutex> lk(m_mu);
				m_cv.wait(lk, [this] { return m_quit || m_q.size() < 4; });
				if (m_quit) break;
			}
			DWORD flags = 0;
			LONGLONG ts = 0;
			IMFSample *smp = nullptr;
			hr = r->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &smp);
			if (FAILED(hr)) { error = hr_text("the video stops decoding", hr); break; }
			if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) read_type(r);
			if (smp) {
				std::shared_ptr<av_bitmap> f = frame_of(smp);
				smp->Release();
				if (f) {
					std::lock_guard<std::mutex> lk(m_mu);
					m_q.push_back(item { f, pass_start });
					pass_start = false;
					in_pass++;
				}
			}
			if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
				if (!(flags & MF_SOURCE_READERF_ERROR) && m_loop && in_pass > 0) {
					PROPVARIANT pv;
					PropVariantInit(&pv);
					pv.vt = VT_I8;
					pv.hVal.QuadPart = 0;
					hr = r->SetCurrentPosition(GUID_NULL, pv);
					if (FAILED(hr)) break;
					pass_start = true;
					in_pass = 0;
					continue;
				}
				break;
			}
		}
		r->Release();
		return error;
	}

	av_blob m_file;
	std::string m_ext;
	bool m_loop;
	std::mutex m_mu;
	std::condition_variable m_cv;
	std::deque<item> m_q;
	bool m_quit = false, m_done = false;
	std::string m_error;
	std::atomic<double> m_fps { 0.0 };
	int m_w = 0, m_h = 0, m_ax = 0, m_ay = 0, m_aw = 0, m_ah = 0;
	LONG m_stride = 0;
};

class mf_video : public av_video {
public:
	explicit mf_video(std::shared_ptr<mf_decoder> d) : m_d(std::move(d)) {}
	~mf_video() override { m_d->quit(); }
	double fps() const override { return m_d->fps(); }
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error) override { return m_d->next(frame, pass_start, error); }

private:
	std::shared_ptr<mf_decoder> m_d;
};

} // namespace

std::unique_ptr<av_video> av_video::open(const av_blob &file, const std::string &ext, bool loop)
{
	if (!file) return nullptr;
	auto d = std::make_shared<mf_decoder>(file, ext, loop);
	mf_decoder::start(d);
	return std::unique_ptr<av_video>(new mf_video(d));
}

bool av_video::wait_all(int ms)
{
	std::unique_lock<std::mutex> lk(g_live_mu);
	return g_live_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_live == 0; });
}

} // namespace vpmu_proc

#else

namespace vpmu_proc {

std::unique_ptr<av_video> av_video::open(const av_blob &, const std::string &, bool)
{
	return nullptr;   // the maker's own display program draws there
}

bool av_video::wait_all(int)
{
	return true;
}

} // namespace vpmu_proc

#endif
