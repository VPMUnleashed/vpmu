#!/usr/bin/env bash
# license:BSD-3-Clause
#
# VPMU's own Python 2.7 for Linux x86_64: the Python a P-ROC game's set holds (player/linux/python/), as
# python27_linux_kit's vpmu-python-2.7.18-linux-x86_64.zip (src/vpmu-app/rombuild/sets_data.cpp). python.org
# publishes no Python 2.7 for Linux, so this builds it from python.org's source, and the libraries the games' modules
# need (zlib, bzip2, SQLite, libffi) from their makers' sources into it, statically: the Python needs nothing on the
# computer but its C library. It is relocatable (it finds its home from where bin/python2.7 lies) and is installed
# nowhere: everything lands below the work folder.
#
#   scripts/proc/build-python27-linux.sh [work folder]       (default: ./build-python27)
#
# Out:
#   <work>/out/vpmu-python-2.7.18-linux-x86_64.zip   the set's Python: bin/python2.7, lib/python2.7, LICENSE.txt,
#                                                    licences/ (its size and SHA-256 printed for the kit)
#   <work>/python                                    the whole install, headers included: CMake's
#                                                    PINMAME_PROC_PYTHON27, which pinproc.so is built against
#
# The published zip (release python-2.7.18-linux-2: 5,517,693 B, SHA-256 1b0cc1a148a1b5e6...) was made by this
# script on Debian 13 with gcc 14.2, its work folder /root/vpmu-py27. The work folder's path is written into the
# zip (lib/python2.7/_sysconfigdata.py and config/Makefile), so the same bytes come out only from that path and compiler.
#
# The sources are fetched once into <work>/src, each checked by its SHA-256. The build runs inside bubblewrap when
# it is there: the computer read-only, the work folder the only place written, and no network.
#
# Needs: bash, curl, sha256sum, tar, make, a C compiler, zip, strip; bwrap (optional, recommended).

set -euo pipefail

PY_VER=2.7.18
ZIP_NAME=vpmu-python-${PY_VER}-linux-x86_64.zip

# name|url|sha256
SOURCES=(
	"Python-2.7.18.tgz|https://www.python.org/ftp/python/2.7.18/Python-2.7.18.tgz|da3080e3b488f648a3d7a4560ddee895284c3380b11d6de75edb986526b9a814"
	"zlib-1.3.1.tar.gz|https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz|9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
	"bzip2-1.0.8.tar.gz|https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz|ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269"
	"sqlite-autoconf-3460100.tar.gz|https://www.sqlite.org/2024/sqlite-autoconf-3460100.tar.gz|67d3fe6d268e6eaddcae3727fce58fcc8e9c53869bdd07a0c61e38ddf2965071"
	"libffi-3.4.6.tar.gz|https://github.com/libffi/libffi/releases/download/v3.4.6/libffi-3.4.6.tar.gz|b0dea9df23c863a7a50e825440f3ebffabd65df1497108e5d437747843895a4e"
)

say() { printf '%s\n' "$*" >&2; }
die() { say "build-python27-linux: $*"; exit 1; }

