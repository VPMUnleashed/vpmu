#!/bin/bash
# license:BSD-3-Clause
# Local experiment: install a pinned, standalone Python into a NEW directory.
set -euo pipefail

if [[ $# != 1 ]]; then
  printf 'Usage: %s <new-python3.14-directory>\n' "$0" >&2
  exit 2
fi
if [[ "$(uname -s)" != Darwin || "$(uname -m)" != arm64 ]]; then
  printf 'This experimental runtime requires Apple Silicon macOS.\n' >&2
  exit 1
fi

parent="$(cd "$(dirname "$1")" && pwd -P)"
name="$(basename "$1")"
if [[ "$name" == . || "$name" == .. || -z "$name" ]]; then
  printf 'Please provide a new directory name.\n' >&2
  exit 1
fi
dest="$parent/$name"
if [[ -e "$dest" || -L "$dest" ]]; then
  printf 'Refusing to overwrite an existing path: %s\n' "$dest" >&2
  exit 1
fi
mkdir "$dest"
# Kept on failure, so an interrupted install cannot be mistaken for a ready runtime.
printf 'Installation incomplete; the directory was created by VPMU.\n' > "$dest/.vpmu-python-incomplete"
downloads="$(mktemp -d "$dest/.downloads.XXXXXXXX")"
cleanup() {
  rm -f "$downloads/python.tar.gz" "$downloads/pyyaml-6.0.3-cp314-cp314-macosx_11_0_arm64.whl" \
    "$downloads/oscpy-0.6.0-py2.py3-none-any.whl"
  rmdir "$downloads" 2>/dev/null || true
}
trap cleanup EXIT

fetch() {
  local url="$1" path="$2" hash="$3"
  /usr/bin/curl -fLsS --retry 2 --connect-timeout 15 --max-time 300 --speed-limit 1024 --speed-time 30 \
    --proto '=https' --proto-redir '=https' --tlsv1.2 "$url" -o "$path"
  printf '%s  %s\n' "$hash" "$path" | /usr/bin/shasum -a 256 -c -
}

fetch 'https://github.com/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.14.11%2B20261215-aarch64-apple-darwin-install_only_stripped.tar.gz' \
  "$downloads/python.tar.gz" '31560ea435133f1f81691492e56a84471e618ce242a835eb87e24c79c57c993c'
fetch 'https://files.pythonhosted.org/packages/bd/9c/4d95bb87eb2063d20db7b60faa3840c1b18025517ae857371c4dd55a6b3a/pyyaml-6.0.3-cp314-cp314-macosx_11_0_arm64.whl' \
  "$downloads/pyyaml-6.0.3-cp314-cp314-macosx_11_0_arm64.whl" '34d5fcd24b8445fadc33f9cf348c1047101756fd760b4dacb5c3e99755703310'
fetch 'https://files.pythonhosted.org/packages/d9/97/84e4e1054ce4e4ce95511e4f74a5de4e61802faaeaa55638393f0116b66b/oscpy-0.6.0-py2.py3-none-any.whl' \
  "$downloads/oscpy-0.6.0-py2.py3-none-any.whl" '88de3f67bb21fa094f8b782641158bc763a0b96a74f8d7d26556ada6eb5b363a'

/usr/bin/tar -xzf "$downloads/python.tar.gz" -C "$dest" --strip-components 1
unset PYTHONHOME PYTHONPATH
export PYTHONNOUSERSITE=1 PYTHONDONTWRITEBYTECODE=1
"$dest/bin/python3.14" -I -m pip --isolated install --no-index --no-deps \
  "$downloads/pyyaml-6.0.3-cp314-cp314-macosx_11_0_arm64.whl" \
  "$downloads/oscpy-0.6.0-py2.py3-none-any.whl"
"$dest/bin/python3.14" -I -c 'import ctypes, oscpy, sqlite3, yaml, zlib; assert yaml.safe_load("value: 42")["value"] == 42'
rm "$dest/.vpmu-python-incomplete"
printf 'Standalone Python installed in %s\n' "$dest"
printf 'This does not install or replace the VPMU plugin.\n'
