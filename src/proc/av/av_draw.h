// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: its drawing. Each frame the scene's shown
// objects are drawn, back to front (z, then the order they were defined in), into a frame of the screen's size,
// 0x00RRGGBB, top row first, as PinMAME's screen takes it:
//   - Container: its children, scaled with it (its own fillColor and angle do nothing).
//   - What an object holds in its rectangle whole, of its siblings below it, is hidden (and stands still: av_scene.h)
//     if it is a Container (1.7.1: not an empty one), a Video, a Text, a Rectangle or a picture with no transparency,
//     unless "transparent" is true; whatever its alpha.
//   - Rectangle: fillColor, borderWidth/borderColor (white), as wide at any scale. Image: a still, or a series
//     (pathnames, a "%03d" pattern, in the order of frameSequence), a picture for framesPerImage ticks; sourceRect,
//     angle, flip_x/flip_y. A series goes on only while it is drawn, and where it stood when shown again; frameIndex
//     in a message takes it to a place. It keeps its last picture (holdLastFrame false: nothing for a tick after each
//     -1); its frameCallbacks are a video's. A message cannot give it other pictures.
//   - Video: an H.264 file, frames by the clock at its rate; frameCallbacks tell the game a frame was reached (-1:
//     the end, or each pass when it loops; 0, the first frame: in the first pass only, but in each in 1.7.1); a video
//     that ends keeps its last frame.
//     One that something hides whole runs on out of sight to its end, or its pass's, and waits there (1.6B, 1.7.1),
//     or stands still (1.1.3); its frames count only where it shows. Only one whose "transparent" is true shows the
//     transparency its file has (1.6B, 1.7.1).
//   - Text: a TrueType font (pointSize: pixels to the em) or a sprite font (a 10-column atlas from ASCII 32 and a
//     CSV of widths); textColor or fillColor, borderWidth outline, justify, a list's lines in turn
//     (textLineDuration, 30 ticks). Its box is its width and height, scaled; its lines break where they are wider
//     than that; its picture, scaled again, is squeezed when it does not fit there (autoscale true: always as large
//     as the box); a sprite font's is cut there, and takes all of the box, whatever its characters fill. From 1.6B on
//     also padding, autoscale "overflow" (a wide line is squeezed, not broken), fonts slanted or underlined, lines
//     centred or to the right; in 1.7.1 shadows.
//   - Placement: av_geom's. An object is as large as its size, its scale and its parents' make it, cut to whole
//     pixels, and lies x, y from its parent's top-left, which are not scaled (a Text's are, by its parents'), or
//     centred or at the right or bottom; a picture with no size has its own, a video its parent's (autoscale false:
//     its own). alpha 0-255 (1.1.3: a Rectangle's does nothing).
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
struct av_rect;

// pixels, premultiplied 0xAARRGGBB, top row first
struct av_bitmap {
	int w = 0, h = 0;
	std::vector<uint32_t> px;
	bool opaque = false;   // every pixel's alpha is 255
	std::vector<uint8_t> yuv;   // a video's frame as I420 planes instead (av_video::open): Y, then U and V at half size
	double at = 0;              // and its time in the video, in seconds
	int own_w = 0, own_h = 0;   // a video's frame its decoder scaled already: the video's own size (0: w and h are)
};

// a screen to draw (av_scene::screens): its root, and where to. 0x00RRGGBB, width x height
struct av_out {
	av_obj *root = nullptr;
	uint32_t *dst = nullptr;
	int width = 0, height = 0;
	bool fresh = false;   // drawn; false: it is the same as the last one, which dst still has
};

class av_draw {
public:
	using log_fn = void (*)(void *, const std::string &);
	// version: as the maker's display program of that version draws (av_scene.h's k_version_...). From 1.6B on a
	// text's lines are aligned as the text is justified; in 1.1.3 each starts at the text's left
	av_draw(av_scene &scene, av_files &files, int version);
	~av_draw();
	av_draw(const av_draw &) = delete;
	av_draw &operator=(const av_draw &) = delete;

	// the scene's show and hide (videos start and stop, sequences and text lines count from there)
	void shown(av_obj *o);
	void hidden(av_obj *o);
	// the scene's step: which layers are not hidden; a video's or a series' frame, and its callbacks
	void uncover(std::vector<av_obj *> &layers, const av_rect &in);
	void frame(av_obj *o);
	// a frame, on every screen
	void draw(std::vector<av_out> &screens);
	// a line for the log: images, texts, videos
	std::string describe() const;

	struct impl;
private:
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