# ---------------------------------------------------------------- the build (inside the sandbox)
build() {
	# __DATE__ and __TIME__ in the interpreter: Python 2.7.18's release day, so every build is the same
	export SOURCE_DATE_EPOCH=1587340800
	local work=$1
	local src=$work/src deps=$work/deps tree=$work/tree prefix=$work/python stage=$work/stage out=$work/out
	local jobs
	jobs=$(nproc 2>/dev/null || echo 4)
	rm -rf "$deps" "$tree" "$prefix" "$stage" "$out"
	mkdir -p "$deps" "$tree" "$out"
	export TMPDIR=$work/tmp
	mkdir -p "$TMPDIR"

	unpack() { tar -xf "$src/$1" -C "$tree"; }

	# GCC 14 makes these errors; Python 2.7's C (and configure's tests) predate that
	local old_c="-Wno-error=implicit-function-declaration -Wno-error=implicit-int -Wno-error=incompatible-pointer-types -Wno-error=int-conversion"

	say "== zlib"
	unpack zlib-1.3.1.tar.gz
	(cd "$tree/zlib-1.3.1" && CFLAGS="-O2 -fPIC" ./configure --static --prefix="$deps" >/dev/null && make -j"$jobs" >/dev/null && make install >/dev/null)

	say "== bzip2"
	unpack bzip2-1.0.8.tar.gz
	(cd "$tree/bzip2-1.0.8" && make -j"$jobs" libbz2.a CFLAGS="-O2 -fPIC -D_FILE_OFFSET_BITS=64" >/dev/null \
		&& install -m 644 bzlib.h "$deps/include/" && install -m 644 libbz2.a "$deps/lib/")

	say "== SQLite"
	unpack sqlite-autoconf-3460100.tar.gz
	(cd "$tree/sqlite-autoconf-3460100" && CFLAGS="-O2 -fPIC" ./configure --prefix="$deps" --disable-shared --enable-static \
		--disable-readline --disable-editline >/dev/null && make -j"$jobs" >/dev/null && make install >/dev/null)

	say "== libffi"
	unpack libffi-3.4.6.tar.gz
	(cd "$tree/libffi-3.4.6" && CFLAGS="-O2 -fPIC" ./configure --prefix="$deps" --libdir="$deps/lib" --disable-shared --enable-static \
		--disable-docs --disable-multi-os-directory >/dev/null && make -j"$jobs" >/dev/null && make install >/dev/null)
	# only the static libraries below deps: the linker takes them before the computer's shared ones
	find "$deps/lib" -name '*.so*' -delete

	say "== Python $PY_VER"
	unpack Python-2.7.18.tgz
	(
		cd "$tree/Python-2.7.18"
		# ucs4: the games' manylinux wheels are cp27mu; the system's ffi: ours, from deps
		./configure --prefix="$prefix" --enable-unicode=ucs4 --without-ensurepip --with-system-ffi \
			CFLAGS="-O2 -fPIC $old_c" CPPFLAGS="-I$deps/include" LDFLAGS="-L$deps/lib" \
			PKG_CONFIG_PATH="$deps/lib/pkgconfig" PKG_CONFIG_LIBDIR="$deps/lib/pkgconfig" >"$work/python-configure.log" 2>&1 \
			|| { tail -30 "$work/python-configure.log" >&2; exit 1; }
		make -j"$jobs" >"$work/python-make.log" 2>&1 || { tail -40 "$work/python-make.log" >&2; exit 1; }
		make install >"$work/python-install.log" 2>&1 || { tail -40 "$work/python-install.log" >&2; exit 1; }
	)
	grep -A30 "Python build finished" "$work/python-make.log" | grep -i -E "necessary bits|failed|not found" -A6 >&2 || true

	local py=$prefix/bin/python2.7
	say "== checks"
	"$py" -E -s -c '
import sys
assert sys.maxunicode == 0x10FFFF, "not ucs4"
import zlib, bz2, sqlite3, ctypes, _ctypes, select, _socket, mmap, binascii, _json, datetime, array, unicodedata
import _multiprocessing, hashlib, pyexpat, cPickle, cStringIO, _struct, math, time, _random, itertools, operator
import fcntl, termios, resource, grp, _locale, _csv, _functools, _io, zipimport, _elementtree
assert sqlite3.sqlite_version_info >= (3, 46)
print("Python %s, SQLite %s, zlib %s" % (sys.version.split()[0], sqlite3.sqlite_version, zlib.ZLIB_VERSION))
' >&2
	say "== the set's Python"
	mkdir -p "$stage/bin" "$stage/licences"
	cp "$py" "$stage/bin/python2.7"
	cp -a "$prefix/lib/python2.7" "$stage/lib-tmp"
	mkdir -p "$stage/lib"
	mv "$stage/lib-tmp" "$stage/lib/python2.7"
	local l=$stage/lib/python2.7
	# what no game runs: the tests, Tk, IDLE, 2to3, pip's bootstrap, the static library
	rm -rf "$l/test" "$l/lib-tk" "$l/idlelib" "$l/lib2to3" "$l/ensurepip" "$l/bsddb/test" "$l/ctypes/test" \
		"$l/distutils/tests" "$l/json/tests" "$l/sqlite3/test" "$l/unittest/test" "$l/email/test" "$l/site-packages"/*
	find "$l" -name 'libpython2.7.a' -delete
	# the modules that would tie the set to the computer's OpenSSL, ncurses and libcrypt
	rm -f "$l"/lib-dynload/{_ssl,_hashlib,_curses,_curses_panel,crypt,readline}.so
	# no compiled files: they carry the time they were made, and VPMU runs Python with -B anyway
	find "$l" \( -name '*.pyo' -o -name '*.pyc' \) -delete
	find "$l" -depth -type d -name '__pycache__' -exec rm -rf {} +
	strip --strip-unneeded "$stage/bin/python2.7" "$l"/lib-dynload/*.so
	cp "$tree/Python-2.7.18/LICENSE" "$stage/LICENSE.txt"
	cp "$tree/zlib-1.3.1/LICENSE" "$stage/licences/zlib.txt"
	cp "$tree/bzip2-1.0.8/LICENSE" "$stage/licences/bzip2.txt"
	cp "$tree/libffi-3.4.6/LICENSE" "$stage/licences/libffi.txt"
	printf 'SQLite is in the public domain: https://www.sqlite.org/copyright.html\n' >"$stage/licences/sqlite.txt"
	{
		printf 'VPMU'"'"'s Python %s for Linux x86_64, built by scripts/proc/build-python27-linux.sh from:\n' "$PY_VER"
		for s in "${SOURCES[@]}"; do IFS='|' read -r n u h <<<"$s"; printf '  %s  %s\n' "$h" "$u"; done
		printf 'zlib, bzip2, SQLite and libffi are built into it statically.\n'
	} >"$stage/licences/README.txt"
	# nothing but the C library's own parts: zlib, bzip2, SQLite and libffi are inside, the rest is gone
	local f n bad=0
	for f in "$stage/bin/python2.7" "$l"/lib-dynload/*.so; do
		for n in $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
			case $n in
			libc.so.6 | libm.so.6 | libpthread.so.0 | libdl.so.2 | libutil.so.1 | librt.so.1 | ld-linux-x86-64.so.2) ;;
			*) printf '  %s needs %s\n' "${f#"$stage"/}" "$n" >&2; bad=1 ;;
			esac
		done
	done
	[ $bad = 0 ] || die "the staged Python links the computer's libraries above"
	# the stage's own Python runs from where it lies
	"$stage/bin/python2.7" -E -s -B -c 'import sys, sqlite3, bz2, ctypes; assert sys.prefix == sys.argv[1], sys.prefix' "$stage" \
		|| die "the staged Python does not find its home"

	# a zip with no symlinks, files in order, every time the same date (2020-04-20, Python 2.7.18's)
	(cd "$stage" && find . -type l -delete && find . -exec touch -h -d '2020-04-20 00:00:00 UTC' {} + \
		&& find . -type f | LC_ALL=C sort | sed 's|^\./||' | TZ=UTC zip -X -q -9 "$out/$ZIP_NAME" -@)
}

# ---------------------------------------------------------------- the sources, then the build in its sandbox
if [ "${1:-}" = "--inside" ]; then
	build "$2"
	exit 0
fi

WORK=$(realpath -m "${1:-$PWD/build-python27}")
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
say "  headers: $WORK/python (CMake: -DPINMAME_PROC_PYTHON27=$WORK/python)"
