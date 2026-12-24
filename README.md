# Quest Autostart (Monster Hunter: World)

Source code for the **Quest Autostart** mod for Monster Hunter: World on Steam
(version 15.23, build 421810).

Mod page: <https://www.nexusmods.com/monsterhunterworld/mods/9102>

Release: version 3, file `QuestAutostart.zip` (uploaded 24 December 2026).

When you are the quest host, the plugin departs the quest automatically once
you and every other player currently in the party are ready. Open party slots
do not block departure. If the game opens its departure confirmation dialog
while every current member is ready, the plugin confirms the dialog and asks
the game to close the dialog window.

This repository contains the original C++ source of the release plugin. The
compiled DLL in the mod download is built from `src/dllmain.cpp`.

## Repository contents

| Path | What it is |
| --- | --- |
| `src/dllmain.cpp` | Full source of the release plugin (one file). |
| `README.md` | This file: description, build steps, hashes. |
| `LICENSE` | MIT License. |
| `THIRD-PARTY-NOTICES.txt` | Third-party notice. No third-party code is used. |

## The compiled release file

The mod download `QuestAutostart.zip` contains one file:

- `nativePC/plugins/QuestAutostart.dll`
- Size: 12,378 bytes
- SHA-256:
  `88c9197b8f32606b191f6ad8eee51ee71ca8e8fac0deb0f5bb2887ecd47009d8`

Properties of the release DLL:

- It imports 12 functions from `KERNEL32.dll` only: `CloseHandle`,
  `CreateThread`, `DisableThreadLibraryCalls`, `FlushInstructionCache`,
  `GetCurrentProcess`, `GetModuleHandleW`, `GetTickCount`, `Sleep`,
  `VirtualAlloc`, `VirtualFree`, `VirtualProtect`, `VirtualQuery`.
- It has no network code, no file read or write code, no registry access, no
  process creation, and no shell or command execution.
- It writes no logs and no files. The release build does not import
  `CreateFile` or `WriteFile`.
- It is built without the C runtime and links only `KERNEL32.dll`.
- It is a plugin for Stracker's Loader. Stracker's Loader loads it from
  `nativePC\plugins` inside the game process. The plugin checks that the game
  code matches the supported build before it hooks one game function. On any
  other game build it does nothing.

## How to build

### Tools

Use **w64devkit** (Windows) or a MinGW-w64 cross compiler (Linux). The
release DLL was built with w64devkit's GCC 16.2.0
(`x86_64-w64-mingw32-g++`).

- w64devkit: <https://github.com/skeeto/w64devkit>
- No other libraries are needed. The build uses only the compiler and the
  Windows import library for `KERNEL32.dll`, which comes with MinGW-w64.

### Build command

Run this command from the repository root. In Git Bash on Windows, set `G` to
the w64devkit compiler (unpacked at `C:\w64devkit` in this example):

```bash
G=/c/w64devkit/bin/x86_64-w64-mingw32-g++.exe
"$G" -O2 -std=c++17 -ffreestanding -fno-exceptions -fno-rtti \
  -fno-asynchronous-unwind-tables -nostdlib -shared \
  -Wl,-e,DllMainCRTStartup -Wl,--disable-reloc-section \
  -Wl,--no-insert-timestamp -Wl,--dynamicbase -Wl,--high-entropy-va \
  -Wl,--image-base,0x3b8190000 -Wall -Wextra \
  -o MHWQuestAutostart.dll src/dllmain.cpp -lkernel32
```

On Linux, use the MinGW-w64 cross compiler in the same command by setting
`G=x86_64-w64-mingw32-g++`. The Linux build is not tested. The hash below was
checked with w64devkit GCC 16.2.0 on Windows.

Notes:

- Keep the output file name `MHWQuestAutostart.dll`. The name is stored in
  the DLL. After the build, rename the file to `QuestAutostart.dll` for
  installation.
- The `--image-base,0x3b8190000` option fixes the preferred load address so
  the build matches the released DLL byte for byte. Without it, the linker
  picks a different preferred load address and the SHA-256 changes. The code
  is the same in both cases.
- The build should finish with no warnings.

### Check the build

```bash
sha256sum MHWQuestAutostart.dll
```

Expected output:

```text
88c9197b8f32606b191f6ad8eee51ee71ca8e8fac0deb0f5bb2887ecd47009d8  MHWQuestAutostart.dll
```

The exact hash needs GCC 16.2.0 from w64devkit (tested on Windows). Another
compiler version can produce different code, but the source and the build
steps are the same.

## Install

1. Install Stracker's Loader first.
2. Copy the built DLL to `nativePC\plugins\QuestAutostart.dll` in your
   Monster Hunter: World folder 
3. Start the game

## License

MIT License. See `LICENSE`.

Monster Hunter: World is a trademark of CAPCOM CO., LTD. Stracker's Loader is
a separate project by its own authors. Neither is included in this repository.
