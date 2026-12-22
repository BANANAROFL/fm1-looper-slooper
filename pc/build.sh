#!/bin/sh
# Builds FM1Sampler.exe with MinGW-w64.  pc/build.sh CREATOR_REPO  (a checkout of github.com/ferluht/fm1-sampler)
set -e
creator=$(cd "$1" && pwd)
cd "$(dirname "$0")"
e="$creator/engine"
inc="-I. -Ibuild -I$e/dsp -I$e/session -I$e/app -I$e/ui -I$e/3rdparty/kissfft"
python gen_resources.py "$creator" build
windres --codepage=65001 build/resources.rc -O coff -o build/resources.o
gcc -O2 -c "$e/3rdparty/kissfft/kiss_fft.c" -o build/kiss_fft.o
gcc -O2 -I"$e/3rdparty/kissfft" -c "$e/3rdparty/kissfft/kiss_fftr.c" -o build/kiss_fftr.o
g++ -std=c++20 -O2 -w -include cstdint -include algorithm -include cstring -include cmath -DSAMPLERATE=44100 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE $inc \
  main_win.cpp "$e"/dsp/*.cpp "$e"/session/*.cpp "$e"/app/*.cpp "$e"/ui/*.cpp \
  build/kiss_fft.o build/kiss_fftr.o build/resources.o \
  -o build/FM1Sampler.exe -static -mwindows -municode \
  -lgdiplus -lwinmm -lmfplat -lmfreadwrite -lmfuuid -lole32 -loleaut32 -luuid -lcomdlg32 -lshell32 -lgdi32 -luser32 -lavrt -lksuser -lpthread
strip build/FM1Sampler.exe
# one file to run anywhere: nothing but Windows' own DLLs
if objdump -p build/FM1Sampler.exe | grep -i 'DLL Name' | grep -iE 'libstdc|libgcc|winpthread'; then echo "needs a DLL it does not carry"; exit 1; fi
