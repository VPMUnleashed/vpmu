// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - H.264 pictures from the operating system's own decoder. See spike2_h264.h

#include "spike2_h264.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

// ----------------------------------------------------------------------------------------------------
// what every decoder shares: the pictures out, and their buffers

bool spike2_h264::receive(picture &out)
{
	if (m_out.empty()) return false;
	if (out.i420.capacity() && m_spare.size() < 8) m_spare.push_back(std::move(out.i420));
	out = std::move(m_out.front());
	m_out.pop_front();
	return true;
}

spike2_h264::picture &spike2_h264::add(uint32_t w, uint32_t h, int64_t tag)
{
	picture p;
	if (!m_spare.empty()) { p.i420 = std::move(m_spare.back()); m_spare.pop_back(); }
	p.i420.resize(size_t(w) * h + 2 * (size_t((w + 1) / 2) * ((h + 1) / 2)));
	p.width = w;
	p.height = h;
	p.tag = tag;
	m_out.push_back(std::move(p));
	return m_out.back();
}

void spike2_h264::discard()
{
	while (!m_out.empty()) {
		if (m_spare.size() < 8) m_spare.push_back(std::move(m_out.front().i420));
		m_out.pop_front();
	}
}

namespace {

// Copies `rows` rows of `bytes` bytes from a plane `stride` apart into one packed tight
void copy_plane(uint8_t *dst, const uint8_t *src, size_t stride, size_t bytes, size_t rows)
{
	for (size_t r = 0; r < rows; r++) std::memcpy(dst + r * bytes, src + r * stride, bytes);
}

} // anonymous namespace

#if defined(_WIN32)

// ----------------------------------------------------------------------------------------------------
// Windows: Media Foundation's H.264 decoder (msmpeg2vdec.dll), an MFT made with CoCreateInstance and
// fed by hand, in software (no Direct3D device is given it). mfplat.dll's functions are looked up
// at run time: linking them would keep the whole library from loading on a Windows without Media
// Foundation. The GUIDs are written out here (from the Windows SDK's mfapi.h and mfidl.h), so no
// GUID library is linked either.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>

namespace {

constexpr GUID media_subtype(uint32_t fourcc) { return { fourcc, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } }; }
constexpr uint32_t fcc(const char (&s)[5]) { return uint32_t(uint8_t(s[0])) | (uint32_t(uint8_t(s[1])) << 8) | (uint32_t(uint8_t(s[2])) << 16) | (uint32_t(uint8_t(s[3])) << 24); }

