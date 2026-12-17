# gems-reborn

A modern rebuild of GEMS, Sega's Genesis music system, around the original
sound driver.

GEMS for DOS needed a Genesis on a development board and an MPU-401 card to
make a sound. This project runs the original, unmodified GEMS 2.5 Z80 driver
inside an emulated Genesis sound system, so the same banks play on an ordinary
PC with nothing attached. The editor on top of it is still to be written; the
Windows application shell around it (live sound, MIDI, a keyboard, meters) is
there.

**Status: proof of concept plus an application shell.** The driver boots, takes
the same commands a game sends it, and plays the SHIP example's music, FM sound
effects, PSG noise and digital sample, to a WAV file or live through the
Windows audio device. The `gems` application opens a kit, plays its sequences,
and plays patches from an on-screen keyboard, the computer keyboard or a MIDI
keyboard. The patch, envelope and sample editors are done (the envelope and sample behaviour
was measured against the driver, docs/FORMATS.md 3.2 and 3.4); the sequence editor is a placeholder
panel.

## You need your own copy of the GEMS kit

The driver (`GEMS/Z80.ASM`) and the example banks are Sega's and are not in
this repository. Everything here reads them from a folder you point it at, the
GEMS 2.5 kit as released (`GEMS/`, `SHIP/`, `FMLIB/`...).

## Build

Windows, with Visual Studio's C++ tools, CMake and Ninja installed:

```
build.cmd
```

Anywhere else:

```
cmake -S . -B build && cmake --build build
```

The core is plain C99 with no platform calls. On Windows the same build also
produces `gems.exe` (the application, Dear ImGui with Direct3D 11) and the live
audio and MIDI code in `platform/win/`. Dear ImGui is in `third_party/imgui/`
(the docking branch, v1.93.1).

## Try it

```
build\gemsplay --gems C:\path\to\genesis-gems --song 0 --seconds 60 --out song0.wav
build\gemsplay --gems C:\path\to\genesis-gems --song -1 --note 15:18:48 --seconds 2 --out explosion.wav
```

- `--song N` starts sequence N from the bank (`-1` for none).
- `--note CH:PATCH:NOTE` sends a program change and a note on, the way SHIP
  fires its sound effects.
- `--bank DIR` uses another folder of `PBANK.ASM`, `MBANK.ASM`, `SBANK.ASM`
  and `DBANK.ASM`, the files GEMS exports for a game build. The default is the
  kit's `SHIP/MUSIC`.

Output is 16-bit stereo at 53,267 Hz, the YM2612's own rate.

## The application

```
build\gems.exe                      reopens the last project
build\gems.exe C:\path\to\project.MOD
```

A project is what the DOS GEMS editor made: a `.MOD`, the four `.BNK` banks, a `SEQn`
file per sequence and the sample files (`docs/FORMATS.md`). File > Open takes a `.MOD`,
a project folder, a folder of exported banks (`PBANK.ASM` and the others, read through
`gems_unpack`, names taken from the comments), or the kit root (it opens `SHIP/MUSIC`).
The driver (`GEMS/Z80.ASM`) is found near the project or in the kit folder remembered from an
earlier run. Settings are in `%APPDATA%\gems-reborn\settings.ini`, the window layout in `layout.ini`.

- **File**: New, Open, Save (to the project's own folder, DOS-compatible files, never without
  you asking; the first time a file is overwritten the original is kept beside it as `NAME.bak`),
  Save As, Export banks (the `.ASM` files a game build uses). The title bar shows `*` for unsaved
  edits and Save/Discard/Cancel is asked before New, Open or closing the window throws them away.
- **Edit**: Undo and Redo (Ctrl+Z, Ctrl+Y) for every edit; a slider drag is one step. Each edit
  repacks the banks and hands them to the running driver, so the next note uses it (about 0.07 ms for SHIP).
