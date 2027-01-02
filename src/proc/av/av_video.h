// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: a video's decoder, for the display of an American Pinball game and for a game that shows
// its videos itself (host_video.cpp). A thread of its own decodes a few frames ahead from the file's bytes (the
// set's zip, mapped), as 0xFFRRGGBB, top row first, or as I420 planes at a size asked for; looping, it starts
// over at the end with no gap. Windows: Media Foundation (H.264 in MP4, AVI; VP8/VP9 in WebM), RGB frames on the
// graphics card where it can (av_video_gpu.h), the others and the planes on the processor. Asked for, a WebM's
// transparency (AlphaMode 1: a picture of it a frame, which Windows' WebM reader leaves out) is read from the file
// and decoded too: its RGB frames are then premultiplied ARGB. Linux: FFmpeg (the versions cmake/proc.cmake
// lists), its libraries looked up when the first video plays (av_video_ffmpeg.cpp, av_ffmpeg.cpp); a WebM's transparency
// needs an FFmpeg with libvpx there. Elsewhere none.

#ifndef VPMU_PROC_AV_VIDEO_H
#define VPMU_PROC_AV_VIDEO_H

#include "av_files.h"

#include <memory>
#include <string>

namespace vpmu_proc {

struct av_bitmap;

class av_video {
public:
	virtual ~av_video() {}
	// starts decoding; null when this system has no decoder. ext: the file's extension ("mp4"). yuv_w, yuv_h (even):
	// frames as I420 planes at that size (av_bitmap::yuv), not as RGB. RGB frames have the maker's display program's
	// colours, whatever matrix the file names: BT.601's. see_through: with the transparency the file has, if any, and
	// in BT.709's colours when it is more than k_sd lines high (that program has SDL make those, which goes by that)
	static std::unique_ptr<av_video> open(const av_blob &file, const std::string &ext, bool loop, int yuv_w = 0, int yuv_h = 0,
		bool see_through = false);
	static constexpr int k_sd = 576;
	// a video put away does not wait for its decoder's thread: this waits (at most ms) until none is left; false: some
	// still run
	static bool wait_all(int ms);
	// frames a second (0 until the file is open)
	virtual double fps() const = 0;
	// seconds, and the picture's own size (0 until the file is open)
	virtual double duration() const = 0;
	virtual void size(int &w, int &h) const = 0;
	// the next frame: 1 one (pass_start: it starts a pass after the first), 0 none ready yet, -1 the end (or the
	// file cannot be decoded: error says why). wait_ms: the longest it waits for one
	virtual int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms = 0) = 0;
	// what it shows otherwise than the file has it, and why (its transparency not decoded); empty: nothing
	virtual std::string note() const { return std::string(); }
	// the size its RGB frames are shown at (0, 0: its own). A decoder on the graphics card then scales them there (a
	// frame so scaled says its own size in av_bitmap::own_w, own_h); the others, and a few frames already decoded,
	// come at the video's own size: only a hint
	virtual void want(int w, int h) { (void)w; (void)h; }
	// its frames come from the graphics card (known from the first one on)
	virtual bool on_gpu() const { return false; }
	// what decodes the RGB videos, for the log: the graphics card's name, or why none does; empty: no video yet
	static std::string gpu();
};

} // namespace vpmu_proc

#endif
