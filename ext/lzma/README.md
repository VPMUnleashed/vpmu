# LZMA SDK 23.01 (the C decoders)

The VPMU app's ROM builder reads a game's software packed in a .7z (Chicago Gaming's games, Stern Spike 1's ELG
titles) with these files: the 7z archive reader and the LZMA and LZMA2 decoders, with the branch filters 7zDec.c
links. They are LZMA SDK 23.01's `C` folder as MAME 0.288 carries it (`3rdparty/lzma/C`), the files the reader needs
and nothing else, unchanged. PPMd is off there (7zDec.c).

The LZMA SDK is public domain (lzma-sdk.txt, LICENSE).
