# 32-bit Windows with MinGW-w64: the MSYS2 MINGW32 shell's own compilers, or the
# i686-w64-mingw32 cross compilers on Linux.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86)
find_program(BOF3_MINGW_CC NAMES i686-w64-mingw32-gcc gcc)
find_program(BOF3_MINGW_CXX NAMES i686-w64-mingw32-g++ g++)
set(CMAKE_C_COMPILER "${BOF3_MINGW_CC}")
set(CMAKE_CXX_COMPILER "${BOF3_MINGW_CXX}")
# One self-contained executable: the C and C++ runtimes linked in, no MinGW DLLs beside it.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