constexpr GUID CLSID_H264_DECODER = { 0x62CE7E72, 0x4C71, 0x4d20, { 0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D } }; // CLSID_MSH264DecoderMFT
constexpr GUID IID_TRANSFORM = { 0xbf94c121, 0x5b05, 0x4e6f, { 0x80, 0x00, 0xba, 0x59, 0x89, 0x61, 0x41, 0x4d } };      // IMFTransform
constexpr GUID TYPE_VIDEO = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };        // MFMediaType_Video
constexpr GUID SUBTYPE_H264 = media_subtype(fcc("H264"));
constexpr GUID SUBTYPE_I420 = media_subtype(fcc("I420"));
constexpr GUID SUBTYPE_IYUV = media_subtype(fcc("IYUV"));
constexpr GUID SUBTYPE_NV12 = media_subtype(fcc("NV12"));
constexpr GUID MT_MAJOR_TYPE = { 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
constexpr GUID MT_SUBTYPE = { 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
constexpr GUID MT_FRAME_SIZE = { 0x1652c33d, 0xd6b2, 0x4012, { 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d } };
constexpr GUID MT_DEFAULT_STRIDE = { 0x644b4e48, 0x1e02, 0x4516, { 0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6 } };
constexpr GUID MT_MINIMUM_DISPLAY_APERTURE = { 0xd7388766, 0x18fe, 0x48c6, { 0xa1, 0x77, 0xee, 0x89, 0x48, 0x67, 0xc8, 0xc4 } };
constexpr GUID LOW_LATENCY = { 0x9c27891a, 0xed7a, 0x40e1, { 0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee } };        // MF_LOW_LATENCY

constexpr ULONG MF_VERSION_WIN7 = 0x00020070;  // MF_VERSION for Windows 7 and later

typedef HRESULT(WINAPI *mf_startup_fn)(ULONG, DWORD);
typedef HRESULT(WINAPI *mf_create_sample_fn)(IMFSample **);
typedef HRESULT(WINAPI *mf_create_memory_buffer_fn)(DWORD, IMFMediaBuffer **);
typedef HRESULT(WINAPI *mf_create_media_type_fn)(IMFMediaType **);

struct mf_system
{
	bool ok = false;
	std::string what;
	mf_create_sample_fn create_sample = nullptr;
	mf_create_memory_buffer_fn create_buffer = nullptr;
	mf_create_media_type_fn create_type = nullptr;
};

std::string hex(HRESULT hr)
{
	char b[16];
	std::snprintf(b, sizeof(b), "0x%08lx", static_cast<unsigned long>(hr));
	return b;
}

// COM on a thread that makes a decoder. The machine's own joins the multithreaded apartment and stays
// there until it ends, a clip's leaves it when it is done (spike2_h264::on_thread); a thread already in
// a single-threaded one stays there (the decoder is a free-threaded in-process object: it works from
// either). True: this call joined it
thread_local bool t_com = false;
bool com_on_this_thread()
{
	if (t_com) return false;
	t_com = true;
	return SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
}

const char *const N_EDITION = "on an \"N\" edition of Windows install the Media Feature Pack (Settings > Apps > Optional features)";

const mf_system &mf()
{
	static mf_system s;
	static std::once_flag once;
	std::call_once(once, [] {
		HMODULE lib = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!lib) lib = LoadLibraryW(L"mfplat.dll");
		if (!lib) { s.what = std::string("Windows has no Media Foundation (mfplat.dll): ") + N_EDITION; return; }
		const auto startup = reinterpret_cast<mf_startup_fn>(reinterpret_cast<void *>(GetProcAddress(lib, "MFStartup")));
		s.create_sample = reinterpret_cast<mf_create_sample_fn>(reinterpret_cast<void *>(GetProcAddress(lib, "MFCreateSample")));
		s.create_buffer = reinterpret_cast<mf_create_memory_buffer_fn>(reinterpret_cast<void *>(GetProcAddress(lib, "MFCreateMemoryBuffer")));
		s.create_type = reinterpret_cast<mf_create_media_type_fn>(reinterpret_cast<void *>(GetProcAddress(lib, "MFCreateMediaType")));
		if (!startup || !s.create_sample || !s.create_buffer || !s.create_type) { s.what = "Media Foundation (mfplat.dll) lacks the functions the decoder needs"; return; }
		// process-wide and counted; never shut down here (the machine may start again)
		const HRESULT hr = startup(MF_VERSION_WIN7, MFSTARTUP_LITE);
		if (FAILED(hr)) { s.what = "Media Foundation did not start (" + hex(hr) + ")"; return; }
		// the decoder itself: msmpeg2vdec.dll, which an "N" edition lacks too
		com_on_this_thread();
		IMFTransform *t = nullptr;
		const HRESULT made = CoCreateInstance(CLSID_H264_DECODER, nullptr, CLSCTX_INPROC_SERVER, IID_TRANSFORM, reinterpret_cast<void **>(&t));
		if (FAILED(made) || !t) { s.what = "Windows has no H.264 decoder (Media Foundation's, " + hex(made) + "): " + N_EDITION; return; }
		t->Release();
		s.ok = true;
		s.what = "Windows' Media Foundation H.264 decoder";
	});
	return s;
}

// Whether the process is ending: the decoder's threads are gone then, and releasing it would wait for
// them forever. A decoder still there then is left to the system (spike2_hle_release_gst() lets go of
// them all when the game stops, so none should be)
bool process_ending()
{
	using shutdown_fn = BOOLEAN (WINAPI *)();
	static const shutdown_fn in_progress = reinterpret_cast<shutdown_fn>(
		reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress")));
	return in_progress && in_progress();
}

class mf_decoder final : public spike2_h264
{
public:
	~mf_decoder() override
	{
		if (process_ending()) return;
		release_output();
		if (m_mft) m_mft->Release();
	}

	bool init(bool low_delay)
	{
		const mf_system &sys = mf();
		if (!sys.ok) return false;
		com_on_this_thread();
		if (FAILED(CoCreateInstance(CLSID_H264_DECODER, nullptr, CLSCTX_INPROC_SERVER, IID_TRANSFORM, reinterpret_cast<void **>(&m_mft))) || !m_mft) return false;
		// Baseline: each picture out as soon as it is decoded (else the decoder holds a few back)
		IMFAttributes *attributes = nullptr;
		if (SUCCEEDED(m_mft->GetAttributes(&attributes)) && attributes) {
			attributes->SetUINT32(LOW_LATENCY, low_delay ? TRUE : FALSE);
			attributes->Release();
		}
		if (m_mft->GetStreamIDs(1, &m_in, 1, &m_out_id) != S_OK) m_in = m_out_id = 0; // E_NOTIMPL: fixed, 0 and 0
		IMFMediaType *in = nullptr;
		if (FAILED(sys.create_type(&in)) || !in) return false;
		in->SetGUID(MT_MAJOR_TYPE, TYPE_VIDEO);
		in->SetGUID(MT_SUBTYPE, SUBTYPE_H264);
		const HRESULT hr = m_mft->SetInputType(m_in, in, 0);
		in->Release();
		if (FAILED(hr) || !set_output_type()) return false;
		m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
		m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		return true;
	}

	bool send(const uint8_t *data, size_t size, int64_t tag) override
	{
		const mf_system &sys = mf();
		IMFMediaBuffer *buffer = nullptr;
		IMFSample *sample = nullptr;
		BYTE *p = nullptr;
		bool ok = SUCCEEDED(sys.create_buffer(DWORD(size), &buffer)) && buffer && SUCCEEDED(buffer->Lock(&p, nullptr, nullptr));
		if (ok) {
			std::memcpy(p, data, size);
			buffer->Unlock();
			buffer->SetCurrentLength(DWORD(size));
			ok = SUCCEEDED(sys.create_sample(&sample)) && sample && SUCCEEDED(sample->AddBuffer(buffer));
		}
		if (ok) {
			sample->SetSampleTime(tag);
			HRESULT hr = m_mft->ProcessInput(m_in, sample, 0);
			if (hr == MF_E_NOTACCEPTING) { pull(); hr = m_mft->ProcessInput(m_in, sample, 0); }
			ok = SUCCEEDED(hr);
			if (ok) remember(tag);
		}
		if (sample) sample->Release();
		if (buffer) buffer->Release();
		pull();
		return ok;
	}

	void flush() override
	{
		m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
		m_mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
		pull();
	}

	void reset() override
	{
		discard();
		m_mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
		m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		m_pending.clear();
	}

private:
	IMFTransform *m_mft = nullptr;
	DWORD m_in = 0, m_out_id = 0;
	// The times of the pictures sent and not out yet, earliest first. The decoder's own time on a
	// picture is not to be trusted (a clip's first picture came out with its 39th's, others 1 ns
	// early), so each picture out takes the earliest: they come out in the order shown, which is
	// their times' order. A picture the decoder never gives (a broken one) is let go of in time
	static constexpr size_t MOST_PENDING = 128;
	std::vector<int64_t> m_pending;

	void remember(int64_t tag)
	{
		m_pending.insert(std::upper_bound(m_pending.begin(), m_pending.end(), tag), tag);
		if (m_pending.size() > MOST_PENDING) m_pending.erase(m_pending.begin());
	}
	// the output: its format, the buffer's frame (16-aligned) and the part of it shown
	GUID m_subtype = {};
	UINT32 m_w = 0, m_h = 0, m_stride = 0;
	UINT32 m_crop_x = 0, m_crop_y = 0, m_crop_w = 0, m_crop_h = 0;
	bool m_provides = false;
	IMFSample *m_out_sample = nullptr;
	IMFMediaBuffer *m_out_buffer = nullptr;

	void release_output()
	{
		if (m_out_sample) m_out_sample->Release();
		if (m_out_buffer) m_out_buffer->Release();
		m_out_sample = nullptr;
		m_out_buffer = nullptr;
	}

	// Picks the output type: I420 as the game wants it, or NV12 (taken apart here). Again after a
	// stream change, when the decoder has the stream's size
	bool set_output_type()
	{
		IMFMediaType *pick = nullptr;
		int rank = 99;
		for (DWORD i = 0; ; i++) {
			IMFMediaType *t = nullptr;
			if (FAILED(m_mft->GetOutputAvailableType(m_out_id, i, &t)) || !t) break;
			GUID sub = {};
			t->GetGUID(MT_SUBTYPE, &sub);
			const int r = sub == SUBTYPE_I420 ? 0 : sub == SUBTYPE_IYUV ? 1 : sub == SUBTYPE_NV12 ? 2 : 99;
			if (r < rank) { if (pick) pick->Release(); pick = t; rank = r; }
			else t->Release();
		}
		if (!pick) return false;
		const HRESULT hr = m_mft->SetOutputType(m_out_id, pick, 0);
		m_subtype = {};
		pick->GetGUID(MT_SUBTYPE, &m_subtype);
		UINT64 size = 0;
		pick->GetUINT64(MT_FRAME_SIZE, &size);
		m_w = UINT32(size >> 32);
		m_h = UINT32(size);
		UINT32 stride = 0;
		m_stride = SUCCEEDED(pick->GetUINT32(MT_DEFAULT_STRIDE, &stride)) && int32_t(stride) > 0 ? stride : m_w;
		MFVideoArea area = {};
		if (SUCCEEDED(pick->GetBlob(MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&area), sizeof(area), nullptr)) && area.Area.cx > 0 && area.Area.cy > 0) {
			m_crop_x = UINT32(std::max<int>(0, area.OffsetX.value));
			m_crop_y = UINT32(std::max<int>(0, area.OffsetY.value));
			m_crop_w = UINT32(area.Area.cx);
			m_crop_h = UINT32(area.Area.cy);
		} else {
			m_crop_x = m_crop_y = 0;
			m_crop_w = m_w;
			m_crop_h = m_h;
		}
		pick->Release();
		if (FAILED(hr)) return false;
		// a sample for the decoder to write into (it gives its own only with Direct3D)
		release_output();
		MFT_OUTPUT_STREAM_INFO info = {};
		m_mft->GetOutputStreamInfo(m_out_id, &info);
		m_provides = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
		if (!m_provides) {
			const mf_system &sys = mf();
			const DWORD bytes = std::max<DWORD>(info.cbSize, DWORD(size_t(m_stride) * m_h * 3 / 2));
			if (FAILED(sys.create_buffer(bytes, &m_out_buffer)) || FAILED(sys.create_sample(&m_out_sample)) || FAILED(m_out_sample->AddBuffer(m_out_buffer))) {
				release_output();
				return false;
			}
		}
		return true;
	}

	// Every picture the decoder has ready
	void pull()
	{
		for (int guard = 0; guard < 64; guard++) {
			MFT_OUTPUT_DATA_BUFFER out = {};
			out.dwStreamID = m_out_id;
			if (!m_provides) {
				if (!m_out_sample) return;
				m_out_buffer->SetCurrentLength(0);
				out.pSample = m_out_sample;
			}
			DWORD status = 0;
			const HRESULT hr = m_mft->ProcessOutput(0, 1, &out, &status);
			if (out.pEvents) out.pEvents->Release();
			if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
				if (m_provides && out.pSample) out.pSample->Release();
				if (!set_output_type()) return;
				continue;
			}
			if (FAILED(hr)) return; // MF_E_TRANSFORM_NEED_MORE_INPUT: nothing more now
			if (out.pSample) take(out.pSample);
			if (m_provides && out.pSample) out.pSample->Release();
		}
	}

	void take(IMFSample *sample)
	{
		LONGLONG time = 0;
		int64_t tag = SUCCEEDED(sample->GetSampleTime(&time)) ? int64_t(time) : -1;
		if (!m_pending.empty()) {
			tag = m_pending.front();
			m_pending.erase(m_pending.begin());
		}
		IMFMediaBuffer *buffer = nullptr;
		if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer) return;
		BYTE *p = nullptr;
		DWORD length = 0;
		if (SUCCEEDED(buffer->Lock(&p, nullptr, &length))) {
			const size_t stride = m_stride, luma = stride * m_h;
			const bool nv12 = m_subtype == SUBTYPE_NV12;
			const size_t need = luma + (nv12 ? stride * ((m_h + 1) / 2) : 2 * (stride / 2) * ((m_h + 1) / 2));
			const uint32_t w = std::min(m_crop_w, m_w - std::min(m_crop_x, m_w)), h = std::min(m_crop_h, m_h - std::min(m_crop_y, m_h));
			if (length >= need && w && h) {
				picture &o = add(w, h, tag);
				const size_t cw = (w + 1) / 2, ch = (h + 1) / 2;
				uint8_t *y = o.i420.data(), *u = y + size_t(w) * h, *v = u + cw * ch;
				copy_plane(y, p + size_t(m_crop_y) * stride + m_crop_x, stride, w, h);
				const uint8_t *chroma = p + luma;
				if (nv12) {
					const uint8_t *src = chroma + size_t(m_crop_y / 2) * stride + (m_crop_x & ~1u);
					for (size_t r = 0; r < ch; r++)
						for (size_t c = 0; c < cw; c++) {
							u[r * cw + c] = src[r * stride + 2 * c];
							v[r * cw + c] = src[r * stride + 2 * c + 1];
						}
				} else {
					const size_t cs = stride / 2, plane = cs * ((m_h + 1) / 2), at = size_t(m_crop_y / 2) * cs + m_crop_x / 2;
					copy_plane(u, chroma + at, cs, cw, ch);
					copy_plane(v, chroma + plane + at, cs, cw, ch);
				}
			}
			buffer->Unlock();
		}
		buffer->Release();
	}
};

