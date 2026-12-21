// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: a video's decoder. A thread of its own decodes
// a few frames ahead from the file's bytes (the set's zip, mapped), as 0xFFRRGGBB, top row first; looping, it
// starts over at the end with no gap. Windows: Media Foundation (H.264 in MP4, AVI). Elsewhere none yet: the
// maker's own display program runs there (the Linux cabinet's).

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
	// starts decoding; null when this system has no decoder. ext: the file's extension ("mp4")
	static std::unique_ptr<av_video> open(const av_blob &file, const std::string &ext, bool loop);
	// a video put away does not wait for its decoder's thread: this waits (at most ms) until none is left; false: some
	// still run
	static bool wait_all(int ms);
	// frames a second (0 until the file is open)
	virtual double fps() const = 0;
	// the next frame: 1 one (pass_start: it starts a pass after the first), 0 none ready yet, -1 the end (or the
	// file cannot be decoded: error says why)
	virtual int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error) = 0;
};

} // namespace vpmu_proc

#endif
