// license:BSD-3-Clause
//
// The display's sound decoders: miniaudio (public domain / MIT-0) with stb_vorbis (public domain) for Ogg. Every
// miniaudio function is static to this file (MA_API), so another copy elsewhere in the process does not clash.

#define MA_API static
#define MA_NO_DEVICE_IO
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4244 4245 4267 4305 4389 4456 4457 4505 4701 4702 4706)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

#define STB_VORBIS_HEADER_ONLY
#include "../../../ext/miniaudio/extras/stb_vorbis_static.c"
#define MINIAUDIO_IMPLEMENTATION
#include "../../../ext/miniaudio/miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "../../../ext/miniaudio/extras/stb_vorbis_static.c"

#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "av_decode.h"

#include <stdlib.h>
#include <string.h>

struct av_decoder {
	ma_decoder d;
};

static ma_encoding_format av_format_of(const char *ext)
{
	char e[8];
	size_t i;
	if (!ext) return ma_encoding_format_unknown;
	for (i = 0; ext[i] && i < sizeof e - 1; i++) e[i] = (char)((ext[i] >= 'A' && ext[i] <= 'Z') ? ext[i] + 32 : ext[i]);
	e[i] = 0;
	if (!strcmp(e, "wav")) return ma_encoding_format_wav;
	if (!strcmp(e, "flac")) return ma_encoding_format_flac;
	if (!strcmp(e, "mp3")) return ma_encoding_format_mp3;
	if (!strcmp(e, "ogg")) return ma_encoding_format_vorbis;
	return ma_encoding_format_unknown;
}

av_decoder *av_decoder_open(const void *data, size_t size, const char *ext, unsigned rate, unsigned long long *frames)
{
	ma_decoder_config c = ma_decoder_config_init(ma_format_s16, 2, rate);
	ma_uint64 n = 0;
	av_decoder *a = (av_decoder *)malloc(sizeof *a);
	if (frames) *frames = 0;
	if (!a || !data || !size) {
		free(a);
		return NULL;
	}
	c.encodingFormat = av_format_of(ext);
	if (ma_decoder_init_memory(data, size, &c, &a->d) != MA_SUCCESS) {
		/* by its contents, when the file's ending says something else */
		const int guessed = c.encodingFormat != ma_encoding_format_unknown;
		c.encodingFormat = ma_encoding_format_unknown;
		if (!guessed || ma_decoder_init_memory(data, size, &c, &a->d) != MA_SUCCESS) {
			free(a);
			return NULL;
		}
	}
	if (frames && ma_decoder_get_length_in_pcm_frames(&a->d, &n) == MA_SUCCESS) *frames = n;
	return a;
}

unsigned long long av_decoder_read(av_decoder *a, short *out, unsigned long long frames)
{
	ma_uint64 got = 0;
	if (!a || !frames) return 0;
	if (ma_decoder_read_pcm_frames(&a->d, out, frames, &got) != MA_SUCCESS && got == 0) return 0;
	return got;
}

void av_decoder_close(av_decoder *a)
{
	if (!a) return;
	ma_decoder_uninit(&a->d);
	free(a);
}
