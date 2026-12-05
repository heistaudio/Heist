#!/bin/bash
# Windows x64 C++ compiler (freestanding C++: no exceptions/RTTI/STL), clang 18 + lld, Wine's Windows
# headers + import libraries (kernel32, user32, gdi32, ucrtbase ...) + compiler-rt builtins
W=/root/wine/wine-11.19-amd64-wow64; WI=$W/include/wine; WL=$W/lib/wine/x86_64-windows
exec clang++ --target=x86_64-w64-windows-gnu -fuse-ld=lld -nostdinc -nostdinc++ \
  -isystem $WI/msvcrt -isystem $WI/windows -I$WI -D_WIN64 -DWIN32 -D_UCRT -mlong-double-64 \
  -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=c++17 -O2 "$@" -nostdlib -L$WL
