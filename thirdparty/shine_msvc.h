/* shine on MSVC: GCC's __attribute__ (used only to mark unused variables) means nothing here.
   Forced into shine's C files by CMakeLists.txt, so the library itself stays unchanged. */
#pragma once
#define __attribute__(x)
