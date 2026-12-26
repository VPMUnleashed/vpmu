# zstd (Zstandard's decoder)

The VPMU app's ROM builder reads a file packed with Zstandard (a partition backup on an installer image) with
these files: the decoder of zstd 1.5.6 (`lib/zstd.h`, `lib/zstd_errors.h`, `lib/common`, `lib/decompress`), from
the release's source archive (zstd-1.5.6.tar.gz, SHA-256
8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1), unchanged. The encoder, the dictionary
builder, the legacy formats, the thread pool and the x86-64 assembly (`huf_decompress_amd64.S`) are left out: it is
built with `ZSTD_DISABLE_ASM` and `ZSTD_LEGACY_SUPPORT=0`.

BSD licence (`LICENSE`): zstd is offered under it or GPLv2, and is taken here under the BSD one.
