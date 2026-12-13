/* LCode on Linux/macOS: the editor sources live in ../lcode-window/ (one source
   for every platform). lcode_posix.h supplies the Win32 console/file/process API
   on top of POSIX + xterm escapes, so this file only pulls the shared core in. */
#include "../lcode-window/lcode.c"
