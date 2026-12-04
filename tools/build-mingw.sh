#!/bin/sh
# Cross-build the Windows executables with MinGW-w64 (Linux / WSL / MSYS2).
#   sh tools/build-mingw.sh            -> build-win/PrintClubEmu2.exe, build-win/pc2emu_cli.exe
# Requires x86_64-w64-mingw32-g++ (posix thread model) and x86_64-w64-mingw32-windres.
set -e
cd "$(dirname "$0")/.."
CXX=${CXX:-x86_64-w64-mingw32-g++-posix}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
FLAGS="-O3 -std=c++17 -Isrc -DNDEBUG -static -s"
CORE="src/core/sh2.cpp src/core/m68k.cpp src/stv/scsp.cpp src/stv/vdp2.cpp src/stv/vdp2async.cpp src/stv/vdp1.cpp
      src/stv/stv.cpp src/stv/gamelist.cpp src/stv/romset.cpp src/util/fileio.cpp src/util/zip.cpp src/stv/eeprom93c46.cpp
      src/pc2/pc2board.cpp src/pc2/smartmedia.cpp src/pc2/sj1.cpp src/pc2/sheet.cpp src/pc2/camera_look.cpp"
mkdir -p build-win
(cd src/gui && $WINDRES PrintClubEmu2.rc -O coff -o ../../build-win/rc.o)
$CXX $FLAGS -municode -mwindows -o build-win/PrintClubEmu2.exe \
    src/gui/main_win32.cpp src/gui/webcam.cpp src/gui/picture.cpp src/gui/printer_win32.cpp src/gui/dialogs_win32.cpp \
    $CORE build-win/rc.o \
    -lcomdlg32 -lgdi32 -lole32 -loleaut32 -lshell32 -lwinmm -lwinspool -lmfplat -lmfreadwrite -lmf -lmfuuid \
    -lwindowscodecs -lcomctl32 -luuid
$CXX $FLAGS -o build-win/pc2emu_cli.exe src/cli/main.cpp $CORE -lshell32
echo "done: build-win/PrintClubEmu2.exe build-win/pc2emu_cli.exe"
