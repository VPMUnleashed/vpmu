// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the volume of a game that plays its sounds itself, with SDL's mixer in its own process. The
// cabinet sets it on its sound card (amixer); here it scales what that mixer has mixed, before it goes to PinMAME's
// sound (Windows) or to this computer's (Linux), whose own volume is not touched. In VPMU's library in the game's process
// (ftd2xx.dll on Windows, libvpmu_video.so on Linux): proc_host.py gives the mixer vpmu_mix_gain as its last step, and
// the volume the game sets to vpmu_mix_volume. Plain C calls, for ctypes. Windows and Linux.

#if defined(_WIN32) || defined(__linux__)

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#define HOST_API extern "C" __declspec(dllexport)
#else
#define HOST_API extern "C" __attribute__((visibility("default")))
#endif

namespace {

// the samples SDL mixes in, by its numbers (SDL_audio.h: AUDIO_S16LSB, AUDIO_S32LSB, AUDIO_F32LSB)
constexpr int k_s16 = 0x8010, k_s32 = 0x8020, k_f32 = 0x8120;

std::atomic<float> g_volume { 1.0f };
std::atomic<int> g_format { 0 }, g_channels { 2 };
float g_was = 1.0f;     // the volume the last piece ended at (the mixer's thread)

inline void put(int16_t &s, double v) { s = int16_t(std::lround(v)); }
inline void put(int32_t &s, double v) { s = int32_t(std::llround(v)); }
inline void put(float &s, double v) { s = float(v); }

// a new volume is reached over this piece (a few hundredths of a second), so it does not click
template <class T> void scale(T *s, size_t frames, int channels, double from, double to)
{
	for (size_t i = 0; i < frames; i++) {
		const double v = from + (to - from) * double(i + 1) / double(frames);
		for (int c = 0; c < channels; c++, s++) put(*s, double(*s) * v);
	}
}

} // namespace

// the volume, 0 to 1: a share of the samples' level, as VPMU's display takes it (av_audio.h)
HOST_API void vpmu_mix_volume(double v)
{
	g_volume = float(std::clamp(v, 0.0, 1.0));
}

// what the mixer mixes in, SDL's number for it; 0: not one of ours, the volume does nothing
HOST_API int vpmu_mix_format(int format, int channels)
{
	g_format = format;
	g_channels = channels;
	return (format == k_s16 || format == k_s32 || format == k_f32) && channels > 0 ? 1 : 0;
}

// SDL_mixer's Mix_SetPostMix
HOST_API void vpmu_mix_gain(void *, unsigned char *stream, int size)
{
	const double from = g_was, to = g_volume;
	g_was = float(to);
	const int format = g_format, channels = g_channels;
	if ((from == 1.0 && to == 1.0) || !stream || size <= 0 || channels <= 0) return;
	const size_t frames = size_t(size) / size_t(channels) / (format == k_s16 ? 2 : 4);
	if (format == k_s16) scale(reinterpret_cast<int16_t *>(stream), frames, channels, from, to);
	else if (format == k_s32) scale(reinterpret_cast<int32_t *>(stream), frames, channels, from, to);
	else if (format == k_f32) scale(reinterpret_cast<float *>(stream), frames, channels, from, to);
}

#endif // _WIN32 || __linux__
