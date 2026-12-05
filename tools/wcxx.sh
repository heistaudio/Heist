#!/bin/bash
# Windows x64 C++ compiler (freestanding C++: no exceptions/RTTI/STL), clang 18 + lld, Wine's Windows
# headers + import libraries (kernel32, user32, gdi32, ucrtbase ...) + compiler-rt builtins
# WINE_DIR: a Wine build with its Windows headers (include/wine) and x86_64 import libraries (lib/wine/x86_64-windows)
W=${WINE_DIR:?set WINE_DIR to a Wine build folder (with include/wine and lib/wine/x86_64-windows)}
WI=$W/include/wine; WL=$W/lib/wine/x86_64-windows
exec clang++ --target=x86_64-w64-windows-gnu -fuse-ld=lld -nostdinc -nostdinc++ \
  -isystem $WI/msvcrt -isystem $WI/windows -I$WI -D_WIN64 -DWIN32 -D_UCRT -mlong-double-64 \
  -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=c++17 -O2 "$@" -nostdlib -L$WL