bool system_available(std::string &what)
{
	what = mf().what;
	// the machine's thread asks when its first clip opens: it stays in COM from then on, so COM does not
	// end and start again with each clip's thread
	if (mf().ok) com_on_this_thread();
	return mf().ok;
}

bool system_join() { return com_on_this_thread(); }
void system_leave() { CoUninitialize(); t_com = false; }
bool system_ending() { return process_ending(); }

std::unique_ptr<spike2_h264> system_create(bool low_delay)
{
	if (!mf().ok) return nullptr;
	auto d = std::make_unique<mf_decoder>();
	if (!d->init(low_delay)) return nullptr;
	return d;
}

} // anonymous namespace

#elif defined(__linux__) || defined(__APPLE__)

// ----------------------------------------------------------------------------------------------------
// Linux and macOS: FFmpeg's libavcodec, opened with dlopen. Nothing of FFmpeg is needed to build: its
// functions are looked up by name, and the few fields read and written - the start of AVPacket and
// AVFrame, which no FFmpeg from 4 (2018) to 9 has changed - by their offsets on a 64-bit system.
// The packet's are checked against av_new_packet() when the library is opened, the frame's on each
// picture (its size and format must make sense).
//
// Which libavcodec: one the process has loaded already (VPX standalone links its own: beside its
// program on Linux, in its bundle's Frameworks on macOS), else one in those places, else the
// system's newest (macOS has none of its own: Homebrew's). Its H.264 decoder is FFmpeg's own
// ("h264"), else the OpenH264 wrapper ("libopenh264", e.g. Fedora's libavcodec-free with Cisco's
// openh264 package).

