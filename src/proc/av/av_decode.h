// license:BSD-3-Clause
//
// The display's sound decoders (av_decode.c): a sound file in memory (WAV, FLAC, MP3: miniaudio's; Ogg Vorbis:
// stb_vorbis) to 16-bit stereo at the mixer's rate. C, so that all of miniaudio stays in that one file.

#ifndef VPMU_PROC_AV_DECODE_H
#define VPMU_PROC_AV_DECODE_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct av_decoder av_decoder;

/* ext: the file's ending ("wav", "ogg", ...; a guess, the contents decide when it is wrong). frames: its length at
   rate, 0 when it is not known before the end. NULL: not a sound file this can read */
av_decoder *av_decoder_open(const void *data, size_t size, const char *ext, unsigned rate, unsigned long long *frames);
/* up to frames frames, interleaved left/right, into out; fewer at the end */
unsigned long long av_decoder_read(av_decoder *d, short *out, unsigned long long frames);
void av_decoder_close(av_decoder *d);

#ifdef __cplusplus
}
#endif

#endif
