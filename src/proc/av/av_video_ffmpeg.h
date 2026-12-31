// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: what the two halves of Linux' video decoder say to each other. av_video_ffmpeg.cpp has the
// video as the display takes it and knows nothing of FFmpeg; av_ffmpeg.cpp decodes, once for each major version of it.

#ifndef VPMU_PROC_AV_VIDEO_FFMPEG_H
#define VPMU_PROC_AV_VIDEO_FFMPEG_H

#include "av_video.h"

namespace vpmu_proc {

// a video to decode, and what is found in it
struct ff_job {
	const av_blob file;
	const bool loop;
	const int yw, yh;   // the size of the planes asked for; 0: RGB at the video's own
	const bool see;     // RGB with its transparency

	// waits until a frame can be taken; false: the video was put away
	virtual bool room() = 0;
	// a frame (pass_start: the first of a pass after the first)
	virtual void take(const std::shared_ptr<const av_bitmap> &frame, bool pass_start) = 0;
	virtual void set_rate(double fps) = 0;
	virtual void set_duration(double seconds) = 0;
	virtual void set_size(int w, int h) = 0;
	virtual void set_note(const std::string &text) = 0;   // av_video::note

protected:
	ff_job(const av_blob &f, bool l, int w, int h, bool s) : file(f), loop(l), yw(w), yh(h), see(s && !w) {}
	~ff_job() {}
};

// the decoder built against one major version of FFmpeg
struct ff_build {
	int version;
	std::string (*missing)();              // why this system does not have that version; empty: it does
	std::string (*decode)(ff_job &job);    // the whole video, until it ends or is put away; why it stopped, empty: its end
};

} // namespace vpmu_proc

#endif
