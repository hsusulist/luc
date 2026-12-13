<p align="center">
  <img src="vscode/icons/luc.svg" width="120" alt="LUC Logo"/>
</p>

<h1 align="center">LUC</h1>

<p align="center">
  A fast, lightweight scripting language. Easy like Lua, with more built in.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-0.2.0--beta--1-orange" />
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux-blue" />
  <img src="https://img.shields.io/badge/license-Apache%202.0-green" />
  <img src="https://img.shields.io/badge/built%20with-C99-lightgrey" />
</p>

---

## What is LUC

LUC is a small scripting language written in C99. It runs on a register-based VM with an x86-64 JIT on Windows. The syntax is Lua-like but cleaner, and the standard library covers things you usually need extra packages for: JSON, HTTP/WebSocket, big-integer math, statistics, matrices, graphics windows, and Discord bots.

## Quick look

```luc
create name = "world"                -- 'create' declares a local variable

create function greet(who)
    return "hello " +# who           -- '+#' joins strings
end
print(greet(name))                   -- hello world

create xs = [10, 20, 30]             -- list, 0-based
xs:append(40)
repeat v, i in xs do                 -- the only loop keyword
    print(i, v)
end

create cfg = {"width": 800, "height": 600}   -- dict
print(cfg.width, cfg:keys())
```

## Key differences from Lua

| Lua | LUC |
|---|---|
| `local x = 1` | `create x = 1` (a bare `x = 1` is a global) |
| `for` / `while ... until` | `repeat ... do ... end` and `while ... do ... end` |
| `#x` | `len(x)` |
| `~=` | `!=` |
| `"a" .. "b"` | `"a" +# "b"` (`..` gives an error) |
| `pairs` / `ipairs` | `repeat k, v in t do` |
| lists start at 1 | lists start at 0 (dicts keep 1-based integer keys) |

Using Lua-only syntax gives an error that tells you the LUC replacement. Add `!strict` on line 1 of a file to require declared variables.

### Presets

A preset is a named block of `key: value` lines for settings you hand to a library. No code runs inside, so text needs no quotes; numbers and `true`/`false` convert by themselves.

```luc
create preset page1()
    title: Shop 1/2
    description: Page 1
    color: 0x00ff00
end

create e = bot.embed:create(preset.page1())     -- or page1(): a fresh table each call
create e2 = bot.embed:create(page1({ "title": "Shop 2/2" }))   -- change one value in the copy

page1.add("Sword", "50")      -- add a line (or change it if the key exists)
page1.remove("Sword")         -- remove by key; remove("Sword", "50") only if the value matches
page1.remove(1)               -- remove line 1
page1.get("title")  page1.keys()  page1.count()
```

Use `"quotes"` to keep commas or colons exactly (`note: "a, b: c"`); one trailing comma is ignored.

### connect: use it before it is written

`connect` lets you use a preset or a function that sits further down the file, so the setup can live at the bottom:

```luc
create p1 = bot.embed:create(connect(preset.page1()))
print(connect(function.add(2, 3)))          -- 5

create function add(a, b)
    return a + b
end

create preset page1()
    title: Shop 1/2
    color: 0x00ff00
end
```

Presets always run first in their block. A line with `connect(function.f())` waits: it runs right after the `create function f` line, so everything written in between is ready. (A `create x = connect(...)` line waits too, so use `x` below the function.) Inside a function body the call runs when that function runs; if `f` does not exist yet you get a clear error instead of `nil`.

### create.function: a function written in place

`create.function( ... )` makes a function right where you need it, for example as an argument. Its inputs, if any, are in `...`:

```luc
create hi = create.function( print("hi " +# ...) )
hi("bo")                                    -- hi bo

bot.allowed("general", "chat", create.function(
    if bot.msg.is("hi") then bot.msg.send("hello") end
))
```

### Error reports

When something goes wrong LUC shows where and why, with the code, and how to fix it:

```text
error[call]: attempt to call a nil value (global 'gret')
 --> game.luc:6:1
   |
 5 | create name = "bo"
 6 | gret(name)
   | ^^^^ `gret` is nil here, so it cannot be called
   |
   = help: did you mean `greet`?
```

Syntax errors point at the exact token (and at the block that is never closed); runtime
errors name the variable, field or method involved, suggest close names, and show the call
stack. `pcall` still gets the plain one-line message. Set `NO_COLOR=1` to turn colors off.

## Install

### Windows

