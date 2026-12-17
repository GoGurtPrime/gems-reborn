# gems-reborn

A modern rebuild of GEMS, Sega's Genesis music system, around the original
sound driver.

GEMS for DOS needed a Genesis on a development board and an MPU-401 card to
make a sound. This project runs the original, unmodified GEMS 2.5 Z80 driver
inside an emulated Genesis sound system, so the same banks play on an ordinary
PC with nothing attached. The editor on top of it is still to be written.

**Status: first proof of concept.** The driver boots, takes the same commands
a game sends it, and plays the SHIP example's music, FM sound effects, PSG
noise and digital sample to a WAV file. There is no editor, no live audio and
no MIDI input yet.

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

The core is plain C99 with no platform calls.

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

## Checks

```
build\test_ship C:\path\to\genesis-gems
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
bytes to the DAC; whether the real driver also stops short is not known yet.
PSG tone was only checked as far as the pitch written to the chip (the kit's
one PSG tone patch has a silent envelope). Envelopes (the modulator bank) are
untested because SHIP's is empty.

## How it fits together

```
core/gems.c      the machine: Z80 + 8 KB RAM, YM2612, PSG, bank register,
                 a window onto "68000 space" holding the four banks, and
                 the command queue calls from GEMS.A (start song, note on...)
core/psg.c       SN76489
core/dcb.c       reads bytes out of dc.b assembler files
tools/gemsplay.c command-line player
tests/           checks against the SHIP example
third_party/     Z80 and YM2612 emulators (see third_party/README.md)
```

`gems.h` is the whole interface: build a machine from five byte buffers, send
it GEMS commands, pull audio out.

## Next

1. Live audio out and MIDI in on Windows, so a keyboard plays patches.
2. Read the editor's own files (`PATCH.BNK`, `ENVELOPE.BNK`, `SEQUENCE.BNK`,
   `SAMPLE.BNK`, `.MOD`), not only the exported `dc.b` banks.
3. The editor: patch, envelope, sample and sequence editing, exporting banks
   a game build can use.
4. Optional: a small ROM hosting the driver on a real Genesis, fed over an
   EverDrive's USB link.
5. Later: a front end for the SGI Indy, if a 175 MHz R4400 can keep up. The
   YM2612 emulator used here is cycle-accurate and far too slow for that; a
   lighter one would be needed.
