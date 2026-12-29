#!/usr/bin/env bash
# license:BSD-3-Clause
#
# VPMU's own Python 3.14 for Linux x86_64: the Python in the set of a P-ROC game made for it (Galactic Tank Force;
# player/linux/python/), as python314_linux_kit's vpmu-python-3.14.11-linux-x86_64.zip
# (src/vpmu-app/rombuild/sets_data.cpp). python.org publishes no Python for Linux, so this builds it from python.org's
# source, and the libraries its modules need (zlib, bzip2, xz, libffi) from their makers' sources into it, statically:
# the Python needs nothing on the computer but its C library. It is relocatable (it finds its home from where
# bin/python3.14 lies) and is installed nowhere: everything lands below the work folder. build-python27-linux.sh is the
# same for Python 2.7.
#
#   scripts/proc/build-python314-linux.sh [work folder]       (default: ./build-python314)
#
# Out:
#   <work>/out/vpmu-python-3.14.11-linux-x86_64.zip   the set's Python: bin/python3.14, lib/python3.14, LICENSE.txt,
#                                                     licences/ (its size and SHA-256 printed for the kit)
#   <work>/python                                     the whole install, headers included: CMake's
#                                                     PINMAME_PROC_PYTHON314, which Python 3.14's pinproc is built against
#
# The work folder's path and the compiler are written into the zip (lib/python3.14/_sysconfigdata*.py), so the same
# bytes come out only from the same ones.
#
# The sources are fetched once into <work>/src, each checked by its SHA-256. The build runs inside bubblewrap when
# it is there: the computer read-only, the work folder the only place written, and no network.
#
# Needs: bash, curl, sha256sum, tar, make, a C compiler, pkg-config, zip, strip, readelf; bwrap (optional,
# recommended).

set -euo pipefail

PY_VER=3.14.11
ZIP_NAME=vpmu-python-${PY_VER}-linux-x86_64.zip

# name|url|sha256
SOURCES=(
	"Python-3.14.11.tgz|https://www.python.org/ftp/python/3.14.11/Python-3.14.11.tgz|f5ef0f2eee3292c1f4bc08318f5325fa1fbb050d1f1182ec44f261492281a1c4"
	"zlib-1.3.1.tar.gz|https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz|9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
	"bzip2-1.0.8.tar.gz|https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz|ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269"
	"xz-5.8.5.tar.gz|https://github.com/tukaani-project/xz/releases/download/v5.8.5/xz-5.8.5.tar.gz|7393bd41ebac79c9817547f27b599a55db5574978f5902453f5a9e6665fec789"
	"libffi-3.4.6.tar.gz|https://github.com/libffi/libffi/releases/download/v3.4.6/libffi-3.4.6.tar.gz|b0dea9df23c863a7a50e825440f3ebffabd65df1497108e5d437747843895a4e"
)

say() { printf '%s\n' "$*" >&2; }
die() { say "build-python314-linux: $*"; exit 1; }

