# infback9 (zlib's Deflate64 decoder)

The VPMU app's ROM builder reads a zip entry packed with Deflate64 (zip method 9) with these files: zlib's
`contrib/infback9`, Mark Adler's decoder for it, as zlib 1.3.1 has it and MAME 0.288 carries it
(`3rdparty/zlib/contrib/infback9`), unchanged. It uses zlib's `zutil.h` and `zutil.c` (`ext/zlib`).

zlib licence, as zlib itself (`ext/zlib/LICENSE`).
