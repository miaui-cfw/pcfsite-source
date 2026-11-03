# PC Fútbol 4.0 on the RG35XX: port notes

- **Source:** this repository, branch `rg35xx` (based on PCFSite - Source 1.26.1025.1529). In the platform
  (`core/platform`), every change is behind `RG35XX`. In the translator (`core/recomp`), every change is behind `PCF7_RG35XX=1`; without the flag `recomp/build.py` output is byte-identical to upstream's (checked).
- **Game data:** not in this repository. You need your own PC Fútbol 4.0 (4.1 CD - SHA-256: a7dec137c9a1effa61730abd27d4447943aa007a2c6ddffe0b4c5b04351e4c83) work folder, `PCF4_WORK` (default `~/pcf4-work`, as in `core/juegos/pcf4/juego.json`):
  - `bin/pcfutbol.exe`, `pcmanag.exe`, `promanag.exe`, `historia.exe`: the DOS/4GW programs converted to PE by `core/tools/le2pe.py` (used by `gen`);
  - `game/FUTBOL4`: the installed game (`core/tools/instalar_nfo.py`; copied into the pak by `release`).

## Building

Requirements:
- Python 3 (for the translator's `core/.venv`).
- Docker with an image holding the RG35XX toolchain in `/opt/rg35xx` (GCC 12.2 armhf, buildroot sysroot with SDL2 and GLES2), CMake and Ninja: `koriki-soh` by default, `TOOLCHAIN_IMAGE=...` for another. With that toolchain installed natively, `NATIVE=1` builds without Docker.

```sh
rg35xx/build.sh setup                            # core/.venv (capstone, pefile), once
PCF4_WORK=~/pcf4-work rg35xx/build.sh release    # rg35xx/build/pak/PC Futbol 4.pak
```

Or step by step:

```sh
rg35xx/build.sh gen       # the lean C of each program (PROGS="pcfutbol pcmanag promanag historia") -> core/build/pcf4-rg35xx
rg35xx/build.sh arm       # CMake/Ninja -> rg35xx/build/arm/pcf4, pcf4-pcmanag, pcf4-promanag, pcf4-historia (+ .stripped)
TRAZA=1 rg35xx/build.sh arm   # the test build (logging, PCF7_STATS, PCF7_SCRIPT…) -> rg35xx/build/arm-traza
```

The pak (`release`) holds the four stripped programs, `FUTBOL4/` and `pak/README.md`. MiaUI supplies its `launch.sh`.
`rg35xx/build/` contains a copy of the game: it is git-ignored and must never be committed.

- **Build:** `arm` uses `rg35xx.cmake` (GCC 12.2, Cortex-A9). The translated C is built at `-O2` (`GEN_OPT`) with the project's mandatory `-fno-inline`; the platform at `-O3`.
- **Sizes:** `pcf4` 15.9 MB, `pcf4-pcmanag` 33.6 MB, `pcf4-promanag` 21.5 MB, `pcf4-historia` 3.6 MB (stripped).
- **Libraries:** they need libSDL2, libGLESv2 and libstdc++, all on the device.

## Decisions

- Guest memory 64 MB (not 512). The C stack as small as possible.
- Translator and runtime as light as possible for the A9, behind RG35XX flags. Only PC Fútbol 4.0.
- SDL2 + GLES2, pixel perfect: menus 640x480 1:1, match 320x200 at 2x (640x400, black bars).
- Directional snapping between the game's buttons, B = the screen's Volver/Salir, L/R for scrollbars, X free mouse, default name and A = Enter in text fields, the DOS joystick for the match. The hotkey-5  bug is left alone.
- No logging at all in the release.


## Known issues and notes

- **Hotkey 5:** "5" (Partido amistoso) in the main menu ends in a `COMFILE.DAT` spin, upstream too.
- **Pre-match screen:** it has no back button; B sends Esc, which the game ignores (as on the PC: you play the match).
- **The B table** holds the buttons seen so far. A screen whose back button has a new icon falls back to Esc: its hash is in the `PCF7_STATS` log (`menús:` lines) for the table in `menus.cpp`.
- **Text:** only the default name (no on-screen keyboard). Fields the game fills itself (renaming) keep their text.
- **COMFILE.DAT:** PCFUTBOL deletes it at start and writes an 88-byte one when it hands over to another program. A run killed in the menu (SIGTERM) leaves it deleted (`.borrados`), as a real PC would. Tested: after that, the next launch reaches a match normally.
