// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game (Hot Wheels): VPMU's own stand-in for the
// cabinet's display program, which draws the game's screen from its assets folder (the definitions in defs/, the
// pictures, fonts and videos in screen/) and what the game sends over the display link (proc_av.h). A thread of
// its own ticks the scene at the display program's pace (30 times a second: av_scene.h), draws each frame, on every
// screen the definitions name, and hands it on (to PinMAME's screens); the frames the game asked to hear about go
// back to it over the link. Portable but for videos (av_video.h).

#ifndef VPMU_PROC_AV_DISPLAY_H
#define VPMU_PROC_AV_DISPLAY_H

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vpmu_proc {

class av_display {
public:
	using log_fn = std::function<void(const std::string &)>;
	using send_fn = std::function<bool(const std::string &json)>;               // a message to the game
	// a new picture on a screen (0: the game's main one, the others in the definitions' order): 0x00RRGGBB, top row first
	using frame_fn = std::function<void(int screen, const uint32_t *px, int width, int height)>;

	explicit av_display(log_fn log);
	~av_display();
	av_display(const av_display &) = delete;
	av_display &operator=(const av_display &) = delete;

	// the assets in the set's zip (zip, and the folder inside it: "game/hw/hotWheels/assets/") or in a folder (zip
	// empty); the thread starts, loading the definitions first
	// sound_log: a file for a line per sound the game asks for (empty: none)
	bool start(const std::string &zip, const std::string &inside, const std::string &folder, const std::string &sound_log, send_fn send, frame_fn frame, std::string &error);
	// the version of the maker's display program the game is made for ("1.1.3", "1.6B", "1.7.1"), before
	// start: the screen is drawn, and the sound played, as that one does it
	void maker_version(const std::string &version);
	void stop();
	// a message from the game (from the link's thread); an empty one: the game connected again, the scene starts over
	void message(const std::string &line);
	// the game's sound, from PinMAME's sound thread: frames frames of 44.1 kHz stereo into left and right; false when
	// nothing plays (left and right untouched)
	bool sound(int16_t *left, int16_t *right, int frames);
	std::string describe() const;

private:
	struct impl;
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
