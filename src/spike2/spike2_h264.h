// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - H.264 pictures from the operating system's own decoder
//
// The LCD's clips (spike2_video.h) are H.264. No H.264 decoder is compiled into the library: it uses
// the one the system has, found when the first clip plays, and links nothing of it -
//
//   Windows   Media Foundation's H.264 decoder (msmpeg2vdec.dll, CLSID_MSH264DecoderMFT), part of
//             Windows; mfplat.dll is loaded at run time, so the library also loads where it is
//             missing (an "N" edition without the Media Feature Pack)
//   Linux     FFmpeg's libavcodec, loaded with dlopen: one the process already has (VPX standalone's
//             own, beside its program), else the system's (libavcodec.so.58 to .66: FFmpeg 4 to 9)
//   macOS     the same: VPX's own libavcodec, in its bundle's Frameworks, else Homebrew's
//
// Without one the clips play without pictures - the game runs on, its timing unchanged - and the
// log says why, once (spike2_h264::available()).

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class spike2_h264
{
public:
	// A picture: I420 (Y, then U, then V, each plane its width wide), `width` x `height` as the
	// stream crops it, and the tag of the access unit that held it
	struct picture
	{
		std::vector<uint8_t> i420;
		uint32_t width = 0, height = 0;
		int64_t tag = 0;
	};

	// Whether the system has a decoder; `what` names it, or says why there is none. Looked for once
	static bool available(std::string &what);

	// A decoder, or none (available() says why). `low_delay`: the stream has no B pictures
	// (Baseline), so each picture can come out as soon as it is decoded
	static std::unique_ptr<spike2_h264> create(bool low_delay);
	virtual ~spike2_h264() = default;

	// A thread of a clip's own (spike2_clip::set_ahead()) holds one of these from before it makes its
	// decoder until after it has let go of it: Windows' decoder is a COM object, and the thread joins
	// COM and leaves it again
	class on_thread
	{
	public:
		on_thread();
		~on_thread();
		on_thread(const on_thread &) = delete;
		on_thread &operator=(const on_thread &) = delete;
	private:
		bool m_joined;
	};
	// Whether the process is ending and its other threads are gone: none is to be waited for
	static bool process_ending();

	// One access unit, Annex B (start codes; the parameter sets before a key frame); the picture it
	// holds comes out with its tag, now or later (the decoder puts B pictures in the order they are
	// shown). false: the decoder refused it, and that picture is lost
	virtual bool send(const uint8_t *data, size_t size, int64_t tag) = 0;
	// The end of the stream: the pictures the decoder still holds come out
	virtual void flush() = 0;
	// Forgets everything sent (a seek): the next access unit sent must be a key frame
	virtual void reset() = 0;
	// The next picture out, if there is one; `out`'s buffer is recycled
	bool receive(picture &out);

protected:
	spike2_h264() = default;
	// a picture to fill, with an I420 buffer for `w` x `h`; it goes out in the order filled
	picture &add(uint32_t w, uint32_t h, int64_t tag);
	void discard();

private:
	std::deque<picture> m_out;
	std::vector<std::vector<uint8_t>> m_spare;
};
