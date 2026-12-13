# LCode

LCode's editor source is organized by responsibility:

| Folder | Files |
| --- | --- |
| `editor/` | Buffer editing, rendering, and input |
| `explorer/` | File tree, menus, file operations, and dialogs |
| `features/` | Settings, search, plugins, suggestions, and terminal |
| `language/` | Syntax highlighting, language detection, and icons |

`lcode.c` is the core and includes the modules in build order. Compile it by
including `lcode-window/lcode.c` from the LUC core translation unit; do not compile
the feature files separately. This keeps LCode's internal helpers private and
preserves the existing LUC runtime integration.

This folder is the only copy of the editor source, for every platform. On Linux and
macOS, `src/lcode-linux/lcode.c` includes `lcode_posix.h` (the Win32 console, file
and process API on top of POSIX) and then this folder's `lcode.c`; platform
differences are `#if defined(_WIN32)` blocks here (clipboard, shell command line,
path separator `ED_S` / `ED_C`, background processes).

## Build and run

Build LUC using the repository's normal Windows build command. `luc --lcode [path]`
opens the editor; the release also provides `lcode.exe` as an editor launcher.
LCode uses Windows console APIs.

## Use in another LUC checkout

Copy this directory to `src\lcode-window\` in the other checkout and include
`lcode-window/lcode.c` from its core translation unit. Build and run that checkout
normally. The C source is a component of the LUC runtime, not a standalone
source-only editor.

For an installable editor-only build, install `@hsusulist/lcode`; it downloads
the standalone LCode release without installing the LUC command.

## Editing keys

| Keys | Action |
| --- | --- |
| Del, Ctrl+Del, Ctrl+Backspace | delete character / word forward / word back |
| Ctrl+Left/Right, Home, Ctrl+Home/End, PgUp/PgDn | word, first character (again: column 0), file start/end, page |
| Ctrl+Up/Down | scroll the view one line |
| Tab / Shift+Tab | indent / outdent (all selected lines) |
| Ctrl+/ | comment or uncomment the line(s) |
| Ctrl+D, Ctrl+Shift+K, Alt+Up/Down, Ctrl+L | duplicate line, delete line, move line, select line |
| Ctrl+G or `:<n>` / `:goto <n>` | go to line |
| Ctrl+Enter, F9, click the gutter arrow | fold / unfold the block (Shift+F9 or `:unfold` opens all, `:foldall`) |
| Ctrl+F then Alt+C / Alt+W / Alt+R | match case, whole word, regex (`. [] [^] \d \w \s * + ? ^ $ \|`) |
| F5, Shift+F5 | run the file in the background, stop it |
| Ctrl+C in the terminal | stop the running command |
| `:reload` | load the file from disk again |

Up/Down keep the column they started from. Pasting several lines splits them into
lines. Matching brackets are underlined.

## Auto-close

Typing ( [ { " ' or ` also types the partner, with the cursor between them. Typing the
partner next to itself steps over it, Backspace inside an empty pair removes both, Enter
between () or [] puts the inside on its own indented line, and with text selected the
opener wraps the selection. Quotes do not pair after a letter (don't) or inside an open
string. Turn it off with :settings > "Auto-close", or autoclose=0 in lcode.cfg.

## Paste

Ctrl+V, right-click paste and terminal paste all go in as plain text: no auto-close,
no automatic end, no indentation piled on top of the pasted indentation. The pasted
lines keep their shape and line up with the line the cursor is on. (Terminals send a
paste as fast key presses; lcode spots the burst and treats it as one paste, which is
also one Ctrl+Z.)

## Background work

Terminal commands and F5 run in the background: output streams into the terminal
panel (5000 lines kept, scroll back with the wheel) while you keep editing. Stopping
kills the whole process tree (a job object on Windows, a process group on Linux).
Live diagnostics, the crash-recovery journal and autosave run once typing pauses
(300 ms / 1.5 s / 30 s) instead of on every key. Syntax state is cached per line,
undo keeps 500 steps stored as deltas, and a file changed on disk (git pull, a
formatter) reloads by itself when it has no unsaved edits; otherwise lcode warns.

## Suggestions

In `.luc` files suggestions come from the running LUC itself: the real global
functions and modules, `obj.` members (`string.`, `matrix.` after `import nums`, an
`import x as y` alias), names the file defines (`function`, `create`, `command`),
then keywords and words from the file.

## Languages

Syntax colors, comments (Ctrl+/) and folding cover LUC, C/C++/CUDA/GLSL/HLSL/Obj-C,
Python, JavaScript/TypeScript, Lua/Luau, PowerShell, shell, JSON, Markdown, Java,
Kotlin, Groovy, Go, Rust, C#, Swift, Dart, Scala, PHP, CSS, HTML/XML/Vue/Svelte,
SQL, Ruby, Perl, R, YAML, TOML, INI, Dockerfile, Make/CMake, HCL, Zig, Nim, Elixir,
Haskell, Julia, Batch, Odin, Protobuf and GraphQL. Folding follows indentation, so
it works in any of them.

## Look from plugins

Besides themes, `plugin.cfg` can set the explorer/terminal layout and:

| Key | Values |
| --- | --- |
| `scrollbar` | `1` / `0` |
| `scrollbar.style` | `thin`, `half` (default), `block`, `line` |
| `scrollbar.thumb` | `#rrggbb` or `r,g,b` (default `#dcdcdc`) |
| `scrollbar.track` | a color, or `none` |
| `scrollbar.background` | a color, or `none` |
| `fold` | `1` / `0` (gutter arrows) |
| `fold.open`, `fold.closed` | one character each (default `▾` `▸`) |

`plugin/luc/plugin.cfg` lists them with their defaults.

## Themes from plugins

`dark` and `light` are built in. A plugin folder (`plugin/<name>/`, next to `lcode.exe`,
in the current folder, or in `%APPDATA%\LUC\plugin`) can add more: put one `<id>.theme`
file per theme next to its `plugin.cfg`. The id is the file name without `.theme`
(letters, digits, `-`, `_`). Each line is `field=#rrggbb` (or `field=r,g,b`):

| Fields | Meaning |
| --- | --- |
| `code` `line` `ex` `top` `log` `sel` | backgrounds: code pane, cursor line, explorer, top strip, log panel, selection |
| `key` `str` `num` `com` `fn` `dir` | syntax colors |
| `tcur` `tdim` | bright and dim text (current line number, titles, hints) |

Missing fields fall back to the `dark` theme. Plugin themes appear while the plugin is
enabled; `:theme <id>` or the Theme row in `:setting` selects one. `plugin/catppuccin`
is a complete example (Mocha, Macchiato, Frappe, Latte).