# ---------------------------------------------------------------- the build (inside the sandbox)
build() {
	# __DATE__ and __TIME__ in the interpreter: a fixed day, so every build is the same
	export SOURCE_DATE_EPOCH=1764547200
	local work=$1
	local src=$work/src deps=$work/deps tree=$work/tree prefix=$work/python stage=$work/stage out=$work/out
	local jobs
	jobs=$(nproc 2>/dev/null || echo 4)
	rm -rf "$deps" "$tree" "$prefix" "$stage" "$out"
	mkdir -p "$deps/include" "$deps/lib" "$tree" "$out"
	export TMPDIR=$work/tmp
	mkdir -p "$TMPDIR"

	unpack() { tar -xf "$src/$1" -C "$tree"; }

	say "== zlib"
	unpack zlib-1.3.1.tar.gz
	(cd "$tree/zlib-1.3.1" && CFLAGS="-O2 -fPIC" ./configure --static --prefix="$deps" >/dev/null && make -j"$jobs" >/dev/null && make install >/dev/null)

	say "== bzip2"
	unpack bzip2-1.0.8.tar.gz
	(cd "$tree/bzip2-1.0.8" && make -j"$jobs" libbz2.a CFLAGS="-O2 -fPIC -D_FILE_OFFSET_BITS=64" >/dev/null \
		&& install -m 644 bzlib.h "$deps/include/" && install -m 644 libbz2.a "$deps/lib/")

	say "== xz"
	unpack xz-5.8.5.tar.gz
	(cd "$tree/xz-5.8.5" && CFLAGS="-O2 -fPIC" ./configure --prefix="$deps" --libdir="$deps/lib" --disable-shared --enable-static \
		--disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo --disable-scripts --disable-doc --disable-nls >/dev/null \
		&& make -j"$jobs" >/dev/null && make install >/dev/null)

	say "== libffi"
	unpack libffi-3.4.6.tar.gz
	(cd "$tree/libffi-3.4.6" && CFLAGS="-O2 -fPIC" ./configure --prefix="$deps" --libdir="$deps/lib" --disable-shared --enable-static \
		--disable-docs --disable-multi-os-directory >/dev/null && make -j"$jobs" >/dev/null && make install >/dev/null)
	# only the static libraries below deps: the linker takes them before the computer's shared ones
	find "$deps/lib" -name '*.so*' -delete

	say "== Python $PY_VER"
	unpack Python-3.14.11.tgz
	(
		cd "$tree/Python-3.14.11"
		# pkg-config sees only deps, so configure takes none of the computer's own libraries from it; the modules it
		# builds with them all the same are left out below. bzip2 has no .pc file: its flags are given
		./configure --prefix="$prefix" --without-ensurepip --disable-test-modules \
			CFLAGS="-O2 -fPIC" CPPFLAGS="-I$deps/include" LDFLAGS="-L$deps/lib" \
			BZIP2_CFLAGS="-I$deps/include" BZIP2_LIBS="-L$deps/lib -lbz2" \
			PKG_CONFIG_PATH="$deps/lib/pkgconfig" PKG_CONFIG_LIBDIR="$deps/lib/pkgconfig" >"$work/python-configure.log" 2>&1 \
			|| { tail -30 "$work/python-configure.log" >&2; exit 1; }
		make -j"$jobs" >"$work/python-make.log" 2>&1 || { tail -40 "$work/python-make.log" >&2; exit 1; }
		make install >"$work/python-install.log" 2>&1 || { tail -40 "$work/python-install.log" >&2; exit 1; }
	)
	grep -E "necessary bits|Failed to build" -A6 "$work/python-make.log" >&2 || true

	local py=$prefix/bin/python3.14
	say "== checks"
	"$py" -E -s -c '
import sys
import zlib, bz2, lzma, ctypes, _ctypes, select, _socket, mmap, binascii, _json, datetime, array, unicodedata
import _multiprocessing, hashlib, pyexpat, pickle, _struct, math, time, _random, itertools, operator, _decimal, queue, uuid
import fcntl, termios, resource, grp, _locale, _csv, _functools, _io, zipimport, _elementtree, asyncio, _asyncio
hashlib.md5(b"x"), hashlib.sha1(b"x"), hashlib.sha256(b"x")
assert bz2.decompress(bz2.compress(b"x")) == lzma.decompress(lzma.compress(b"x")) == b"x"
print("Python %s, zlib %s" % (sys.version.split()[0], zlib.ZLIB_VERSION))
' >&2
	say "== the set's Python"
	mkdir -p "$stage/bin" "$stage/licences"
	cp "$py" "$stage/bin/python3.14"
	cp -a "$prefix/lib/python3.14" "$stage/lib-tmp"
	mkdir -p "$stage/lib"
	mv "$stage/lib-tmp" "$stage/lib/python3.14"
	local l=$stage/lib/python3.14
	# what no game runs: the tests, Tk, IDLE, turtle, pip's bootstrap, the static library with its build files
	rm -rf "$l/test" "$l/tkinter" "$l/idlelib" "$l/turtledemo" "$l/turtle.py" "$l/ensurepip" "$l/site-packages"/* "$l"/config-3.14-*
	# the modules that would tie the set to the computer's OpenSSL, SQLite, ncurses, readline, gdbm, libuuid, Tk and zstd
	rm -f "$l"/lib-dynload/{_ssl,_hashlib,_sqlite3,_curses,_curses_panel,readline,_dbm,_gdbm,_uuid,_tkinter,_zstd}.cpython-*.so
	# no compiled files: they carry the time they were made, and VPMU runs Python with -B anyway
	find "$l" -name '*.pyc' -delete
	find "$l" -depth -type d -name '__pycache__' -exec rm -rf {} +
	strip --strip-unneeded "$stage/bin/python3.14" "$l"/lib-dynload/*.so
	cp "$tree/Python-3.14.11/LICENSE" "$stage/LICENSE.txt"
	cp "$tree/zlib-1.3.1/LICENSE" "$stage/licences/zlib.txt"
	cp "$tree/bzip2-1.0.8/LICENSE" "$stage/licences/bzip2.txt"
	cp "$tree/libffi-3.4.6/LICENSE" "$stage/licences/libffi.txt"
	cp "$tree/xz-5.8.5/COPYING" "$stage/licences/xz.txt"
	{
		printf 'VPMU'"'"'s Python %s for Linux x86_64, built by scripts/proc/build-python314-linux.sh from:\n' "$PY_VER"
		for s in "${SOURCES[@]}"; do IFS='|' read -r n u h <<<"$s"; printf '  %s  %s\n' "$h" "$u"; done
		printf 'zlib, bzip2, xz (liblzma) and libffi are built into it statically.\n'
	} >"$stage/licences/README.txt"
	# nothing but the C library's own parts: zlib, bzip2, xz and libffi are inside, the rest is gone
	local f n bad=0
	for f in "$stage/bin/python3.14" "$l"/lib-dynload/*.so; do
		for n in $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
			case $n in
			libc.so.6 | libm.so.6 | libpthread.so.0 | libdl.so.2 | libutil.so.1 | librt.so.1 | ld-linux-x86-64.so.2) ;;
			*) printf '  %s needs %s\n' "${f#"$stage"/}" "$n" >&2; bad=1 ;;
			esac
		done
	done
	[ $bad = 0 ] || die "the staged Python links the computer's libraries above"
	# the stage's own Python runs from where it lies
	"$stage/bin/python3.14" -E -s -B -c 'import sys, lzma, bz2, ctypes; assert sys.prefix == sys.argv[1], sys.prefix' "$stage" \
		|| die "the staged Python does not find its home"

	# a zip with no symlinks, files in order, every time the same date
	(cd "$stage" && find . -type l -delete && find . -exec touch -h -d '2025-12-01 00:00:00 UTC' {} + \
		&& find . -type f | LC_ALL=C sort | sed 's|^\./||' | TZ=UTC zip -X -q -9 "$out/$ZIP_NAME" -@)
}

# ---------------------------------------------------------------- the sources, then the build in its sandbox
if [ "${1:-}" = "--inside" ]; then
	build "$2"
	exit 0
fi

WORK=$(realpath -m "${1:-$PWD/build-python314}")
mkdir -p "$WORK/src"
for s in "${SOURCES[@]}"; do
	IFS='|' read -r name url sha <<<"$s"
	f=$WORK/src/$name
	if [ ! -f "$f" ] || [ "$(sha256sum "$f" | cut -d' ' -f1)" != "$sha" ]; then
		say "fetching $url"
		curl -fsSL -o "$f.part" "$url" || die "cannot fetch $url"
		mv "$f.part" "$f"
	fi
	[ "$(sha256sum "$f" | cut -d' ' -f1)" = "$sha" ] || die "$name is not the file this script knows (SHA-256)"
done

SELF=$(realpath "$0")
if command -v bwrap >/dev/null && [ "${VPMU_BUILD_SANDBOX:-1}" != 0 ]; then
	say "building inside bubblewrap: the computer read-only, $WORK written, no network"
	bwrap --ro-bind / / --dev /dev --proc /proc --tmpfs /tmp --bind "$WORK" "$WORK" \
		--ro-bind "$SELF" "$SELF" --unshare-net --unshare-pid --unshare-ipc --die-with-parent \
		bash "$SELF" --inside "$WORK"
else
	say "building without a sandbox (no bwrap, or VPMU_BUILD_SANDBOX=0)"
	bash "$SELF" --inside "$WORK"
fi

Z=$WORK/out/$ZIP_NAME
say ""
say "$Z"
say "  size:    $(stat -c %s "$Z")"
say "  sha256:  $(sha256sum "$Z" | cut -d' ' -f1)"
say "  headers: $WORK/python (CMake: -DPINMAME_PROC_PYTHON314=$WORK/python)"