#include <cerrno>
#include <dlfcn.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <link.h>
#endif

namespace {

constexpr int OLDEST_MAJOR = 58, NEWEST_MAJOR = 66;  // libavcodec 58 = FFmpeg 4.0, 63 = FFmpeg 9
constexpr int64_t NO_PTS = INT64_MIN;                // AV_NOPTS_VALUE
constexpr int ERROR_AGAIN = -EAGAIN;                 // AVERROR(EAGAIN): -11 on Linux, -35 on macOS

// AVPacket: buf, pts, dts, data, size
constexpr size_t PKT_BUF = 0, PKT_PTS = 8, PKT_DTS = 16, PKT_DATA = 24, PKT_SIZE = 32;
// AVFrame: data[8], linesize[8], extended_data, width, height, nb_samples, format, (key_frame,)
// pict_type, sample_aspect_ratio, pts - FFmpeg 8 dropped key_frame, and pts stays at 136 either way
constexpr size_t FRAME_DATA = 0, FRAME_LINESIZE = 64, FRAME_WIDTH = 104, FRAME_HEIGHT = 108, FRAME_FORMAT = 116, FRAME_PTS = 136;
constexpr size_t INPUT_PADDING = 64;                 // AV_INPUT_BUFFER_PADDING_SIZE

template <typename T> T field(const void *base, size_t at) { T v; std::memcpy(&v, static_cast<const uint8_t *>(base) + at, sizeof(T)); return v; }
template <typename T> void set_field(void *base, size_t at, T v) { std::memcpy(static_cast<uint8_t *>(base) + at, &v, sizeof(T)); }

struct av_system
{
	bool ok = false;
	std::string what;
	void *lib = nullptr;
	const void *codec = nullptr;
	int yuv420p = -1, yuvj420p = -1, nv12 = -1;
	void *(*alloc_context3)(const void *) = nullptr;
	int (*open2)(void *, const void *, void **) = nullptr;
	void (*free_context)(void **) = nullptr;
	int (*send_packet)(void *, const void *) = nullptr;
	int (*receive_frame)(void *, void *) = nullptr;
	void (*flush_buffers)(void *) = nullptr;
	void *(*packet_alloc)() = nullptr;
	void (*packet_free)(void **) = nullptr;
	int (*new_packet)(void *, int) = nullptr;
	void (*packet_unref)(void *) = nullptr;
	void *(*frame_alloc)() = nullptr;
	void (*frame_free)(void **) = nullptr;
	void (*frame_unref)(void *) = nullptr;
	int (*opt_set)(void *, const char *, const char *, int) = nullptr;
};

template <typename F> bool sym(void *lib, const char *name, F &out)
{
	out = reinterpret_cast<F>(dlsym(lib, name));
	return out != nullptr;
}

#if defined(__APPLE__)

// The libavcodec files to try, in order
std::vector<std::string> candidates()
{
	std::vector<std::string> out;
	auto add_from = [&out](const std::string &folder) {
		for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) {
			const std::string path = folder + "/libavcodec." + std::to_string(major) + ".dylib";
			if (access(path.c_str(), F_OK) == 0) out.push_back(path);
		}
	};
	// loaded already
	for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++) {
		const char *name = _dyld_get_image_name(i);
		const char *base = name ? std::strrchr(name, '/') : nullptr;
		if (base && std::strncmp(base + 1, "libavcodec.", 11) == 0) out.push_back(name);
	}
	// in the program's bundle (VPX keeps its FFmpeg there), or beside the program
	char exe[4096];
	uint32_t size = sizeof(exe);
	if (_NSGetExecutablePath(exe, &size) == 0) {
		if (char *slash = std::strrchr(exe, '/')) {
			*slash = 0;
			add_from(std::string(exe) + "/../Frameworks");
			add_from(exe);
		}
	}
	// Homebrew's: on Apple silicon, on Intel
	add_from("/opt/homebrew/lib");
	add_from("/usr/local/lib");
	return out;
}

