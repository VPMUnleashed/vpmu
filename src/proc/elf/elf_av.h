// license:BSD-3-Clause

// VPMU's ELF host - what the two halves of American Pinball's display program's libraries share: SDL2's stand-in
// (elf_av_sdl.cpp) and GStreamer's (elf_av_video.cpp).

#ifndef INC_ELF_AV
#define INC_ELF_AV

#include "../av/av_draw.h"   // av_bitmap

#include <cstdint>
#include <memory>
#include <string>

namespace elf_host {

// a video as it plays: where its pictures are shown is told to its decoder
struct av_shown {
	virtual ~av_shown() {}
	virtual void want(int w, int h) = 0;
	virtual bool closed() = 0;   // the program is done with it
	// a frame of it decoded once more, by its time in the file (av_bitmap::at); nullptr: none
	virtual std::shared_ptr<const vpmu_proc::av_bitmap> again(double at) = 0;
};

// The bytes a program maps of a video's frame are only ever handed on to SDL_UpdateYUVTexture or SDL_UpdateTexture. They
// are not made: the address mapped stands for the frame, and the picture goes to the texture as it is.
// false: pixels is no such address
bool av_frame_at(const void *pixels, std::shared_ptr<const vpmu_proc::av_bitmap> &frame, std::shared_ptr<av_shown> &from);

// how many videos the program has, and frames of them, for the log
std::string av_videos_held();

} // namespace elf_host

#endif
