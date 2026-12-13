# LCode Linux backend

LCode on Linux and macOS is the same editor as `src/lcode-window/`, built from the
same files. This folder only holds:

| File | Purpose |
| --- | --- |
| `lcode_posix.h` | the small part of the Win32 API LCode uses, on top of POSIX + xterm escapes |
| `lcode.c` | includes `lcode_posix.h`, then `../lcode-window/lcode.c` |

| Windows API | Linux |
| --- | --- |
| console input, mouse | raw `termios`, xterm SGR mouse (1000/1002/1006), modifyOtherKeys |
| window size | `TIOCGWINSZ`, `SIGWINCH` |
| `FindFirstFile`, file attributes | `opendir` + `fnmatch`, `lstat` |
| `CreateProcess`, pipes | `fork` + `/bin/sh -c`, `pipe` |
| clipboard | `wl-copy`/`wl-paste`, `xclip` or `xsel`; otherwise copy goes through OSC 52 |
| `%LOCALAPPDATA%`, `%APPDATA%`, `%USERPROFILE%` | `~/.local/share`, `~/.config` (XDG), `$HOME` |

Platform differences in the editor itself (shell command line, quoting, path
separator, background processes) are `#if defined(_WIN32)` blocks in
`src/lcode-window/`, so a feature added there works on both systems.
