# GEMS 2.5 file formats

This document describes, byte by byte, every file that GEMS 2.5 reads and
writes:

* the DOS editor's project files;
* the four banks the Z80 driver reads;
* the `dc.b` text the editor exports them as.

`core/gemsmodel.c` and `core/gemsfile.c` implement them.

Each field carries a status:

* **confirmed** means one of three things:
  * the driver source says so;
  * the manual says so;
  * the code reproduces the kit's own files byte for byte (`tests/test_formats.c`).
* **inferred** means it was read from the editor's code (GEMS.EXE, disassembled), or guessed from the data, with nothing in the kit to test it against.
* **unknown** means its purpose is not known; it is kept as found.

All numbers are little-endian unless stated otherwise. "Word" means 16 bits.

The kit has only two projects. SHIP/MUSIC has 19 patches, 2 sequences and
1 sample. FMLIB is empty. Neither has a modulator. Anything that only a
modulator, a looped or packed sample, or a Label/Goto/If/Store/Volume event
would show is therefore inferred.

## 1. The project (`.MOD`)

The file is 300 bytes: three records of 100 bytes. Each record is a C string,
and the bytes after its NUL are left over from memory. They are kept as
found (**confirmed**: `SHIP.MOD`, `DEMO.MOD` and `SOUND.MOD` all load and save byte-identical).

