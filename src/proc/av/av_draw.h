// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: its drawing. Each frame the scene's shown
// objects are drawn, back to front (z, then the order they were defined in), into a frame of the screen's size,
// 0x00RRGGBB, top row first, as PinMAME's screen takes it:
//   - Container: its fillColor, then its children inside its box (scaled with it).
//   - What an object holds in its box whole, of its siblings below it, is hidden (and stands still: av_scene.h) if it
//     is a Container (1.7.1: not an empty one), a Video, a Rectangle or a picture with no transparency, unless
//     "transparent" is true; whatever its alpha.
//   - Rectangle: fillColor, borderWidth/borderColor. Image: a still, or a sequence (pathnames, a "%03d"
//     pattern) by frameIndex or framesPerImage; sourceRect, autoscale, angle, flip_x/flip_y.
//   - Video: an H.264 file, frames by the clock at its rate; frameCallbacks tell the game a frame was reached (-1:
//     the end, or each pass when it loops); a video that ends keeps its last frame.
//     One that something hides whole runs on out of sight to its end, or its pass's, and waits there (1.7.1), or
//     stands still (1.1.3); its frames count only where it shows.
//   - Text: a TrueType font (pointSize: pixels to the em) or a sprite font (a 10-column atlas from ASCII 32 and a
//     CSV of widths); textColor, borderWidth outline, hollow text, shadows, autoscale to its box, justify, cycling
//     lines (textLineDuration).
//   - Placement: width/height (numbers or "NN%"), x/y offsets, halign/valign (left/center/right or "NN%"), scale
//     (Text about its centre, others from the top-left unless centerPoint is "center"), alpha 0-255.
// Portable but for videos, which Windows' Media Foundation or, on Linux, FFmpeg decodes (av_video.h).

#ifndef VPMU_PROC_AV_DRAW_H
#define VPMU_PROC_AV_DRAW_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vpmu_proc {

class av_scene;
class av_files;
struct av_obj;

// pixels, premultiplied 0xAARRGGBB, top row first
struct av_bitmap {
	int w = 0, h = 0;
	std::vector<uint32_t> px;
	bool opaque = false;   // every pixel's alpha is 255
	std::vector<uint8_t> yuv;   // a video's frame as I420 planes instead (av_video::open): Y, then U and V at half size
	double at = 0;              // and its time in the video, in seconds
	int own_w = 0, own_h = 0;   // a video's frame its decoder scaled already: the video's own size (0: w and h are)
};

class av_draw {
public:
	using log_fn = void (*)(void *, const std::string &);
	// v171: as the maker's display program 1.7.1 draws, whose texts have their lines aligned as the text is
	// justified; false: as 1.1.3, each from the text's left
	av_draw(av_scene &scene, av_files &files, bool v171 = false);
	~av_draw();
	av_draw(const av_draw &) = delete;
	av_draw &operator=(const av_draw &) = delete;

	// the scene's show and hide (videos start and stop, sequences and text lines count from there)
	void shown(av_obj *o);
	void hidden(av_obj *o);
	// the scene's step: which layers are not hidden, a container's size, a video's frames and their callbacks
	void uncover(std::vector<av_obj *> &layers, double w, double h);
	void size(av_obj *o, double &w, double &h);
	void video(av_obj *o);
	// a frame: width x height, 0x00RRGGBB; false: the same as the last one, which dst still has
	bool draw(uint32_t *dst, int width, int height);
	// a line for the log: images, texts, videos
	std::string describe() const;

	struct impl;
private:
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