const char *const NONE_FOUND = "no FFmpeg libavcodec (libavcodec.58.dylib to .66) in the program's bundle or from Homebrew";

#else

// The libavcodec files to try, in order
std::vector<std::string> candidates()
{
	std::vector<std::string> out;
	// loaded already
	dl_iterate_phdr([](dl_phdr_info *info, size_t, void *data) {
		const char *name = info->dlpi_name;
		const char *base = name ? std::strrchr(name, '/') : nullptr;
		if (base && std::strncmp(base + 1, "libavcodec.so", 13) == 0) static_cast<std::vector<std::string> *>(data)->push_back(name);
		return 0;
	}, &out);
	// beside the program (VPX standalone keeps its FFmpeg there)
	char exe[4096];
	const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0) {
		exe[n] = 0;
		if (char *slash = std::strrchr(exe, '/')) {
			*slash = 0;
			for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) {
				const std::string path = std::string(exe) + "/libavcodec.so." + std::to_string(major);
				if (access(path.c_str(), F_OK) == 0) out.push_back(path);
			}
		}
	}
	// the system's
	for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back("libavcodec.so." + std::to_string(major));
	out.push_back("libavcodec.so");
	return out;
}

const char *const NONE_FOUND = "no FFmpeg libavcodec (libavcodec.so.58 to .66) on this system: install your distribution's FFmpeg libraries";

