#!/usr/bin/env bash
# Builds a self-contained Windows chiaki-ctl in dist/chiaki-ctl (exe + DLLs).
# Run from an MSYS2 "UCRT64" shell after installing:
#   pacman -S --needed mingw-w64-ucrt-x86_64-{toolchain,cmake,ninja,pkgconf,SDL2,opus,openssl,curl}
set -euo pipefail

if [[ "${MSYSTEM:-}" != "UCRT64" ]]; then
	echo "Run this from the MSYS2 UCRT64 shell (MSYSTEM=UCRT64)." >&2
	exit 1
fi

cd "$(dirname "$0")/.."
git submodule update --init third-party/nanopb third-party/jerasure third-party/gf-complete 2>/dev/null || true

cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-win

out=dist/chiaki-ctl
rm -rf "$out"
mkdir -p "$out"
cp build-win/cli/chiaki-ctl.exe "$out/"

# bundle every DLL the exe pulls in from the UCRT64 prefix so it runs outside MSYS2.
# MSYS2's SDL2 is sdl2-compat, which LoadLibrary()s SDL3.dll at runtime, so ldd can't see it.
bins=("$out/chiaki-ctl.exe")
if [[ -f /ucrt64/bin/SDL3.dll ]] && grep -qa 'SDL3.dll' /ucrt64/bin/SDL2.dll; then
	bins+=(/ucrt64/bin/SDL3.dll)
fi
{ printf '%s\n' "${bins[@]:1}"; ldd "${bins[@]}" | awk '{print $3}'; } | grep -i '/ucrt64/' | sort -u | while read -r dll; do
	cp "$dll" "$out/"
done

cp README.md COPYING "$out/"
echo "Built $out:"
ls -1 "$out"
