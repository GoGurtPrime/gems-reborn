# Third-party code

| Folder | What | Licence | From |
| --- | --- | --- | --- |
| `z80/` | Z80 CPU emulator by Nicolas Allemand | MIT (`z80/LICENSE`) | github.com/superzazu/z80 |
| `nuked-opn2/` | Nuked OPN2, a cycle-accurate YM2612/YM3438 by Alexey Khokholov | LGPL 2.1 or later (`nuked-opn2/LICENSE`) | github.com/nukeykt/Nuked-OPN2, version 1.0.12 |
| `imgui/` | Dear ImGui, docking branch, with the Win32 and DirectX 11 backends (no demo, no other backends) | MIT (`imgui/LICENSE.txt`) | github.com/ocornut/imgui, tag v1.93.1-docking |

## Local changes

- `z80/z80.c`, `exec_opcode_cb`: `BIT n,(HL)` no longer writes the byte back to
  memory. The write is invisible on RAM, but the GEMS driver polls the YM2612
  status with `BIT 0,(HL)`, and the write-back landed in the chip's address
  latch, so the driver's next data write went to the wrong register and its
  sample timer was never reset. Samples played about 11% fast until this was
  fixed.

Nuked OPN2 and Dear ImGui are unmodified.