#endif

// Takes one libavcodec, if it has all this needs and an H.264 decoder; else why not
bool try_library(av_system &s, void *lib, std::string &why)
{
	unsigned (*codec_version)() = nullptr;
	const void *(*find_by_name)(const char *) = nullptr;
	int (*get_pix_fmt)(const char *) = nullptr;
	if (!sym(lib, "avcodec_version", codec_version) || !sym(lib, "avcodec_find_decoder_by_name", find_by_name) ||
		!sym(lib, "avcodec_alloc_context3", s.alloc_context3) || !sym(lib, "avcodec_open2", s.open2) ||
		!sym(lib, "avcodec_free_context", s.free_context) || !sym(lib, "avcodec_send_packet", s.send_packet) ||
		!sym(lib, "avcodec_receive_frame", s.receive_frame) || !sym(lib, "avcodec_flush_buffers", s.flush_buffers) ||
		!sym(lib, "av_packet_alloc", s.packet_alloc) || !sym(lib, "av_packet_free", s.packet_free) ||
		!sym(lib, "av_new_packet", s.new_packet) || !sym(lib, "av_packet_unref", s.packet_unref) ||
		// libavutil's, found through libavcodec's own dependency
		!sym(lib, "av_frame_alloc", s.frame_alloc) || !sym(lib, "av_frame_free", s.frame_free) ||
		!sym(lib, "av_frame_unref", s.frame_unref) || !sym(lib, "av_opt_set", s.opt_set) || !sym(lib, "av_get_pix_fmt", get_pix_fmt)) {
		why = "it lacks functions this needs";
		return false;
	}
	const int major = int(codec_version() >> 16);
	if (major < OLDEST_MAJOR || major > NEWEST_MAJOR) { why = "libavcodec " + std::to_string(major) + " is not one of 58 to 66 (FFmpeg 4 to 9)"; return false; }
	// the packet's fields where this puts them
	void *pkt = s.packet_alloc();
	bool layout = false;
	if (pkt && s.new_packet(pkt, 100) == 0) {
		layout = field<int>(pkt, PKT_SIZE) == 100 && field<void *>(pkt, PKT_DATA) && field<void *>(pkt, PKT_BUF) &&
			field<int64_t>(pkt, PKT_PTS) == NO_PTS && field<int64_t>(pkt, PKT_DTS) == NO_PTS;
		s.packet_unref(pkt);
	}
	if (pkt) s.packet_free(&pkt);
	if (!layout) { why = "its AVPacket is not laid out as FFmpeg 4 to 9 lay it out"; return false; }
	s.codec = find_by_name("h264");
	if (!s.codec) s.codec = find_by_name("libopenh264");
	if (!s.codec) { why = "it has no H.264 decoder (a build without patented codecs)"; return false; }
	s.yuv420p = get_pix_fmt("yuv420p");
	s.yuvj420p = get_pix_fmt("yuvj420p");
	s.nv12 = get_pix_fmt("nv12");
	return true;
}

