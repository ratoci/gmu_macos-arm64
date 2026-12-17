# gmu_macos-arm64

Rebuilds of GMEM's GMU granular externals for current Max (8/9) on macOS, as universal binaries (Apple Silicon arm64 + Intel x86_64).

| External | Status | Notes |
|---|---|---|
| `synGranul~` | ported, tested in Max (sound OK with 2 outputs) | [source/synGranul~/README.md](source/synGranul~/README.md) |
| `bufGranul~` | ported, stub test passes; not yet tested in Max | [source/bufGranul~/README.md](source/bufGranul~/README.md) |
| `liveGranul~` | ported, stub test passes; not yet tested in Max | [source/liveGranul~/README.md](source/liveGranul~/README.md) |
| `rand_dist_list` | ported, stub test passes; not yet tested in Max | [source/rand_dist_list/README.md](source/rand_dist_list/README.md) |
| `rand_dist_list~` | ported, stub test passes; not yet tested in Max | [source/rand_dist_list~/README.md](source/rand_dist_list~/README.md) |
| `idleubutton` | ported (UI object, no stub test); not yet tested in Max | [source/idleubutton/README.md](source/idleubutton/README.md) |

## Layout

```
CMakeLists.txt        builds every folder in source/ that has a CMakeLists.txt
source/<name>/        ported source of one external (+ its README with the change list)
help/                 help patchers (<name>.maxhelp)
envelopes/            GMU envelope files (gmu.env.*.aif) used by the help patches
tests/<name>/         Max-free stub tests (run under ASan/UBSan)
original/<name>/      the original GMEM source, unchanged, for reference
scripts/build.sh      configure + build + check architectures and signature
scripts/test.sh       run all stub tests
CHANGELOG.md          what changed, by date
externals/            build output (not in git)
build/                CMake build folder (not in git)
```

## Requirements

- macOS with the Xcode Command Line Tools (`xcode-select --install`). The full Xcode app is not needed.
- CMake 3.25 or later (`brew install cmake`).
- Network access on the first configure: CMake downloads Cycling '74's `max-sdk-base` from GitHub. The version is pinned in `CMakeLists.txt` (`GIT_TAG`).

## Build

```sh
scripts/build.sh
```

This writes `externals/<name>.mxo`, ad-hoc signed, and prints the architectures of each binary (expect `x86_64 arm64`).

After moving the folder, delete `build/` before rebuilding: CMake stores absolute paths there.

## Test

```sh
scripts/test.sh
```

Each test prints `ALL OK` when it passes. The stub tests check memory safety and the DSP logic without Max. They do not replace a listening test in Max: open `help/<name>.maxhelp` with the new external.

## Use in Max

Add this folder's `externals/` (and `help/`) to Max's search path (Options > File Preferences), or copy the `.mxo` into a project's `externals` folder. Quit and reopen Max after replacing an external that was already loaded. Make sure no older copy of the same external is in the search path.

The help patches load envelope files such as `gmu.env.trapez20.aif` from `envelopes/`: add that folder to Max's search path too. The bufGranul~ and liveGranul~ help patches also load `vibes-a1.aif`, `rainstick.aif`, `cello-f2.aif` and `anton.aif`, which come with Max.

## Adding another GMU external

1. Put the original source, unchanged, in `original/<name>/`.
2. Create `source/<name>/` with the ported `.c` file and a `CMakeLists.txt` containing:
   ```cmake
   set_property(DIRECTORY PROPERTY max::external YES)
   set_property(DIRECTORY PROPERTY max::glob ON)
   project(<name with ~ written as _tilde>)
   ```
3. Typical changes for 2004–2012 GMU code: `main()` → `ext_main()`; direct `t_buffer` access → `t_buffer_ref` + `buffer_locksamples()` and a `notify` method; old 32-bit `dsp`/perform → `dsp64`/`perform64` if not done already; `t_freebytes` → `sysmem_freeptr`; set `Z_NO_INPLACE` if perform writes outputs before it has read all inputs; move global variables into the object struct.
4. Copy the help patch to `help/`, add a stub test in `tests/<name>/` (start from the synGranul~ one), run both scripts, then test in Max.
5. Add an entry to `CHANGELOG.md`.

## Updating max-sdk-base

Change `GIT_TAG` in `CMakeLists.txt` to a newer commit of https://github.com/Cycling74/max-sdk-base, delete `build/`, rebuild and run the tests.

## License

The GMU source files carry copyright notices of GMEM (Marseille) and their authors (Laurent Pottier, Loïc Kessous, Charles Bascou, Léopold Frey) but no license text. This repository is published after discussion with GMEM. The original copyright notices are kept in the source files; keep them in any copy or derived work.

The build uses Cycling '74's max-sdk-base (MIT license), downloaded at configure time and not included here.
