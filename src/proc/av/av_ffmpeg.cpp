// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the half of Linux' video decoder that touches FFmpeg (av_video_ffmpeg.h). Compiled once for each
// major version of FFmpeg that cmake/proc.cmake lists (VPMU_FFMPEG), against that version's headers, for its structures differ
// from one to the next. Its libraries (libavformat, libavcodec, libavutil and libswscale of the major versions the
// headers are of) are looked up when the first video plays: nothing is linked.
// The file is read where its bytes lie, through a stream of our own; the frames come as Media Foundation's do on
// Windows (av_video.cpp): 0xFFRRGGBB at the picture's own size, or I420 planes at the size asked for. A WebM's
// transparency (AlphaMode 1), when asked for, is decoded by libvpx's decoders, for FFmpeg's own VP8 and VP9 ones leave it
// out: such a video's RGB frames are premultiplied ARGB, as on Windows.

#include "av_video_ffmpeg.h"
#include "av_draw.h"
#include "../../vpmu_common/vpmu_pixels.h"   // a video's transparency, premultiplied in

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace vpmu_proc {

namespace {

#define VPMU_FF_STR2(x) #x
#define VPMU_FF_STR(x) VPMU_FF_STR2(x)
#if defined(__APPLE__)
#define VPMU_FF_LIB(name, major) "lib" name "." VPMU_FF_STR(major) ".dylib"
#else
#define VPMU_FF_LIB(name, major) "lib" name ".so." VPMU_FF_STR(major)
#endif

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
		static const char *const basenames[4] = { VPMU_FF_LIB("avutil", LIBAVUTIL_VERSION_MAJOR), VPMU_FF_LIB("swscale", LIBSWSCALE_VERSION_MAJOR),
			VPMU_FF_LIB("avcodec", LIBAVCODEC_VERSION_MAJOR), VPMU_FF_LIB("avformat", LIBAVFORMAT_VERSION_MAJOR) };
		std::string names[4];
#ifdef __APPLE__
		const char *configured = std::getenv("VPMU_PROC_FFMPEG_LIBDIR");
#if defined(__arm64__) || defined(__aarch64__)
		const std::string dir = configured && *configured ? configured : "/opt/homebrew/opt/ffmpeg/lib";
#else
		const std::string dir = configured && *configured ? configured : "/usr/local/opt/ffmpeg/lib";
#endif
		if (dir.empty() || dir[0] != '/') {
			error = "VPMU_PROC_FFMPEG_LIBDIR must be an absolute directory";
			return;
		}
		for (int i = 0; i < 4; i++) names[i] = dir + "/" + basenames[i];
#else
		for (int i = 0; i < 4; i++) names[i] = basenames[i];
#endif
		void *lib[4] = {};
		for (int i = 0; i < 4; i++) {
			// never closed: the decoders' threads may outlive any one video
			lib[i] = dlopen(names[i].c_str(), RTLD_NOW | RTLD_LOCAL);
			if (!lib[i]) {
				const char *why = dlerror();
				error = why ? why : names[i];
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
			error = "its libraries lack a function VPMU's decoder calls";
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

// one video, decoded for its job
class ff_decoder {
public:
	explicit ff_decoder(ff_job &job) : m_job(job) {}

	std::string decode(const ff_api &api)
	{
		ff_state s(api);
		mem_io io { m_job.file.data, int64_t(m_job.file.size) };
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
		// the container is told by its bytes, as by the name's extension it could be wrong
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
		s.cc->log_level_offset = AV_LOG_VERBOSE - AV_LOG_INFO;   // libvpx's says its version for every video
		r = api.avcodec_parameters_to_context(s.cc, st->codecpar);
		if (r < 0) return ff_text(api, "no decoder for the video", r);
		// a game that asks for planes keeps up to 24 videos open ahead of their turn: one thread each, without the
		// frames a decoder of several threads keeps (as on Windows, MF_LOW_LATENCY); the display's few, up to four
		s.cc->thread_count = m_job.yw ? 1 : int(std::min(4u, std::max(1u, std::thread::hardware_concurrency())));
		r = api.avcodec_open2(s.cc, codec, nullptr);
		if (r < 0) return ff_text(api, m_job.yw ? "the video does not decode to planes" : "the video does not decode to RGB", r);
		AVRational rate = st->avg_frame_rate;
		if (rate.num <= 0 || rate.den <= 0) rate = st->r_frame_rate;
		const double fps = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0;
		m_job.set_rate(fps);
		m_job.set_size(s.cc->width, s.cc->height);
		if (s.cc->width <= 0 || s.cc->height <= 0) return m_job.yw ? "the video does not decode to planes" : "the video does not decode to RGB";
		if (s.fc->duration != AV_NOPTS_VALUE && s.fc->duration > 0) m_job.set_duration(double(s.fc->duration) / AV_TIME_BASE);
		else if (st->duration != AV_NOPTS_VALUE && st->duration > 0) m_job.set_duration(double(st->duration) * av_q2d(st->time_base));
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
			if (!m_job.room()) break;
			r = api.avcodec_receive_frame(s.cc, s.fr);
			if (r == 0) {
				const int64_t ts = s.fr->best_effort_timestamp;
				std::shared_ptr<av_bitmap> f = frame_of(s, s.fr);
				api.av_frame_unref(s.fr);
				if (!f) continue;
				f->at = ts != AV_NOPTS_VALUE ? std::max(0.0, double(ts - t0) * tb) : (in_pass > 0 && fps > 0 ? last + 1 / fps : 0.0);
				if (in_pass > 0 && f->at <= last && fps > 0) f->at = last + 1 / fps;
				last = f->at;
				m_job.take(f, pass_start);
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
			if (m_job.loop && in_pass > 0) {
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

private:
	// colours times their transparency, as the display draws them; false: every pixel is opaque
	static bool premultiply(std::vector<uint32_t> &px) { return !vpmu_pixels::premultiply(px.data(), px.size()); }

	// libvpx's decoder for a video whose transparency is asked for; else, or with none in this FFmpeg, the one FFmpeg chose
	const AVCodec *decoder_for(const ff_api &api, const AVStream *st, const AVCodec *chosen)
	{
		const AVCodecID id = st->codecpar->codec_id;
		if (!m_job.see || (id != AV_CODEC_ID_VP8 && id != AV_CODEC_ID_VP9)) return chosen;
		const AVDictionaryEntry *mode = api.av_dict_get(st->metadata, "alpha_mode", nullptr, 0);
		if (!mode || !mode->value || strcmp(mode->value, "1") != 0) return chosen;
		if (const AVCodec *vpx = api.avcodec_find_decoder_by_name(id == AV_CODEC_ID_VP9 ? "libvpx-vp9" : "libvpx")) return vpx;
		m_job.set_note("it is shown without its transparency, which this system's FFmpeg cannot decode (it was built without libvpx)");
		return chosen;
	}

	// the frame as 0xFFRRGGBB at its own size, or as I420 planes at the size asked for: swscale converts (and
	// scales, bilinear), with the matrix av_video.h says, whatever the frame says, and the range the frame says it has
	// (unsaid: limited)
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
		const int dw = m_job.yw ? m_job.yw : f->width, dh = m_job.yw ? m_job.yh : f->height;
		const AVPixelFormat out = m_job.yw ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_RGB32;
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
		if (fresh || full != m_full) {
			const int *t = s.api.sws_getCoefficients(m_job.see && f->height > av_video::k_sd ? SWS_CS_ITU709 : SWS_CS_ITU601);
			s.api.sws_setColorspaceDetails(c, t, full ? 1 : 0, t, m_job.yw ? 0 : 1, 0, 1 << 16, 1 << 16);
			m_full = full;
		}
		auto bm = std::make_shared<av_bitmap>();
		bm->w = dw;
		bm->h = dh;
		bm->opaque = true;
		uint8_t *dst[4] = {};
		int pitch[4] = {};
		if (m_job.yw) {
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
		// swscale writes a row in whole vectors. A row with no room for its last one is left without its end (FFmpeg 7, YUV to
		// RGB) or runs into what lies behind it (planes): at such a width it writes into rows that have the room, copied from there
		const int unit = m_job.yw ? 64 : 8, step = (dw + unit - 1) / unit * unit, planes = m_job.yw ? 3 : 1;
		uint8_t *to[4] = { dst[0], dst[1], dst[2] };
		int to_pitch[4] = { pitch[0], pitch[1], pitch[2] };
		if (step != dw) {
			const size_t first = size_t(step) * size_t(m_job.yw ? 1 : 4) * size_t(dh);
			m_rows.resize(first * 3 / 2 + 64);
			to[0] = m_rows.data();
			to_pitch[0] = m_job.yw ? step : step * 4;
			if (m_job.yw) {
				to[1] = to[0] + first;
				to[2] = to[1] + first / 4;
				to_pitch[1] = to_pitch[2] = step / 2;
			}
		}
		if (s.api.sws_scale(c, f->data, f->linesize, 0, f->height, to, to_pitch) != dh) return nullptr;
		for (int i = 0; step != dw && i < planes; i++)
			for (int y = 0; y < (i ? dh / 2 : dh); y++)
				memcpy(dst[i] + size_t(y) * size_t(pitch[i]), to[i] + size_t(y) * size_t(to_pitch[i]), size_t(pitch[i]));
		if (m_job.yw) return bm;
		if (fmt == AV_PIX_FMT_YUVA420P || fmt == AV_PIX_FMT_YUVA422P || fmt == AV_PIX_FMT_YUVA444P) bm->opaque = !premultiply(bm->px);
		else for (uint32_t &p : bm->px) p |= 0xFF000000u;
		return bm;
	}

	ff_job &m_job;
	std::vector<uint8_t> m_rows;   // a frame's rows with room behind each (frame_of)
	int m_sw = 0, m_sh = 0;   // the frames swscale's context is for, and the range it was told
	AVPixelFormat m_sf = AV_PIX_FMT_NONE;
	bool m_full = false;
};

std::string missing() { return ff_api::get().error; }

std::string decode(ff_job &job) { return ff_decoder(job).decode(ff_api::get()); }

} // namespace

#define VPMU_FF_BUILD2(v) ff_build_##v
#define VPMU_FF_BUILD(v) VPMU_FF_BUILD2(v)
extern const ff_build VPMU_FF_BUILD(VPMU_FFMPEG);
const ff_build VPMU_FF_BUILD(VPMU_FFMPEG) = { VPMU_FFMPEG, &missing, &decode };

} // namespace vpmu_proc
