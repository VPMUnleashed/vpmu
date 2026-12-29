// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the video decoder (av_video.h) on Linux, FFmpeg's. Its libraries are looked up when the
// first video plays (libavformat, libavcodec, libavutil and libswscale of the major versions built against: FFmpeg
// 7.x's), so VPMU's library loads without them and a system that has none plays no videos (a video then says why).
// The file is read where its bytes lie, through a stream of our own; the frames come as Media Foundation's do on
// Windows (av_video.cpp): 0xFFRRGGBB at the picture's own size, or I420 planes at the size asked for. A WebM's
// transparency (AlphaMode 1) is decoded by libvpx's decoders, for FFmpeg's own VP8 and VP9 ones leave it out: such a
// video's RGB frames are premultiplied ARGB, as on Windows.

#include "av_video.h"
#include "av_draw.h"

#if defined(VPMU_PROC_FFMPEG) && !defined(_WIN32)

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace vpmu_proc {

namespace {

#define VPMU_FF_STR2(x) #x
#define VPMU_FF_STR(x) VPMU_FF_STR2(x)
#define VPMU_FF_LIB(name, major) "lib" name ".so." VPMU_FF_STR(major)

// FFmpeg's functions, looked up when the first video plays: by the libraries' names with the major version the
// headers are of, and that version checked again
struct ff_api {
#define VPMU_FF_FN(f) decltype(&::f) f = nullptr
	VPMU_FF_FN(avutil_version);
	VPMU_FF_FN(av_malloc);
	VPMU_FF_FN(av_freep);
	VPMU_FF_FN(av_strerror);
	VPMU_FF_FN(av_frame_alloc);
	VPMU_FF_FN(av_frame_free);
	VPMU_FF_FN(av_frame_unref);
	VPMU_FF_FN(av_dict_get);
	VPMU_FF_FN(avcodec_version);
	VPMU_FF_FN(avcodec_find_decoder_by_name);
	VPMU_FF_FN(avcodec_alloc_context3);
	VPMU_FF_FN(avcodec_free_context);
	VPMU_FF_FN(avcodec_parameters_to_context);
	VPMU_FF_FN(avcodec_open2);
	VPMU_FF_FN(avcodec_send_packet);
	VPMU_FF_FN(avcodec_receive_frame);
	VPMU_FF_FN(avcodec_flush_buffers);
	VPMU_FF_FN(av_packet_alloc);
	VPMU_FF_FN(av_packet_free);
	VPMU_FF_FN(av_packet_unref);
	VPMU_FF_FN(avformat_version);
	VPMU_FF_FN(avformat_alloc_context);
	VPMU_FF_FN(avformat_open_input);
	VPMU_FF_FN(avformat_find_stream_info);
	VPMU_FF_FN(avformat_close_input);
	VPMU_FF_FN(av_find_best_stream);
	VPMU_FF_FN(av_read_frame);
	VPMU_FF_FN(av_seek_frame);
	VPMU_FF_FN(avio_alloc_context);
	VPMU_FF_FN(avio_context_free);
	VPMU_FF_FN(swscale_version);
	VPMU_FF_FN(sws_getContext);
	VPMU_FF_FN(sws_freeContext);
	VPMU_FF_FN(sws_scale);
	VPMU_FF_FN(sws_setColorspaceDetails);
	VPMU_FF_FN(sws_getCoefficients);
#undef VPMU_FF_FN
	bool ok = false;
	std::string error;   // why not

	static const ff_api &get()
	{
		static const ff_api api;
		return api;
	}

private:
	ff_api()
	{
		static const char *const names[4] = { VPMU_FF_LIB("avutil", LIBAVUTIL_VERSION_MAJOR), VPMU_FF_LIB("swscale", LIBSWSCALE_VERSION_MAJOR),
			VPMU_FF_LIB("avcodec", LIBAVCODEC_VERSION_MAJOR), VPMU_FF_LIB("avformat", LIBAVFORMAT_VERSION_MAJOR) };
		void *lib[4] = {};
		for (int i = 0; i < 4; i++) {
			// never closed: the decoders' threads may outlive any one video
			lib[i] = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
			if (!lib[i]) {
				const char *why = dlerror();
				error = std::string("this system has no FFmpeg 7 to decode videos with (") + (why ? why : names[i])
					+ "; its libavformat, libavcodec, libavutil and libswscale packages add it)";
				return;
			}
		}
		void *util = lib[0], *sws = lib[1], *codec = lib[2], *format = lib[3];
		const bool found = find(util, "avutil_version", avutil_version) && find(util, "av_malloc", av_malloc) && find(util, "av_freep", av_freep)
			&& find(util, "av_strerror", av_strerror) && find(util, "av_frame_alloc", av_frame_alloc) && find(util, "av_frame_free", av_frame_free)
			&& find(util, "av_frame_unref", av_frame_unref) && find(util, "av_dict_get", av_dict_get)
			&& find(codec, "avcodec_find_decoder_by_name", avcodec_find_decoder_by_name)
			&& find(codec, "avcodec_version", avcodec_version) && find(codec, "avcodec_alloc_context3", avcodec_alloc_context3)
			&& find(codec, "avcodec_free_context", avcodec_free_context) && find(codec, "avcodec_parameters_to_context", avcodec_parameters_to_context)
			&& find(codec, "avcodec_open2", avcodec_open2) && find(codec, "avcodec_send_packet", avcodec_send_packet)
			&& find(codec, "avcodec_receive_frame", avcodec_receive_frame) && find(codec, "avcodec_flush_buffers", avcodec_flush_buffers)
			&& find(codec, "av_packet_alloc", av_packet_alloc) && find(codec, "av_packet_free", av_packet_free)
			&& find(codec, "av_packet_unref", av_packet_unref)
			&& find(format, "avformat_version", avformat_version) && find(format, "avformat_alloc_context", avformat_alloc_context)
			&& find(format, "avformat_open_input", avformat_open_input) && find(format, "avformat_find_stream_info", avformat_find_stream_info)
			&& find(format, "avformat_close_input", avformat_close_input) && find(format, "av_find_best_stream", av_find_best_stream)
			&& find(format, "av_read_frame", av_read_frame) && find(format, "av_seek_frame", av_seek_frame)
			&& find(format, "avio_alloc_context", avio_alloc_context) && find(format, "avio_context_free", avio_context_free)
			&& find(sws, "swscale_version", swscale_version) && find(sws, "sws_getContext", sws_getContext)
			&& find(sws, "sws_freeContext", sws_freeContext) && find(sws, "sws_scale", sws_scale)
			&& find(sws, "sws_setColorspaceDetails", sws_setColorspaceDetails) && find(sws, "sws_getCoefficients", sws_getCoefficients);
		if (!found) {
			error = "this system's FFmpeg libraries lack a function VPMU's decoder calls";
			return;
		}
		// the name says the major version; a library that says otherwise is not one the headers describe
		const unsigned got[4] = { avutil_version() >> 16, swscale_version() >> 16, avcodec_version() >> 16, avformat_version() >> 16 };
		const unsigned want[4] = { LIBAVUTIL_VERSION_MAJOR, LIBSWSCALE_VERSION_MAJOR, LIBAVCODEC_VERSION_MAJOR, LIBAVFORMAT_VERSION_MAJOR };
		for (int i = 0; i < 4; i++) {
			if (got[i] != want[i]) {
				error = std::string(names[i]) + " is of version " + std::to_string(got[i]) + ", not " + std::to_string(want[i]) + " as VPMU was built for";
				return;
			}
		}
		ok = true;
	}
	template <class F> static bool find(void *lib, const char *name, F &f)
	{
		f = reinterpret_cast<F>(dlsym(lib, name));
		return f != nullptr;
	}
};

// swscale writes whole vectors: past the end of a picture whose width is no multiple of theirs (up to 32 bytes), so the
// memory of one goes on this many pixels
constexpr size_t k_spare_px = 32;

std::string ff_text(const ff_api &api, const char *what, int err)
{
	char e[128] = "";
	if (api.av_strerror(err, e, sizeof e) < 0) snprintf(e, sizeof e, "error %d", err);
	return std::string(what) + " (" + e + ")";
}

// a read-only stream over bytes kept elsewhere (an entry of the set's mapped zip): FFmpeg reads the video from
// there through a small buffer of its own, the file never copied whole
struct mem_io {
	const uint8_t *data;
	int64_t size, pos = 0;

	static int read(void *o, uint8_t *buf, int n)
	{
		mem_io *m = static_cast<mem_io *>(o);
		const int64_t left = m->pos < m->size ? m->size - m->pos : 0;
		if (!left) return AVERROR_EOF;
		const int got = int(std::min<int64_t>(n, left));
		memcpy(buf, m->data + m->pos, size_t(got));
		m->pos += got;
		return got;
	}
	static int64_t seek(void *o, int64_t off, int whence)
	{
		mem_io *m = static_cast<mem_io *>(o);
		int64_t base;
		switch (whence & ~AVSEEK_FORCE) {
		case AVSEEK_SIZE: return m->size;
		case SEEK_SET: base = 0; break;
		case SEEK_CUR: base = m->pos; break;
		case SEEK_END: base = m->size; break;
		default: return AVERROR(EINVAL);
		}
		const int64_t p = base + off;
		if (p < 0) return AVERROR(EINVAL);
		m->pos = p;
		return p;
	}
};

// the decoders' threads still running: a video that is put away does not wait for its thread (it may be opening
// the file), which ends on its own; the display waits for them all when it stops (av_video::wait_all)
std::mutex g_live_mu;
std::condition_variable g_live_cv;
int g_live = 0;

// what FFmpeg's pieces of one video are, put away together whichever way decode() leaves
struct ff_state {
	const ff_api &api;
	AVIOContext *pb = nullptr;
	AVFormatContext *fc = nullptr;
	AVCodecContext *cc = nullptr;
	AVPacket *pkt = nullptr;
	AVFrame *fr = nullptr;
	SwsContext *sws = nullptr;
	explicit ff_state(const ff_api &a) : api(a) {}
	~ff_state()
	{
		if (sws) api.sws_freeContext(sws);
		if (fr) api.av_frame_free(&fr);
		if (pkt) api.av_packet_free(&pkt);
		if (cc) api.avcodec_free_context(&cc);
		if (fc) api.avformat_close_input(&fc);   // the stream is ours (AVFMT_FLAG_CUSTOM_IO): not closed there
		if (pb) {
			api.av_freep(&pb->buffer);
			api.avio_context_free(&pb);
		}
	}
};

class ff_decoder {
public:
	ff_decoder(const av_blob &file, const std::string &ext, bool loop, int yuv_w, int yuv_h)
		: m_file(file), m_ext(ext), m_loop(loop), m_yw(yuv_w), m_yh(yuv_h) {}
	static void start(const std::shared_ptr<ff_decoder> &self)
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
	std::string note() const
	{
		std::lock_guard<std::mutex> lk(m_mu);
		return m_note;
	}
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

private:
	struct item {
		std::shared_ptr<const av_bitmap> frame;
		bool pass_start;
	};

	void run()
	{
		const ff_api &api = ff_api::get();
		std::string error = api.ok ? decode(api) : api.error;
		std::lock_guard<std::mutex> lk(m_mu);
		m_error = error;
		m_done = true;
		m_cv.notify_all();
	}

	// colours times their transparency, as the display draws them; false: every pixel is opaque
	static bool premultiply(std::vector<uint32_t> &px)
	{
		bool seethrough = false;
		for (uint32_t &p : px) {
			const uint32_t a = p >> 24;
			if (a == 255) continue;
			seethrough = true;
			const auto by_a = [a](uint32_t c) { return ((c & 255) * a + 127) / 255; };
			p = a << 24 | by_a(p >> 16) << 16 | by_a(p >> 8) << 8 | by_a(p);
		}
		return seethrough;
	}

	// libvpx's decoder for a video that has transparency; else, or with none in this FFmpeg, the one FFmpeg chose
	const AVCodec *decoder_for(const ff_api &api, const AVStream *st, const AVCodec *chosen)
	{
		const AVCodecID id = st->codecpar->codec_id;
		if (m_yw || (id != AV_CODEC_ID_VP8 && id != AV_CODEC_ID_VP9)) return chosen;
		const AVDictionaryEntry *mode = api.av_dict_get(st->metadata, "alpha_mode", nullptr, 0);
		if (!mode || !mode->value || strcmp(mode->value, "1") != 0) return chosen;
		if (const AVCodec *vpx = api.avcodec_find_decoder_by_name(id == AV_CODEC_ID_VP9 ? "libvpx-vp9" : "libvpx")) return vpx;
		std::lock_guard<std::mutex> lk(m_mu);
		m_note = "it is shown without its transparency, which this system's FFmpeg cannot decode (it was built without libvpx)";
		return chosen;
	}

	// the frame as 0xFFRRGGBB at its own size, or as I420 planes at the size asked for: swscale converts (and
	// scales, bilinear), with the colours' matrix and range the frame says it has (unsaid: BT.709 from 720 rows up,
	// BT.601 below, limited range)
	std::shared_ptr<av_bitmap> frame_of(ff_state &s, const AVFrame *f)
	{
		AVPixelFormat fmt = AVPixelFormat(f->format);
		if (f->width <= 0 || f->height <= 0 || fmt == AV_PIX_FMT_NONE) return nullptr;
		// the old full range formats (a JPEG's): as the others, their range said below
		bool full = f->color_range == AVCOL_RANGE_JPEG;
		switch (fmt) {
		case AV_PIX_FMT_YUVJ420P: fmt = AV_PIX_FMT_YUV420P; full = true; break;
		case AV_PIX_FMT_YUVJ422P: fmt = AV_PIX_FMT_YUV422P; full = true; break;
		case AV_PIX_FMT_YUVJ444P: fmt = AV_PIX_FMT_YUV444P; full = true; break;
		case AV_PIX_FMT_YUVJ440P: fmt = AV_PIX_FMT_YUV440P; full = true; break;
		case AV_PIX_FMT_YUVJ411P: fmt = AV_PIX_FMT_YUV411P; full = true; break;
		default: break;
		}
		const int dw = m_yw ? m_yw : f->width, dh = m_yw ? m_yh : f->height;
		const AVPixelFormat out = m_yw ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_RGB32;
		const bool fresh = !s.sws || f->width != m_sw || f->height != m_sh || fmt != m_sf;
		if (fresh) {
			if (s.sws) s.api.sws_freeContext(s.sws);
			s.sws = s.api.sws_getContext(f->width, f->height, fmt, dw, dh, out, SWS_BILINEAR, nullptr, nullptr, nullptr);
			if (!s.sws) return nullptr;
			m_sw = f->width;
			m_sh = f->height;
			m_sf = fmt;
		}
		SwsContext *c = s.sws;
		int cs;
		switch (f->colorspace) {
		case AVCOL_SPC_BT709: cs = SWS_CS_ITU709; break;
		case AVCOL_SPC_FCC: cs = SWS_CS_FCC; break;
		case AVCOL_SPC_BT470BG:
		case AVCOL_SPC_SMPTE170M: cs = SWS_CS_ITU601; break;
		case AVCOL_SPC_SMPTE240M: cs = SWS_CS_SMPTE240M; break;
		case AVCOL_SPC_BT2020_NCL:
		case AVCOL_SPC_BT2020_CL: cs = SWS_CS_BT2020; break;
		default: cs = f->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601; break;
		}
		if (fresh || cs != m_cs || full != m_full) {
			const int *t = s.api.sws_getCoefficients(cs);
			s.api.sws_setColorspaceDetails(c, t, full ? 1 : 0, t, m_yw ? 0 : 1, 0, 1 << 16, 1 << 16);
			m_cs = cs;
			m_full = full;
		}
		auto bm = std::make_shared<av_bitmap>();
		bm->w = dw;
		bm->h = dh;
		bm->opaque = true;
		uint8_t *dst[4] = {};
		int pitch[4] = {};
		if (m_yw) {
			const size_t ys = size_t(dw) * size_t(dh);
			bm->yuv.resize(ys * 3 / 2);
			dst[0] = bm->yuv.data();
			dst[1] = dst[0] + ys;
			dst[2] = dst[1] + ys / 4;
			pitch[0] = dw;
			pitch[1] = pitch[2] = dw / 2;
		} else {
			const size_t n = size_t(dw) * size_t(dh);
			bm->px.reserve(n + k_spare_px);
			bm->px.resize(n);
			dst[0] = reinterpret_cast<uint8_t *>(bm->px.data());
			pitch[0] = dw * 4;
		}
		if (s.api.sws_scale(c, f->data, f->linesize, 0, f->height, dst, pitch) != dh) return nullptr;
		if (m_yw) return bm;
		if (fmt == AV_PIX_FMT_YUVA420P || fmt == AV_PIX_FMT_YUVA422P || fmt == AV_PIX_FMT_YUVA444P) bm->opaque = !premultiply(bm->px);
		else for (uint32_t &p : bm->px) p |= 0xFF000000u;
		return bm;
	}

	std::string decode(const ff_api &api)
	{
		ff_state s(api);
		mem_io io { m_file.data, int64_t(m_file.size) };
		const int io_size = 64 * 1024;
		uint8_t *buf = static_cast<uint8_t *>(api.av_malloc(io_size));
		if (buf) s.pb = api.avio_alloc_context(buf, io_size, 0, &io, &mem_io::read, nullptr, &mem_io::seek);
		if (!s.pb) {
			api.av_freep(&buf);
			return "no byte stream for the video";
		}
		s.fc = api.avformat_alloc_context();
		if (!s.fc) return "no byte stream for the video";
		s.fc->pb = s.pb;
		s.fc->flags |= AVFMT_FLAG_CUSTOM_IO;
		// the container is told by its bytes, as by the name's extension (m_ext) it could be wrong
		int r = api.avformat_open_input(&s.fc, "", nullptr, nullptr);   // failing, it frees s.fc
		if (r < 0) return ff_text(api, "the video cannot be opened", r);
		r = api.avformat_find_stream_info(s.fc, nullptr);
		if (r < 0) return ff_text(api, "the video cannot be opened", r);
		const AVCodec *codec = nullptr;
		const int si = api.av_find_best_stream(s.fc, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
		if (si < 0) return ff_text(api, si == AVERROR_DECODER_NOT_FOUND ? "no decoder for the video's format" : "the file holds no video", si);
		for (unsigned i = 0; i < s.fc->nb_streams; i++)
			if (int(i) != si) s.fc->streams[i]->discard = AVDISCARD_ALL;
		AVStream *st = s.fc->streams[si];
		codec = decoder_for(api, st, codec);
		s.cc = api.avcodec_alloc_context3(codec);
		if (!s.cc) return "no decoder for the video";
		r = api.avcodec_parameters_to_context(s.cc, st->codecpar);
		if (r < 0) return ff_text(api, "no decoder for the video", r);
		// a game that asks for planes keeps up to 24 videos open ahead of their turn: one thread each, without the
		// frames a decoder of several threads keeps (as on Windows, MF_LOW_LATENCY); the display's few, up to four
		s.cc->thread_count = m_yw ? 1 : int(std::min(4u, std::max(1u, std::thread::hardware_concurrency())));
		r = api.avcodec_open2(s.cc, codec, nullptr);
		if (r < 0) return ff_text(api, m_yw ? "the video does not decode to planes" : "the video does not decode to RGB", r);
		AVRational rate = st->avg_frame_rate;
		if (rate.num <= 0 || rate.den <= 0) rate = st->r_frame_rate;
		if (rate.num > 0 && rate.den > 0) m_fps = av_q2d(rate);
		m_pw = s.cc->width;
		m_ph = s.cc->height;
		if (s.cc->width <= 0 || s.cc->height <= 0) return m_yw ? "the video does not decode to planes" : "the video does not decode to RGB";
		if (s.fc->duration != AV_NOPTS_VALUE && s.fc->duration > 0) m_duration = double(s.fc->duration) / AV_TIME_BASE;
		else if (st->duration != AV_NOPTS_VALUE && st->duration > 0) m_duration = double(st->duration) * av_q2d(st->time_base);
		s.pkt = api.av_packet_alloc();
		s.fr = api.av_frame_alloc();
		if (!s.pkt || !s.fr) return "out of memory for the video";
		const int64_t t0 = st->start_time != AV_NOPTS_VALUE ? st->start_time : 0;
		const double tb = av_q2d(st->time_base);
		std::string error;
		bool pass_start = false;
		uint64_t in_pass = 0, frames = 0;
		double last = 0;
		for (;;) {
			{
				std::unique_lock<std::mutex> lk(m_mu);
				m_cv.wait(lk, [this] { return m_quit || m_q.size() < 4; });
				if (m_quit) break;
			}
			r = api.avcodec_receive_frame(s.cc, s.fr);
			if (r == 0) {
				const int64_t ts = s.fr->best_effort_timestamp;
				std::shared_ptr<av_bitmap> f = frame_of(s, s.fr);
				api.av_frame_unref(s.fr);
				if (!f) continue;
				f->at = ts != AV_NOPTS_VALUE ? std::max(0.0, double(ts - t0) * tb) : (in_pass > 0 && m_fps > 0 ? last + 1 / m_fps : 0.0);
				if (in_pass > 0 && f->at <= last && m_fps > 0) f->at = last + 1 / m_fps;
				last = f->at;
				std::lock_guard<std::mutex> lk(m_mu);
				m_q.push_back(item { f, pass_start });
				m_cv.notify_all();
				pass_start = false;
				in_pass++;
				frames++;
				continue;
			}
			if (r == AVERROR(EAGAIN)) {   // the decoder wants the next packet of the video
				r = api.av_read_frame(s.fc, s.pkt);
				if (r < 0) {
					// the end, or the file cannot be read further (cut short): the frames it holds back come out first
					if (r != AVERROR_EOF) error = ff_text(api, "the video stops decoding", r);
					api.avcodec_send_packet(s.cc, nullptr);
					continue;
				}
				if (s.pkt->stream_index == si) {
					r = api.avcodec_send_packet(s.cc, s.pkt);
					// a damaged packet is left out, as Media Foundation does
					if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_INVALIDDATA) {
						api.av_packet_unref(s.pkt);
						error = ff_text(api, "the video stops decoding", r);
						break;
					}
				}
				api.av_packet_unref(s.pkt);
				continue;
			}
			if (r != AVERROR_EOF) { error = ff_text(api, "the video stops decoding", r); break; }
			if (!error.empty()) break;
			if (!frames) { error = "the video has no frame that decodes"; break; }
			if (m_loop && in_pass > 0) {
				r = api.av_seek_frame(s.fc, si, t0, AVSEEK_FLAG_BACKWARD);
				if (r < 0) r = api.av_seek_frame(s.fc, -1, 0, AVSEEK_FLAG_BYTE);
				if (r < 0) break;
				api.avcodec_flush_buffers(s.cc);
				pass_start = true;
				in_pass = 0;
				continue;
			}
			break;
		}
		return error;
	}

	av_blob m_file;
	std::string m_ext;
	bool m_loop;
	const int m_yw, m_yh;   // the size of the planes asked for; 0: RGB at the video's own
	mutable std::mutex m_mu;
	std::condition_variable m_cv;
	std::deque<item> m_q;
	bool m_quit = false, m_done = false;
	std::string m_error, m_note;
	std::atomic<double> m_fps { 0.0 }, m_duration { 0.0 };
	std::atomic<int> m_pw { 0 }, m_ph { 0 };
	int m_sw = 0, m_sh = 0;   // the frames swscale's context is for, and the colours' matrix and range it was told
	AVPixelFormat m_sf = AV_PIX_FMT_NONE;
	int m_cs = -1;
	bool m_full = false;
};

class ff_video : public av_video {
public:
	explicit ff_video(std::shared_ptr<ff_decoder> d) : m_d(std::move(d)) {}
	~ff_video() override { m_d->quit(); }
	double fps() const override { return m_d->fps(); }
	double duration() const override { return m_d->duration(); }
	void size(int &w, int &h) const override { m_d->size(w, h); }
	std::string note() const override { return m_d->note(); }
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms) override
	{
		return m_d->next(frame, pass_start, error, wait_ms);
	}

private:
	std::shared_ptr<ff_decoder> m_d;
};

} // namespace

std::unique_ptr<av_video> av_video::open(const av_blob &file, const std::string &ext, bool loop, int yuv_w, int yuv_h)
{
	if (!file || yuv_w < 0 || yuv_h < 0 || (yuv_w & 1) || (yuv_h & 1) || !yuv_w != !yuv_h) return nullptr;
	auto d = std::make_shared<ff_decoder>(file, ext, loop, yuv_w, yuv_h);
	ff_decoder::start(d);
	return std::unique_ptr<av_video>(new ff_video(d));
}

std::string av_video::gpu() { return std::string(); }

bool av_video::wait_all(int ms)
{
	std::unique_lock<std::mutex> lk(g_live_mu);
	return g_live_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_live == 0; });
}

} // namespace vpmu_proc

#endif