const av_system &av()
{
	static av_system s;
	static std::once_flag once;
	std::call_once(once, [] {
		if (sizeof(void *) != 8) { s.what = "libavcodec is used on 64-bit systems only"; return; }
		std::string tried;
		for (const std::string &name : candidates()) {
			void *lib = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!lib) continue;
			std::string why;
			if (try_library(s, lib, why)) {
				s.lib = lib;
				Dl_info info = {};
				std::string path = name;
				if (dladdr(reinterpret_cast<void *>(s.open2), &info) && info.dli_fname) path = info.dli_fname;
				const char *decoder = *static_cast<const char *const *>(s.codec); // AVCodec's first field: its name
				s.ok = true;
				s.what = "FFmpeg's libavcodec (" + path + "), decoder " + (decoder ? decoder : "?");
				return;
			}
			tried += (tried.empty() ? "" : "; ") + name + ": " + why;
			dlclose(lib);
		}
		s.what = tried.empty()
			? NONE_FOUND
			: "no usable FFmpeg libavcodec (" + tried + "): install FFmpeg libraries with H.264";
	});
	return s;
}

class av_decoder final : public spike2_h264
{
public:
	~av_decoder() override
	{
		const av_system &a = av();
		if (m_frame) a.frame_free(&m_frame);
		if (m_pkt) {
			clear_packet();
			a.packet_free(&m_pkt);
		}
		if (m_ctx) a.free_context(&m_ctx);
	}

	bool init(bool low_delay)
	{
		const av_system &a = av();
		if (!a.ok) return false;
		m_ctx = a.alloc_context3(a.codec);
		m_pkt = a.packet_alloc();
		m_frame = a.frame_alloc();
		if (!m_ctx || !m_pkt || !m_frame) return false;
		// one thread: pictures in step with what is fed (frame threads hold some back)
		a.opt_set(m_ctx, "threads", "1", 0);
		// Baseline: each picture out as soon as it is decoded
		if (low_delay) a.opt_set(m_ctx, "flags", "+low_delay", 0);
		return a.open2(m_ctx, a.codec, nullptr) >= 0;
	}

	bool send(const uint8_t *data, size_t size, int64_t tag) override
	{
		const av_system &a = av();
		if (m_draining) return false;
		// the decoder reads a little past the end: the bytes, then zeros
		m_bytes.assign(data, data + size);
		m_bytes.resize(size + INPUT_PADDING, 0);
		set_field<void *>(m_pkt, PKT_BUF, nullptr); // not counted: the decoder takes a copy
		set_field<int64_t>(m_pkt, PKT_PTS, tag);
		set_field<int64_t>(m_pkt, PKT_DTS, NO_PTS);
		set_field<void *>(m_pkt, PKT_DATA, m_bytes.data());
		set_field<int>(m_pkt, PKT_SIZE, int(size));
		int r = a.send_packet(m_ctx, m_pkt);
		if (r == ERROR_AGAIN) { pull(); r = a.send_packet(m_ctx, m_pkt); }
		clear_packet();
		pull();
		return r >= 0;
	}

	void flush() override
	{
		if (!m_draining) {
			av().send_packet(m_ctx, nullptr);
			m_draining = true;
		}
		pull();
	}