- **Transport**: the project's sequences, play, stop, pause/resume, stop all, tempo, volume.
- **Patches**: all 128 slots with type and name. New (FM, PSG tone, PSG noise, sample),
  Duplicate, Copy, Paste, Clear, Up/Down (a patch's slot number is what sequences use).
- **Patch Editor**: FM (algorithm diagram, feedback, LFO, AMS/PMS, panning, channel 3 mode and its
  frequencies, and per operator every rate and level, multiple, detune, rate scaling, AM and enable, with a
  drawn envelope you can drag), PSG tone and noise (drawn envelope, noise type and divide), and digital
  patches (which sample the note picks). Hover a control for its range and the register and raw byte it
  maps to; "Raw bytes" shows them all. Test note (button or the backslash key), A/B against the patch as
  it was when selected, Revert.
- **Keyboard**: click or drag on the piano, or play the computer keyboard (Z S X D C V G B H N J M for
  the lower row, Q 2 W 3 E R 5 T 6 Y 7 U for the upper; Octave sets where Z lands, MIDI note 60 is C4).
  Channel 1-16, sustain, a bend slider that springs back (+-2 semitones).
- **MIDI**: choose an input in Audio and MIDI. Note on/off, program change, pitch bend, and the manual's
  controllers: 16 tempo (value + 40 bpm), 19 priority, 64 sustain, 68 modulator trigger, 80 modulator,
  82 start sequence; 120 and 123 release held notes. The channel can follow the message or be forced.
- **Meters**: output level, oscilloscope, FM 1-6 / PSG 1-3 / noise / DAC activity.
- **Sequence Editor**:
  - **Sequence list**: New, Duplicate, Clear, rename, and Renumber. Renumbering is explicit and swaps two slots; it can update the Start Sequence and Special references to them.
  - **Piano roll**:
    - One colour per channel, with show/hide, solo and mute. Mute changes only what the driver is given: the notes become waits, so it works while playing.
    - Click to add a note on the grid, drag to move, drag the end to resize, box-select.
    - Del, Ctrl+C/X/V/A, arrows to transpose or move, Q / Shift+Q to quantize. Ctrl+wheel zooms.
    - Clicking a note plays it with its channel's patch.
    - Every non-note opcode sits on the Tempo, Patch, Mix and Flow lanes above the roll, with its proper name and range; loops are drawn as regions. Right-click a lane to insert one.
  - **Event list**: the same events as a table, with time, channel, kind and values editable in place, and reordering within the same time.
  - **Checks**: edits that the driver can't play are refused with the reason. That covers a value out of range, a fifth nested loop, a channel past the first empty one, and a bank over 64 KB. Warnings are listed as well.
  - **Playback and live edits**: Play runs the real driver, and the playhead is read from its channel blocks. An edit is heard without stopping unless it moves bytes the driver is reading; then the sequence restarts.
  - **Recording**: Record takes notes from the keyboard, the piano or MIDI into one channel, with a count-in and optional quantize.
  - **MIDI files**: Import MIDI reads format 0 and 1 files (tempo, notes, program changes and the controllers GEMS uses). Export MIDI writes format 1, and importing that file again gives back the same events.
- `app/README.md` says how a panel reads the model, makes an undoable edit, pushes banks and auditions.

Audio goes out through WASAPI in shared mode, event driven, on the device's
smallest period where the driver allows it (Windows 10 and later). The machine
runs at 53,267 Hz and is resampled to the device rate with a windowed-sinc
filter. One audio thread owns the machine; the UI and MIDI threads only queue
commands for it (see `platform/win/engine.h`). The status bar shows the queued
latency and the underrun count.

`gemsplay --play` does the same from the command line (`--volume 0.5` by
default); without it, it writes the WAV as before.

```
build\gems.exe --selftest C:\path\to\genesis-gems --shot out\shot.png [--light]
```

opens SHIP as a project and checks that its packed banks equal the kit's exports, that saving, undo and
reloading are exact, and that an edit changes what the driver writes to the chip; it also plays keyboard
notes, MIDI, a sequence and a sample at low volume for about 4 seconds, writes the window's own back
buffer to `shot_fm.png`, `shot_psg.png`, `shot_noise.png` and `shot.png` beside the path given,
prints measurements and exits 0 only if every check passed. It works on copies under `out\` and does not touch
your settings. The sequence editor's part (`app/seq/selftest_seq.cpp`) then:
- edits a scratch sequence through the editor's own functions and finds every opcode $61-$72 in the compiled bytes;
- plays a sequence and checks that each FM key-on comes while the driver's playhead is at the note's time;
- records a note, round-trips a MIDI file, and writes `shot_seq_roll.png` and `shot_seq_list.png`;
- undoes everything back to SHIP's exact bytes.

## Checks

```
build\test_ship C:\path\to\genesis-gems
build\test_live C:\path\to\genesis-gems      resampler, live bank replacement, chip-state accessors
build\test_smf [C:\path\to\genesis-gems]     MIDI file import/export (core/gemssmf.c); SHIP's sequences round-trip
```

| Check | Result |
| --- | --- |
| Idle driver is silent | yes |
| SHIP explosion sample, rate 5 (manual: 10.4 kHz; timer arithmetic: 10,653 Hz) | 10,639 Hz |
| FM note 57 lands on a harmonic of A | 1,326 Hz, the 3rd harmonic of 442 |
| Song 0 note pitches (by spectrum, not in the test) | 196, 220, 262, 294, 330, 392, 440 Hz: G A C D E G A |
| Speed | 60 s of song 0 renders in about 3.5 s on the development laptop |

Not checked: nobody has compared this by ear, or against a real Genesis or
another emulator. Tempo is driven by the 60 Hz interrupt and has not been
measured against a reference. The explosion sends 5,909 of the sample's 6,112
bytes to the DAC; that is the real driver's behaviour (it stops the DAC when it
loads the last block, FORMATS.md 3.4), not an emulation fault.
PSG tone was only checked as far as the pitch written to the chip (the kit's
one PSG tone patch has a silent envelope). Modulators and the looped, signed
and packed sample cases were checked against the driver in the emulated
machine (tests/test_envsample.c), not on hardware.

## How it fits together

```
core/gems.c      the machine: Z80 + 8 KB RAM, YM2612, PSG, bank register,
                 a window onto "68000 space" holding the four banks, and
                 the command queue calls from GEMS.A (start song, note on...)
core/psg.c       SN76489 (`gems_set_bank` swaps a bank while the driver runs; each bank
                 has a fixed region of 68000 space, see gems.h)
core/dcb.c       reads bytes out of dc.b assembler files
tools/gemsplay.c command-line player
platform/win/    live audio (WASAPI), resampler, MIDI input
app/             the application: state (app.h), one file per panel (panels/)
tests/           checks against the SHIP example
third_party/     Z80 and YM2612 emulators (see third_party/README.md)
```

`gems.h` is the whole interface: build a machine from five byte buffers, send
it GEMS commands, pull audio out.

## Next

1. Done in the shell: live audio out, MIDI in, keyboard, meters.
2. Read the editor's own files (`PATCH.BNK`, `ENVELOPE.BNK`, `SEQUENCE.BNK`,
   `SAMPLE.BNK`, `.MOD`), not only the exported `dc.b` banks.
3. The editor: patch, envelope, sample and sequence editing, exporting banks
   a game build can use.
4. Optional: a small ROM hosting the driver on a real Genesis, fed over an
   EverDrive's USB link.
5. Later: a front end for the SGI Indy, if a 175 MHz R4400 can keep up. The
   YM2612 emulator used here is cycle-accurate and far too slow for that; a
   lighter one would be needed.
