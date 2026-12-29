#!/bin/sh
# Builds the plugin alone, without building Holyland again: against the built game's exports (Git Bash).
#   ./build.sh "<Holyland's folder>" "<the built kf4.exe>" <a folder for temporary files>
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$1/content/src"; tools="$1/content/toolchain"; exe="$2"; tmp="$3"
bin="$tools/llvm-mingw/bin"; sdl="$tools/SDL3/x86_64-w64-mingw32"; rml="$src/third_party/rmlui/Include"
mkdir -p "$tmp" "$here/bin/windows-x64"
"$bin/llvm-objdump.exe" -p "$exe" > "$tmp/exports.txt"
{ echo "LIBRARY kf4.exe"; echo "EXPORTS"; awk '/Export Table/{t=1} t && $1 ~ /^[0-9]+$/ && $2 ~ /^0x/ {print "\"" $3 "\""}' "$tmp/exports.txt"; } > "$tmp/kf4.def"
"$bin/llvm-dlltool.exe" -m i386:x86-64 -d "$tmp/kf4.def" -l "$tmp/libkf4.a"
printf '#include "holyland_mod.h"\nHL_EXPORT const char hl_mod_game_interface[] = "%s";\n' \
    "$(tr -d '\r\n' < "$src/modding/game_interface.txt")" > "$tmp/interface.c"
"$bin/x86_64-w64-mingw32-clang.exe" -O2 -I "$src/modding/include" -c "$tmp/interface.c" -o "$tmp/interface.o"
"$bin/x86_64-w64-mingw32-clang.exe" -O2 -Wall -fvisibility=hidden -fno-strict-aliasing -fwrapv -ffp-contract=off -fsigned-char \
    -fno-common -fgnu89-inline -fno-delete-null-pointer-checks -fno-stack-protector -mno-ms-bitfields \
    -Werror=pointer-to-int-cast -Werror=int-to-pointer-cast -Werror=implicit-function-declaration -Werror=int-conversion \
    -I "$src/modding/include" -I "$src/port/include" -I "$src/decomp/src/game" -c "$here/src/weapon.c" -o "$tmp/weapon.o"
"$bin/x86_64-w64-mingw32-clang++.exe" -std=c++20 -O2 -Wall -Wextra -shared -fvisibility=hidden -DRMLUI_STATIC_LIB \
    -I "$src/modding/include" -I "$src/port/include" -isystem "$rml" -isystem "$sdl/include" \
    "$here/src/plugin.cpp" "$tmp/weapon.o" "$tmp/interface.o" "$tmp/libkf4.a" "$sdl/lib/libSDL3.dll.a" -s \
    -o "$here/bin/windows-x64/visible_weapon.dll"
echo built
