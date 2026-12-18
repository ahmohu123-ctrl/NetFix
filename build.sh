#!/usr/bin/env bash
# يبني NetFix.exe لويندوز من أي لينكس/ماك. محتاج zig بس (مفيش mingw ولا ويندوز).
set -e
ZIG=${ZIG:-zig}
SRC=src/netfix.c
FLAGS="-O2 -Wall -DUNICODE -D_UNICODE -Wl,--subsystem,windows"
LIBS="-luser32 -lgdi32 -lcomctl32 -lshell32 -lws2_32 -liphlpapi -ladvapi32"

# 32-bit: يشتغل على ويندوز 32 و64
$ZIG cc -target x86-windows-gnu   $FLAGS -o NetFix.exe    $SRC $LIBS
# 64-bit (اختياري)
$ZIG cc -target x86_64-windows-gnu $FLAGS -o NetFix-x64.exe $SRC $LIBS

echo "تم. الملفات: NetFix.exe و NetFix-x64.exe"