| Offset | Size | Contents | Status |
| --- | --- | --- | --- |
| 0 | 100 | Directory, `.` in every kit file | inferred |
| 100 | 100 | Patch bank file name, e.g. `PATCH.BNK` | inferred (from the editor's code) |
| 200 | 100 | Sequence bank file name, e.g. `SEQUENCE.BNK` | inferred (from the editor's code) |

* The envelope and sample banks are always `ENVELOPE.BNK` and `SAMPLE.BNK`. This is **inferred**: the editor's code uses fixed names for them.
* Files are looked for in the `.MOD`'s own folder.
* The editor's load code reads further 100-byte records with defaults when they are missing. What it would use them for is **unknown**.
* In memory the editor holds the module as one structure: the four bank images back to back, then these names.

## 2. Banks in the editor (`.BNK`)

Every bank is laid out the same way:

* a 100-byte header;
* 128 fixed-size records;
* except for ENVELOPE.BNK, a 512-byte table.

| Part | Size | Contents | Status |
| --- | --- | --- | --- |
| Header | 100 | Bank name as a C string (`<Untitled>` in the kit), then zeros | name confirmed; the rest unknown, kept |
| Records | 128 × n | One per slot, 0-127 | confirmed (sizes below) |
| Table | 512 | 128 DOS far pointers (segment:offset), written from the editor's memory | unknown, kept; new files get zeros (inferred safe: the editor rebuilds them at load) |

Names are C strings in fixed fields. Bytes after the NUL are leftovers and
are kept. An empty slot is named `<Unused #n>`.

### PATCH.BNK

10852 bytes, with 80-byte records.

| Offset | Size | Field | Status |
| --- | --- | --- | --- |
| 0 | 2 | Type: 0 FM, 1 digital, 2 PSG tone, 3 PSG noise, 99 unused | confirmed |
| 2 | 28 | Name | confirmed |
| 30 | 50 | Data: FM uses 38 bytes, PSG 6 (same layout as in the driver bank, §3.1). Digital patches store nothing here (all zero in the kit). | confirmed |

The model keeps all 50 bytes as they are. A slot counts as used when its
type is not 99.

### ENVELOPE.BNK (modulators)

14436 bytes, with 112-byte records and no table.

| Offset | Size | Field | Status |
| --- | --- | --- | --- |
| 0 | 2 | Type: 0 pitch, 99 unused | inferred (the editor's export code) |
| 2 | 28 | Name | confirmed (layout) |
| 30 | 2 | Initial value, signed, in 1/256 semitone | inferred |
| 32 | 80 | 20 segments of {word length, signed word slope}. The list ends at the first length of 0. | inferred |

SHIP's file holds old data in unused records. That data is kept.

### SEQUENCE.BNK

3684 bytes, with 24-byte records.

| Offset | Size | Field | Status |
| --- | --- | --- | --- |
| 0 | 24 | Name | confirmed |

* A sequence is "used" unless its name starts with `<Unused #`. The editor compares the first nine characters. This is **confirmed**: the SBANK.INC sequence count matches.
* The events are in `SEQn` files (§2.1).

### SAMPLE.BNK

8036 bytes, with 58-byte records.

| Offset | Size | Field | Status |
| --- | --- | --- | --- |
| 0 | 24 | Name. Used unless it starts with `<Unused #` | confirmed |
| 24 | 20 | Sample file name, in the project folder. SHIP's has a trailing space, which is trimmed when opening. | confirmed |
| 44 | 2 | File length in bytes | confirmed |
| 46 | 2 | Header length: bytes skipped at the start | confirmed (0 in SHIP); use inferred |
| 48 | 2 | Loop start (sample index after the header) | inferred |
| 50 | 2 | Loop end | inferred |
| 52 | 2 | Trailer length: bytes ignored at the end | inferred |
| 54 | 2 | Rate code 5-10 (5 = 10.4 kHz … 10 = 5.2 kHz) | confirmed (5 in SHIP, matching the manual's table) |
| 56 | 2 | Flags (below) | bits 0-3 inferred; the rest unknown, kept |

The flags are:

* bit 0: looped;
* bit 1: clip at note off;
* bit 2: the file is signed (the compiler adds $80);
* bit 3: 4-bit packed, two samples per byte.

The flag meanings come from the export code and from the driver's
descriptor flags (§3.4). SHIP's only sample has flags 0.

Unused records hold uninitialized memory, which is kept.

`EXPLODE.IFF` in SHIP is raw 8-bit unsigned data with header length 0,
despite its name. The editor's own sample-loading defaults (for example
whether it parses IFF headers) are **unknown**.

`gems_import_sample` goes by the file's contents:

* an IFF `8SVX` file gets its BODY located and is marked signed;
* a RIFF `WAVE` file gets its `data` chunk located and is marked unsigned;
* anything else is raw, with header 0.

This is a choice made here, not GEMS behaviour.

### 2.1 SEQn (sequence events)

One file per sequence, `SEQ0` … `SEQ127`, made of 10-byte records:

| Offset | Size | Field | Status |
| --- | --- | --- | --- |
| 0 | 4 | Time in 1/24 beats from the start of the sequence | confirmed |
| 4 | 1 | Channel within the sequence | confirmed |
| 5 | 1 | Status: $90 note, $B0 controller, $C0 program, $E0 pitch bend. 0 ends the list. | confirmed |
| 6 | 1 | MIDI data 1 (note, controller number, program, bend LSB) | confirmed |
| 7 | 1 | MIDI data 2 (velocity, controller value, bend MSB) | confirmed |
| 8 | 2 | Notes: duration in 1/24 beats. Controllers 75, 76 and 84 keep a value in the low byte. On other events it holds leftover values. | duration confirmed; the rest inferred |

* Records are in time order. The order of records with equal times matters to the compiler.
* The end record (status 0) and anything after it are kept as found.
* A SEQn file belongs to the slot with the same number (**confirmed**: SEQ0 and SEQ1 compile to SHIP's sequences 0 and 1).
* SHIP also holds SEQ2-SEQ6 for slots that are now unused. They load and save byte-identical, and they compile and decompile cleanly.

What each event means is described by the compiler (§4).

## 3. The driver's banks

These are the bytes of PBANK, MBANK, SBANK and DBANK.ASM, and what the Z80
driver reads. Every field here is **confirmed**:

* by the driver source;
* by reproducing SHIP's four exports byte for byte from its editor files.

The exceptions are noted.

### 3.1 Patches (PBANK)

The bank starts with one word per patch, for patches 0 to the last used one.
Each word is the patch's offset from the start of the bank. The patches
follow in order. Each patch starts with its type byte.

* An unused slot before the last used one is the single byte 99.
* Patch sizes are: FM 39, digital 2, PSG 7, unused 1.

**FM, type 0, then 38 bytes.** Offsets count from the byte after the type.

| Offset | Contents |
| --- | --- |
| 0 | LFO: bit 3 on, bits 0-2 frequency (YM register $22) |
| 1 | Bit 6: channel 3 special mode (ORed into register $27) |
| 2 | Register $B0: feedback in bits 3-5, algorithm in bits 0-2 |
| 3 | Register $B4: left bit 7, right bit 6, AMS bits 4-5, PMS bits 0-2 |
| 4-9 | Operator at register slot $30 (operator 1) |
| 10-15 | Slot $34 (operator 3) |
| 16-21 | Slot $38 (operator 2) |
| 22-27 | Slot $3C (operator 4) |
| 28-35 | Channel 3 mode frequencies, as (high byte, low byte) pairs for registers ($A6,$A2), ($AC,$A8), ($AD,$A9), ($AE,$AA) |
| 36 | Operator enable bits, shifted left 4 into the key-on byte (bit 0 is operator 1 … bit 3 is operator 4) |
| 37 | Always 0. Not used. |

Each operator block holds the bytes for registers $30, $40, $50, $60, $70
and $80. In order:

* DT/MUL;
* TL;
* RS/AR;
* AM/D1R;
* D2R;
* SL/RR.

**Inferred:** the mapping of the four channel 3 pairs to operators 4, 3, 1
and 2. It follows Yamaha's register map, not GEMS documentation.

**PSG tone or noise, type 2 or 3, then 6 bytes.**

| Offset | Contents |
| --- | --- |
| 0 | Noise control for noise patches: bits 0-1 the clock divide (3 = clocked by tone 3), bit 2 white noise |
| 1 | Attack rate |
| 2 | Sustain level, 0-15 (the driver shifts it left 4) |
| 3 | Attack level, 0-15 (shifted left 4) |
| 4 | Decay rate |
| 5 | Release rate |

* In the driver's envelope, level $FF is silent.
* The attack subtracts the attack rate each tick until the level reaches the attack level.
* The decay then moves the level to the sustain level.
* The release adds the release rate until the level overflows.
* Field names are **inferred** from the driver's labels.
* The driver decides "clocked by tone 3" by testing the byte before the noise byte (the type byte) `& 3 == 3`. For a noise patch that is always true. This is observed in the driver source, not a documented behaviour.

**Digital, type 1, then 1 byte.**

* The byte is the rate code. The editor always writes 4, which means "use the sample's own rate".
* Digital patches store no data in PATCH.BNK. The sample played is chosen by the note (§3.4).

### 3.2 Modulators (MBANK)

The bank starts with one offset word per modulator, for modulators 0 to the
last used one.

Pitch modulators are laid out as:

* the initial value (signed word, 1/256 semitone);
* segments of {length byte, signed slope word};
* a 0 byte at the end.

An unused slot below the last used one is `0,0,0`.

**Inferred** (from the editor's code and the driver; no kit example):

* The driver copies a modulator into a 32-byte buffer, which allows 9 full segments. The editor allows 20 and does not check. A longer modulator would overrun the buffer.
* The length is a byte in the bank but a word in the editor. Only the low byte is exported.

### 3.3 Sequences (SBANK)

* The bank starts with one offset word per sequence, for 0 to the last used one. The editor has an option to write all 128.
* Each sequence descriptor is a channel count byte, then one offset word per channel, measured from the start of the bank.
* An unused slot's descriptor is the single byte 0.
* Channel data follows all the descriptors, in sequence and then channel order.
* All offsets are 16 bits. A bank over 64 KB wraps (`gems_pack` returns 1).
* The channel count is the number of channels, starting from 0, up to the first channel that compiles to nothing. A sequence that uses channels 0 and 2 but not 1 exports only channel 0. This is **confirmed** in the editor's code, and the model does the same.

Channel data is a byte code:

| Byte(s) | Meaning |
| --- | --- |
| $00-$5F | Note. MIDI note − 12, so 48 is C4. Plays for the current duration, then waits the current delay. |
| $80-$BF | Duration. 6 bits per byte, big-endian, run of consecutive bytes. |
| $C0-$FF | Delay (time until the next event). Same encoding. |
| $60 | End of channel |
| $61 p | Program change |
| $62 n | Modulator |
| $63 | Nothing: waits the current delay |
| $64 n | Loop start, n times. 127 means forever. |
| $65 | Loop end |
| $66 0/1 | Modulator retrigger on note on |
| $67 0/1 | Sustain |
| $68 v | Tempo, beats per minute − 40 |
| $69 v | Mute (bits 0-3 channel, bit 4 unmute) |
| $6A v | Priority |
| $6B n | Start sequence n (0-255) |
| $6C lo hi | Pitch bend in 1/256 semitone, signed |
| $6D | This channel runs at the effects tempo |
| $6E r | Sample rate (4 = sample's own, 5-10) |
| $6F lo hi | Goto. Signed offset from the byte after the offset. |
| $70 m v | Store v in mailbox m |
| $71 m rel v n | If mailbox m `rel` v, run the next n bytes; otherwise skip them. rel: 0 =, 1 ≠, 2 >, 3 ≥, 4 <, 5 ≤ |
| $72 code v | Special. 0 stop sequence, 1 pause, 2 resume, 3 pause music, 4 master attenuation, 5 channel attenuation |

The opcodes, encodings and relations are **confirmed** by the driver
source. Which of them SHIP exercises: notes, durations, delays, $60, $61,
$62, $63, $64, $65 and $68.

### 3.4 Samples (DBANK)

There is one 12-byte descriptor per sample, for 0 to the last used one. The
sample data follows.

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 1 | Flags (record bits 0-3) × 16 + rate code |
| 1 | 3 | Offset of the data from the start of the bank (24-bit) |
| 4 | 2 | 0 (the editor says "headers compiled out") |
| 6 | 2 | Looped: loop end + 1. Otherwise: total length. |
| 8 | 2 | Looped: loop end − loop start + 1. Otherwise 0. |
| 10 | 2 | Looped: bytes after the loop end. Otherwise 0. |

Definitions and rules:

* total = file length − header − trailer. This is halved when the sample is packed.
* "Bytes after the loop end" = file length − trailer − (header + loop end) − 1.
* Unused slots below the last used one have 12 zero bytes.
* The first sample's data starts at (number of descriptors) × 12.
* Each sample's data is the file from `header` on, `total` bytes long.
  * Signed samples have $80 added to each byte.
  * Packed samples take two file bytes a and b and store `(a >> 4) | (b & $F0)`.

Status:

* The unlooped, unsigned, unpacked case is **confirmed**: SHIP's explosion.
* The looped, signed and packed cases are **inferred** from the editor's export code. None is in the kit.

Which sample a digital patch plays is set by the note. Samples 0-47 are
notes C4-B7, and samples 48-95 are C0-B3 (**confirmed**, from the manual).

## 4. Compiling a sequence

The editor turns each channel's events into the byte code of §3.3.
`compile_ch` in `core/gemsmodel.c` is a step-by-step transcription of the
editor's compiler, read from GEMS.EXE. It reproduces all seven of SHIP's
exported channels exactly (**confirmed**).

### Which events count

An event counts only if it is on the channel being compiled and is one of:

* a note with velocity other than 0 (a note-off is ignored);
* a program change;
* a pitch bend;
* a controller in {7, 16, 18, 19, 64, 68, 70, 71, 72, 73, 75, 76, 80, 81, 82, 83, 84}.

Everything else is skipped.

### Mapping

| Event | Bytes | Status |
| --- | --- | --- |
| Note n | `n − 12`, clamped to 0-95; at least one byte | confirmed |
| Program p | `$61 p` | confirmed |
| Pitch bend | `$6C` + ((d2 << 4) + (d1 >> 3) − $400) as a word | inferred |
| CC 7 v (volume) | `$72 05 (127 − v)`: special code 5, channel attenuation | inferred |
| CC 16 v (tempo) | `$68 v`; v = bpm − 40 | confirmed |
| CC 18 v (mute) | `$69 v` | inferred |
| CC 19 v (priority) | `$6A v` | inferred |
| CC 64 v (sustain) | `$67 (v ≥ 64)` | inferred |
| CC 68 v (modulator retrigger) | `$66 (v ≥ 64)` | inferred |
| CC 70 (effects tempo) | `$6D` | inferred |
| CC 71 v (sample rate) | `$6E v` | inferred |
| CC 72 n (label) | `$63`; marks a label | inferred |
| CC 73 n (goto) | `$6F` + offset to label n (0 if undefined) | inferred |
| CC 75 v (if) | `$71 (v & 31) (v >> 5) dur.lo n`, guarding the next event (below) | inferred |
| CC 76 m (store) | `$70 m dur.lo` | inferred |
| CC 80 n (modulator) | `$62 n` | confirmed |
| CC 81 n (loop start) | `$64 n` then `$63` (below) | confirmed |
| CC 81 0 (loop end) | `$65` | confirmed |
| CC 82 n / CC 83 n | `$6B n` / `$6B n+128` | inferred |
| CC 84 code | `$72 code dur.lo` | inferred |

The If relation `v >> 5` can only be 0-3 from a 7-bit controller value. It
is not known whether the editor offers ≥ (3) to ≤ (5) some other way.

The manual describes Label, Goto, If and Store, but gives no controller
numbers. The numbers above come only from the editor's compiler.

### Timing

The compiler keeps track of the last duration and delay it emitted. It
writes a new one only when the value changes.

1. If the first counted event is not at time 0, the channel starts with that delay and a `$63`.
2. Before each event's opcode, it writes the delay to the next counted event on the channel. For the last event, it writes the time until the latest note end (0 if that has passed). Delays are taken mod 65536.
3. A note writes its duration first, if the duration changed.
4. A loop start writes no delay of its own. The `$63` that follows it carries the delay, so time inside the loop starts at the loop.
5. A label forgets the remembered delay and duration, because a jump can land there.
6. An If is emitted only when the next counted event has the same time and is not another If, a loop or a label. Otherwise it becomes a `$63`. The guarded event is written with a delay of 0 (`$C0`), and a `$63` follows it with the real delay.

The channel ends with `$60`.

## 5. The exported text

The `.ASM` files are the bytes of §3 written as `dc.b` lines.

* Lines end in CR LF, and there is no end-of-file byte. This is **confirmed**.
* Comments use `;`. The editor has a setting for `*` instead; this is **inferred**.
* Offset tables print each word as two bytes, with the offset in decimal in a comment.
* Data lines hold eight `$XX` values each.
* Each patch, modulator, sequence channel and sample is preceded by a `*` comment line naming it.
* SBANK.INC lists the sequence count, then each name in upper case.

The exact text of every line, including tab placement, is in the emitter
functions of `core/gemsmodel.c`. Both the SHIP and FMLIB exports are
reproduced byte for byte (**confirmed**).

## 6. Not covered

The following are left out of the model:

* The patch editor's import and export of single patches. The manual describes these file types, but they are not in the kit and are not implemented.
* MIDI file import and live MIDI recording. The SEQn event list is what they produce.
* The editor's configuration and any state the `.MOD` might hold beyond the three names.
