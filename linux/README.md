# FxSound on Linux — step 1: the DSP engine

This folder builds the FxSound DSP engine (`dsp/`, the same code the Windows
app uses) natively on Linux, plus a command-line tool that runs it over WAV
files. It is the first step of a full port:

1. **DSP engine as a Linux library** ← this folder
2. PipeWire backend replacing `audiopassthru/` (the Windows virtual audio
   driver + WASAPI loop): a virtual sink that captures system audio, runs it
   through `DfxDsp::processAudio()` and plays it on the real output.
3. The JUCE GUI (`fxsound/`) on Linux: tray icon, global hotkeys, settings in
   `~/.config/fxsound`.

## Build

Requirements: a C/C++17 compiler and CMake 3.16+. No other dependencies.

```sh
cmake -S linux -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

This produces `build/libfxsound_dsp.a` (+ `build/libfx_compat.a`) and
`build/fxsound-cli`.

## fxsound-cli

```sh
# Apply a preset
build/fxsound-cli song.wav out.wav --preset "bin/BonusPresets/Classic Rock.fac"

# Set effects (0-10) and EQ bands (dB) directly
build/fxsound-cli song.wav out.wav --bass 8 --clarity 5 --eq 1=+6 --eq 10=-3

# Show what a preset contains
build/fxsound-cli --info "bin/BonusPresets/Jazz.fac"
```

Options: `--preset`, `--clarity`, `--ambience`, `--surround`,
`--dynamic-boost`, `--bass`, `--bands 5|10|15|20|31` (default 10, as the
app), `--eq BAND=DB`, `--bypass`, `--bits 16|24|32`, `--block N`.

Input: PCM 16/24/32-bit or 32-bit float WAV. Audio is processed the same way
the Windows app does it: 32-bit float buffers handed to
`DfxDsp::processAudio()`, in place.

## How the port works

The DSP sources are compiled unchanged apart from small, Windows-neutral
fixes (listed below). Everything Linux-specific lives in `linux/`:

| File | Purpose |
|---|---|
| `compat/windows.h`, `mmsystem.h`, `direct.h`, … | The subset of Win32 types and calls the engine uses |
| `compat/fx_win32.cpp` | Their Linux implementations (time, files, UTF-8, known folders) |
| `compat/fx_win32.cpp` (registry) | The Windows registry, emulated in `~/.config/fxsound/registry.ini` (override with `FXSOUND_REGISTRY_FILE`) |
| `compat/fx_wformat.h` | MSVC semantics for wide `printf`/`scanf` (`%s` = wide) and wide stream I/O |
| `compat/fx_legacy.h` | Force-included in the legacy sources: makes `long` 32-bit, as on Windows |
| `dsp/fx_util_linux.cpp` | The 8 helpers from `audiopassthru/src` the engine needs (file, string, registry) |
| `dsp/sources.cmake` | The source list of `dsp/DfxDsp.vcxproj` |
| `tools/` | `fxsound-cli` and a minimal WAV reader/writer |

### The three things that actually broke

1. **`long` is 64-bit on Linux.** Windows is LLP64 (`long` = 32 bits). The
   engine passes float sample buffers around as `long *` and models DSP
   memory as `long` words, so on Linux the output was garbage on the right
   channel and NaNs. `fx_legacy.h` compiles the legacy code with
   `#define long int` after all system headers; `"%ld"` in its wide format
   strings is mapped to `"%d"` accordingly.
2. **Wide format strings.** MSVC treats `%s` in `swprintf`/`swscanf` as a
   wide string; glibc treats it as a narrow one (`%ls` is wide). MSVC also
   has a size-less `swprintf(buf, fmt, ...)`. `fx_wformat.h` translates the
   format strings at run time.
3. **Stream orientation.** The preset reader mixes `fgetws()` and `fgets()` on
   one `FILE`. glibc locks a stream to wide or byte mode on first use, so the
   `fgets()` failed and presets loaded as garbage. Wide stream calls now go
   through byte I/O with UTF-8 conversion.

### Changes outside `linux/`

All of them build the same on Windows:

- `#include` file names corrected to the real case of the files (Linux file
  systems are case-sensitive). 56 files, include lines only.
- `dsp/DfxDspPrivate.cpp`: `preset_list_handle_` is now initialized to
  `NULL`. It never was, so `~DfxDspPrivate()` freed a garbage pointer
  (crash on exit on Linux; undefined behaviour on Windows too).
- `dsp/include/DfxDsp.h`, `dsp/DfxDsp.cpp`: `getTotalAudioProcessedTime()`
  returns `uint32_t` instead of `unsigned long` (identical on Windows, keeps
  the API the same size on Linux).
- `dsp/u_DfxDsp.h`: `AudioPassthru.h` (WASAPI) is only included on Windows;
  nothing in `dsp/` used it.
- `slout.h` (both copies), `Slout.cpp`: the `*_Wide` message functions are
  also built on Linux.
- `File.h` (both copies): `unsigned __int64` → `uint64_t`.
- `dutio.h`, `Comsftwr.c`, `ComsftwrCPP.cpp`: `long int` → `long`,
  `long long` → `int64_t` (same types; needed by `fx_legacy.h`).

## Verified

- All 90 engine sources plus the helpers compile and link with GCC 13 and Clang
  (x86_64), with identical output; `fx_win32.cpp` and the CLI build clean with `-Wall -Wextra`.
- `--bypass` output is bit-identical to the input.
- Presets load with the same values as the files contain (effects and EQ).
- Effects and EQ change the spectrum as expected (e.g. `--eq 1=+9 --eq 10=-9`
  raises 40–80 Hz and lowers 10 kHz+; `--bass 10` raises the low octaves).
- No NaN/Inf in output; Valgrind reports no memory errors.

Not verified yet: bit-exact comparison against the Windows build (needs the
same file processed on Windows), and ARM64.