	void reset() override
	{
		discard();
		av().flush_buffers(m_ctx);
		m_draining = false;
	}

private:
	void *m_ctx = nullptr, *m_pkt = nullptr, *m_frame = nullptr;
	bool m_draining = false;
	std::vector<uint8_t> m_bytes;

	void clear_packet()
	{
		set_field<void *>(m_pkt, PKT_DATA, nullptr);
		set_field<int>(m_pkt, PKT_SIZE, 0);
	}

	void pull()
	{
		const av_system &a = av();
		while (a.receive_frame(m_ctx, m_frame) == 0) {
			take();
			a.frame_unref(m_frame);
		}
	}

	void take()
	{
		const av_system &a = av();
		const int w = field<int>(m_frame, FRAME_WIDTH), h = field<int>(m_frame, FRAME_HEIGHT), format = field<int>(m_frame, FRAME_FORMAT);
		const uint8_t *plane[3];
		int stride[3];
		for (int i = 0; i < 3; i++) {
			plane[i] = field<const uint8_t *>(m_frame, FRAME_DATA + 8 * i);
			stride[i] = field<int>(m_frame, FRAME_LINESIZE + 4 * i);
		}
		const bool nv12 = format == a.nv12;
		const bool planar = format == a.yuv420p || format == a.yuvj420p;
		// what does not make sense is dropped (a decoder giving another format, or a frame laid out
		// otherwise than this reads it)
		if ((!planar && !nv12) || w <= 0 || h <= 0 || w > 16384 || h > 16384 || !plane[0] || !plane[1] || stride[0] < w || stride[1] <= 0) return;
		if (planar && (!plane[2] || stride[2] <= 0)) return;
		const int64_t tag = field<int64_t>(m_frame, FRAME_PTS);
		picture &o = add(uint32_t(w), uint32_t(h), tag == NO_PTS ? -1 : tag);
		const size_t cw = size_t(w + 1) / 2, ch = size_t(h + 1) / 2;
		uint8_t *y = o.i420.data(), *u = y + size_t(w) * h, *v = u + cw * ch;
		copy_plane(y, plane[0], size_t(stride[0]), size_t(w), size_t(h));
		if (planar) {
			copy_plane(u, plane[1], size_t(stride[1]), cw, ch);
			copy_plane(v, plane[2], size_t(stride[2]), cw, ch);
		} else {
			for (size_t r = 0; r < ch; r++)
				for (size_t c = 0; c < cw; c++) {
					u[r * cw + c] = plane[1][r * stride[1] + 2 * c];
					v[r * cw + c] = plane[1][r * stride[1] + 2 * c + 1];
				}
		}
	}
};

bool system_available(std::string &what)
{
	what = av().what;
	return av().ok;
}

bool system_join() { return false; }
void system_leave() {}
bool system_ending() { return false; }

std::unique_ptr<spike2_h264> system_create(bool low_delay)
{
	if (!av().ok) return nullptr;
	auto d = std::make_unique<av_decoder>();
	if (!d->init(low_delay)) return nullptr;
	return d;
}

} // anonymous namespace

#else

// ----------------------------------------------------------------------------------------------------
// elsewhere: no decoder yet

namespace {

bool system_available(std::string &what)
{
	what = "no H.264 decoder on this system (Windows', Linux's and macOS's are used)";
	return false;
}

bool system_join() { return false; }
void system_leave() {}
bool system_ending() { return false; }

std::unique_ptr<spike2_h264> system_create(bool)
{
	return nullptr;
}

} // anonymous namespace

#endif

// ----------------------------------------------------------------------------------------------------
// SPIKE2_H264=off: as a system without a decoder (to try that path, or to do without a broken one)

namespace {

bool switched_off(std::string &why)
{
	const char *v = std::getenv("SPIKE2_H264");
	if (!v || std::strcmp(v, "off") != 0) return false;
	why = "SPIKE2_H264=off: the system's H.264 decoder is not used";
	return true;
}

} // anonymous namespace

spike2_h264::on_thread::on_thread() : m_joined(system_join()) {}
spike2_h264::on_thread::~on_thread() { if (m_joined) system_leave(); }
bool spike2_h264::process_ending() { return system_ending(); }

bool spike2_h264::available(std::string &what)
{
	return !switched_off(what) && system_available(what);
}

std::unique_ptr<spike2_h264> spike2_h264::create(bool low_delay)
{
	std::string why;
	return switched_off(why) ? nullptr : system_create(low_delay);
}
