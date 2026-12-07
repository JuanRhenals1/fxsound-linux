# FxSound on Linux

This folder builds FxSound natively on Linux: the DSP engine (`dsp/`, the
same code the Windows app uses), a command-line tool for WAV files, and a
PipeWire backend that applies FxSound to all system audio.

1. **DSP engine as a Linux library** — done (`fxsound-cli`)
2. **PipeWire backend replacing `audiopassthru/`** — done (`fxsound-pw`)
3. The JUCE GUI (`fxsound/`) on Linux: tray icon, global hotkeys, settings in
   `~/.config/fxsound`, driving `fxsound-pw`. — to do

## Build

Requirements: a C/C++17 compiler and CMake 3.16+. For `fxsound-pw`, also the
PipeWire development files (Debian/Ubuntu: `sudo apt install
libpipewire-0.3-dev`; Fedora: `sudo dnf install pipewire-devel`; Arch: part
of `pipewire`). Without them only the engine and `fxsound-cli` are built.

```sh
cmake -S linux -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
sudo cmake --install build      # optional: /usr/local/bin + systemd user unit
```

This produces `build/libfxsound_dsp.a` (+ `build/libfx_compat.a`),
`build/fxsound-cli` and `build/fxsound-pw`.

## fxsound-pw: FxSound for all system audio

```sh
build/fxsound-pw --make-default --preset "bin/BonusPresets/Classic Rock.fac"
```

It creates an output device called **FxSound**. Audio played into it goes
through the FxSound engine and then to your real speakers/headphones. With
`--make-default` it becomes the default output while it runs, so every app
goes through it (like the Windows app); on exit the previous default is
restored.

```
apps ──> [FxSound] virtual sink ──> DfxDsp::processAudio() ──> output stream ──> speakers
```

While it runs, type commands (one per line) on its stdin:

```
preset bin/BonusPresets/Jazz.fac
bass 8
clarity 5
eq 1 4.5
power off            # bypass
power on
status
stats
quit
```

Options: `--make-default`, `--target NAME` (output device `node.name`, from
`pactl list short sinks`; default: the current default output), `--preset`,
the effect options of `fxsound-cli`, `--bands`, `--bypass`, `--rate HZ`
(default 48000), `--latency FRAMES` (default 512).

To start it with your session:

```sh
sudo cmake --install build
systemctl --user daemon-reload
systemctl --user enable --now fxsound.service   # edit ExecStart for a preset
```

Details:

- Both PipeWire nodes share a `node.link-group`, so WirePlumber treats them
  as one filter: it never links FxSound's output back into FxSound (which
  would happen otherwise once FxSound is the default), and if the output
  device disappears the audio moves to the next device.
- Processing happens in the PipeWire real-time thread. Commands take a lock
  the audio thread only *tries*; if a command is running at that instant the
  block passes through unprocessed instead of blocking audio (`stats` counts
  these).
- The engine runs at the stream rate (48 kHz by default; PipeWire converts).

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
| `tools/` | `fxsound-cli`, a minimal WAV reader/writer, and `fx_control` (preset loading + the text commands, shared with `fxsound-pw`) |
| `pipewire/fxsound_pw.cpp` | `fxsound-pw`, the PipeWire backend |
| `pipewire/fxsound.service.in` | systemd user unit (installed as `fxsound.service`) |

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

- `fxsound-pw`, tested on PipeWire 1.0.5 + WirePlumber 0.4.17 with a virtual
  output device (no sound card): audio played into FxSound and recorded from
  the speakers has exactly the same spectrum and level as `fxsound-cli`
  processing the same file (0.00 dB difference per octave); with `power off`
  the output is bit-identical to the input; commands change the sound live;
  `--make-default` sets and restores the default output; removing the output
  device moves the audio to another device; no underruns; Valgrind clean.

Not verified yet: bit-exact comparison against the Windows build (needs the
same file processed on Windows), real sound hardware, and ARM64.