Download and run [luc-installer.exe](https://github.com/hsusulist/luc/releases/latest/download/luc-installer.exe). It uses a per-user folder, needs no admin rights, and bundles everything required.

Or use PowerShell:

```powershell
Invoke-WebRequest https://raw.githubusercontent.com/hsusulist/luc/main/install.ps1 -OutFile .\install.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File .\install.ps1
```

### npm (Windows and Linux)

```sh
npm install -g @hsusulist/luc
luc --version
```

On Windows the package is a small launcher that installs the runtime into `%LOCALAPPDATA%\Programs\LUC` and does not touch PATH. On Linux it compiles the runtime during install, so GCC or Clang is required.

### Components and unattended install

The core interpreter is always installed. Optional components: `window`, `ai`, `discord`, `lcode`, `vscode`, `source`.

```powershell
luc install                              # install or repair LUC itself
luc install -c window,ai -d "D:\Tools\LUC" -y
luc install -p                           # pick a package from a menu, Enter installs it
luc install -p ai discord                # install packages directly
```

Packages added with `luc install -p` are always downloaded from GitHub (no offline copy); without internet the command says so and changes nothing. Reopening `luc-installer.exe` offers Modify, Repair, Reinstall and Uninstall.

Flags: `-y`, `-c <list>`, `-d <dir>`, `--no-path`, `--no-env`, `--force`, `--quiet`, `--archive <zip>`, `--source github|local`.

## Command line

| Command | Action |
|---|---|
| `luc script.luc [args]` | run a script (args available as `...`) |
| `luc -e "print(1 + 2)"` | run a snippet |
| `luc` | open the prompt: type LUC code and it runs (`1 + 2` shows `3`); `help` opens the help desk |
| `luc help [topic]` | explain a topic without the prompt: `luc help list`, `luc help "join strings"`, `luc help for` |
| `luc --libs` | list core, installed and user libraries |
| `luc install -p [name]` / `luc remove <name>` | add (from GitHub) or remove an optional library |
| `luc lcode [path]` | open the LCode editor |
| `luc build in.luc -o out.exe` | compile to a standalone executable (Windows x64 only) |
| `luc uninstall` | uninstall LUC |
| `-v`, `-h` | version, help |

## Libraries

Built in, no install needed: `string`, `list`, `table`, `math`, `bit32`, `os`, `io`, `buffer`, `coroutine`, `task`, `json`, `net`.

Load with `import`:

| Import | Provides |
|---|---|
| `import nums` | random, search, time, matrix, sets, finance and extra list helpers |
| `import net("n")` | TCP, HTTP/HTTPS, WebSocket, servers |
| `import json` | `json.encode`, `json.decode` |
| `import libs` | `command`, `make`, `get`, `pack` for writing your own libraries |
| `import window("w")` | SDL2 graphics, input, sound (needs `window` component) |
| `import ai` | tokenizer, MLP and text-model training (needs `ai` component) |
| `import discord("bot")` | Discord bots (needs `discord` component) |
| `bot.store`, `bot.paginate`, `bot.every` / `bot.after` | Discord extras: saved key-value data, Prev/Next pages, timers (rate limits are handled for you) |

Third-party `.luc` files load with `create m = require("name")`. Extra search folders go in `LUC_PATH`.

## Examples

HTTP request:

```luc
import net("n")
create body, status = n.get("https://example.com")
print(status)
```

Window:

```luc
import window("w")
w.go("Hello LUC", 800, 600, function(dt)
    w.clear("navy")
    w.circle(400, 300, 30, "yellow")
end)
```

Discord bot:

```luc
import discord("bot")
bot:run("TOKEN_HERE")      -- or bot:run() to read DISCORD_TOKEN
while bot.on do
    if bot.prefix("!") == "ping" then bot.msg:send("pong!") end
end
```

More in `demos/` (libs, net, window, ai, discord).

## Editor support

- VS Code: copy `vscode/` to `~/.vscode/extensions/luc` for highlighting, snippets and Lua-syntax warnings.
- LCode: built-in terminal editor, run `luc lcode`.

## Platform notes

| Feature | Windows | Linux |
|---|---|---|
| Interpreter and core libraries | yes | yes |
| JIT (numeric functions, x86-64) | yes | yes |
| `luc build` | yes | no |
| HTTPS / WSS | yes | no (plain HTTP and TCP only) |
| `window` (SDL2) | yes | no |
| LCode editor | full | full (same editor; mouse needs an xterm-compatible terminal) |
| GPU training (`lucTL`, CUDA via `lucffi`) | no | yes (`bash cuda/build_kaggle.sh`) |

## Speed

- The VM fuses common instruction pairs (constant + arithmetic, compare + jump, field get/set) and has a fast path for `t.name` on plain tables.
- A function made only of numbers, number lists, loops and `if` (no calls, globals or closures) is compiled to x86-64 machine code on its first call. Put a hot loop inside such a function to get the JIT: `bench/fn_mandel.luc` runs about 12x faster than the same loop at the top level.
- `math.karatsuba`, `math.bigpow` and `math.factorial` give exact big integers as strings; multiplication switches from schoolbook to Karatsuba to NTT as numbers grow.
- `bash bench/speed.sh` compares LUC with Lua 5.4 and LuaJIT on the same machine.

## Documentation

- `Help.txt`: full language and library reference.
- `luc --help` and the `luc` help desk: built-in docs for every keyword and library.
- `luc_modules/README.txt`: notes on the `ai` module.

## License

Apache License 2.0. Copyright 2026 Duy.

Made by [hsusulist](https://github.com/hsusulist).