// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the LCD's video clips
//
// A Spike 2 title's clips (assets/lcd/.../*.asset) are QuickTime files holding H.264 video, most
// Constrained Baseline, some Main or High (and, in a few, AAC audio). On the board the game plays
// them through gstreamer (filesrc ! qtdemux ! queue ! vpudec ! fakesink) and the i.MX6's VPU decodes
// them; here the host does both: a QuickTime demuxer for the video track's samples, and the
// operating system's own H.264 decoder for the pictures (spike2_h264.h: Windows' Media Foundation,
// FFmpeg's libavcodec on Linux and macOS; none is compiled in), which come out as I420 - the format
// the game asks vpudec for and maps as a GL_VIV_I420 texture. Without a decoder a clip plays without
// pictures, on time.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "spike2_h264.h"

class spike2_clip
{
public:
	spike2_clip();
	~spike2_clip();
	spike2_clip(const spike2_clip &) = delete;
	spike2_clip &operator=(const spike2_clip &) = delete;

	// Parses a QuickTime/MP4 file's video track; false, with the reason, when there is none this
	// can play. The clip holds the file...
	bool open(std::vector<uint8_t> file, std::string &error);
	// ... or reads it where it lies: `size` bytes at `data`, which outlive the clip (a set file,
	// mapped). Its index (the moov box) is read now and each picture's bytes as it is decoded, as
	// the machine's filesrc reads it - a song's clip is 80-400 MB (Led Zeppelin), and reading it
	// whole stopped the machine for seconds
	bool open(const uint8_t *data, size_t size, std::string &error);

	uint32_t width() const { return m_width; }
	uint32_t height() const { return m_height; }
	uint64_t duration_ns() const { return m_duration_ns; }
	size_t frames() const { return m_samples.size(); }
	uint64_t frame_pts_ns(size_t i) const;
	// Bytes of one I420 picture: Y, then U, then V, each plane its width wide
	size_t picture_bytes() const { return size_t(m_width) * m_height * 3 / 2; }

	// The next picture in presentation order, decoded into out (picture_bytes()); false at the end
	bool decode_next(uint8_t *out, uint64_t &pts_ns);
	// Picks up decoding at the picture shown at ns (from the key frame before it)
	void seek(uint64_t ns);

	// Decoding ahead (after vpmu pull request 15): a thread of the clip's own decodes its next
	// pictures, up to `pictures` before decode_next() asks for them, so the machine's thread does not
	// stand still while the decoder works. What the machine gets is the same, picture for picture and at
	// the same emulated time, on any PC: decode_next() waits for a picture that is not ready, as it waits
	// for the decoder without the thread - the first one, after the start and each seek, and any other on a
	// PC that decodes too slowly. Set before the first picture; 0: no thread
	void set_ahead(unsigned pictures) { m_pictures_ahead = pictures; }
	// The clip plays: its next pictures can be decoded from now on (decode_next() does this too). A seek
	// stops it: a game goes back to the start of a clip it is done with
	void start_ahead();
	// The game is done with the clip: its thread ends after the picture it is at. The clip can be let go
	// of without a wait once has_ended(); its destructor waits for the thread
	void end_ahead();
	bool has_ended() const;
	// The bytes of the file the clip holds itself (none when it reads the file where it lies)
	size_t file_bytes() const { return m_file.size(); }
	// Whether its pictures can be decoded: the system has an H.264 decoder (spike2_h264::available())
	static bool can_decode(std::string &why) { return spike2_h264::available(why); }

private:
	struct sample { uint64_t offset; uint32_t size; int64_t dts, pts; bool key; };

	std::vector<uint8_t> m_file;            // the file, when the clip holds it
	const uint8_t *m_data = nullptr;        // the file's bytes, wherever they are
	size_t m_size = 0;
	// A clip read where it lies has the set read its next bytes ahead of the decoder (spike2_set::
	// read_ahead()), from the first picture it decodes - not when it opens: a game opens clips it
	// does not play (Led Zeppelin a 205 MB song's, then another's; about a third of the clips
	// opened in our harness never played) - this far, asked for again when the decoder is half
	// way there. 8 MB is some 10 s of a Led Zeppelin song
	static constexpr uint64_t READ_AHEAD = 8u << 20;
	uint64_t m_ahead_to = 0;                // the file's bytes asked for, up to here
	void ahead(uint64_t offset);
	std::vector<sample> m_samples;          // in decode order
	std::vector<uint8_t> m_parameter_sets;  // SPS and PPS, Annex B
	uint32_t m_nal_length = 4;
	uint8_t m_profile = 0;                  // the stream's profile_idc: 66 = Baseline (no B pictures)
	uint32_t m_timescale = 1;
	uint32_t m_width = 0, m_height = 0;
	uint64_t m_duration_ns = 0;
	size_t m_next = 0;                      // the next sample to feed the decoder
	bool m_flushed = false;                 // every sample fed, and the decoder told the stream ended
	uint64_t m_skip_before_ns = 0;          // after a seek: pictures before this are decoded, not shown
	// the decoder, made when the first picture is wanted (a game opens clips it never plays); none
	// when the system has none
	std::unique_ptr<spike2_h264> m_decoder;
	bool m_no_decoder = false;
	bool m_decoder_fresh = true;            // nothing fed since it was made or reset
	spike2_h264::picture m_picture;
	std::vector<uint8_t> m_annexb;

	// the thread that decodes ahead, once it runs: the decoder and where it is in the file (m_next to
	// m_annexb, m_ahead_to) are its own from then on
	struct ahead_thread;
	std::unique_ptr<ahead_thread> m_ahead;
	unsigned m_pictures_ahead = 0;
	void decode_ahead();

	bool parse(std::string &error);
	void feed(size_t index);
	void seek_to(uint64_t ns);
	bool decode_picture(uint64_t &pts_ns);
	void take(const spike2_h264::picture &picture, uint8_t *out) const;
};
