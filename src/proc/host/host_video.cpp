// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the video decoder (av_video.h) for the game's own process, in VPMU's library there
// (ftd2xx.dll on Windows, libvpmu_video.so on Linux). A game that shows its videos itself (Rick and Morty:
// ffpyplayer, in Python) gets their frames from it through proc_host.py, which stands in for that player. Plain C
// calls, for ctypes. Windows and Linux.

#include "../av/av_video.h"
#include "../av/av_draw.h"

#if defined(_WIN32) || defined(__linux__)

#include <cstring>
#include <new>

using namespace vpmu_proc;

namespace {

struct host_video {
	std::unique_ptr<av_video> v;
	std::string error;
	int w = 0, h = 0;
};

} // namespace

#ifdef _WIN32
#define HOST_API extern "C" __declspec(dllexport)
#else
#define HOST_API extern "C" __attribute__((visibility("default")))
#endif

// A video from its bytes, decoding at once, its frames as I420 planes of width x height (even numbers); null when it
// cannot be. copy: the bytes are copied; else they stay where they are until the process ends (the set's mapped zip)
HOST_API void *vpmu_video_open(const void *data, unsigned long long size, const char *ext, int loop, int width, int height, int copy)
{
	if (!data || !size || width <= 0 || height <= 0) return nullptr;
	try {
		av_blob b;
		b.data = static_cast<const uint8_t *>(data);
		b.size = size_t(size);
		if (copy) {
			auto own = std::make_shared<std::vector<uint8_t>>(b.data, b.data + b.size);
			b.data = own->data();
			b.hold = own;
		}
		std::unique_ptr<host_video> h(new host_video);
		h->v = av_video::open(b, ext ? ext : "mp4", loop != 0, width, height);
		if (!h->v) return nullptr;
		h->w = width;
		h->h = height;
		return h.release();
	} catch (const std::bad_alloc &) {
		return nullptr;
	}
}

// The next frame into y (width x height bytes), u and v (a quarter each), waiting at most wait_ms: 1 one, 0 none yet,
// -1 the end, or the video cannot be decoded (vpmu_video_error). at: its time in the video, in seconds; pass_start: 1
// when it starts a pass after the first (loop)
HOST_API int vpmu_video_next(void *video, int wait_ms, void *y, void *u, void *v, double *at, int *pass_start)
{
	host_video *h = static_cast<host_video *>(video);
	if (!h || !y || !u || !v) return -1;
	std::shared_ptr<const av_bitmap> f;
	bool pass = false;
	const int got = h->v->next(f, pass, h->error, wait_ms);
	if (got != 1) return got;
	const size_t n = size_t(h->w) * size_t(h->h);
	if (f->yuv.size() < n * 3 / 2) return -1;
	memcpy(y, f->yuv.data(), n);
	memcpy(u, f->yuv.data() + n, n / 4);
	memcpy(v, f->yuv.data() + n + n / 4, n / 4);
	if (at) *at = f->at;
	if (pass_start) *pass_start = pass ? 1 : 0;
	return 1;
}

// The picture's own size, its frames a second and its length in seconds; each 0 until the video is open
HOST_API void vpmu_video_info(void *video, int *width, int *height, double *fps, double *duration)
{
	const host_video *h = static_cast<const host_video *>(video);
	if (!h) return;
	int pw = 0, ph = 0;
	h->v->size(pw, ph);
	if (width) *width = pw;
	if (height) *height = ph;
	if (fps) *fps = h->v->fps();
	if (duration) *duration = h->v->duration();
}

// Why the last vpmu_video_next was -1: "" at the video's end
HOST_API const char *vpmu_video_error(void *video)
{
	const host_video *h = static_cast<const host_video *>(video);
	return h ? h->error.c_str() : "";
}

HOST_API void vpmu_video_close(void *video)
{
	delete static_cast<host_video *>(video);
}

#endif
