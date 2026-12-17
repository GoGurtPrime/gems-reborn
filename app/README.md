# Writing a panel

The application is one state object (`App`, `app.h`) and one file per panel in
`panels/`. A panel is a function `void panel_xxx(App &a)` that calls
`ImGui::Begin("Title")` ... `ImGui::End()`. To add one:

1. Create `app/panels/xxx.cpp` (CMake picks up every `app/panels/*.cpp`; re-run
   the build so it re-globs).
2. Declare `void panel_xxx(App &a);` in `ui.h` and call it from `ui_main()` in `ui.cpp`.
3. Dock it by name in `build_default_layout()` in `ui.cpp`. The four editor
   placeholders ("Envelope Editor", "Sample Editor", "Sequence Editor") live in
   `panels/placeholders.cpp`: delete the one you replace.

Everything below is in `app.h`. `panels/patch_editor.cpp` is the worked example.

## a) Read the model

```cpp
gems_model *m = app_model(a);          // nullptr when no project is open
if (!m) { ImGui::TextDisabled("No project open."); ImGui::End(); return; }
const gems_envelope &e = m->env[slot]; // core/gemsmodel.h: patch[], env[], seq[], sample[] (128 slots each)
```

Read it freely, on the UI thread. Never keep a pointer into the model across frames
(opening another project frees it), and never write to it directly: that skips undo,
the dirty flag and the live driver.

## b) Make an undoable edit

```cpp
app_edit(a, "label", BANK_ENVELOPES, key, redo, undo);
```

`redo` applies the change to a `gems_model &`, `undo` reverses it; both are run again
by redo/undo, so capture the values, not pointers. `key` is 0, or a value from
`edit_key(slot, param, ...)`: edits with the same non-zero key made while a control is
still held (a drag, typing in a field) merge into one undo step. The step closes by itself
when no ImGui item is active. For a patch slot there are shortcuts:

```cpp
app_edit_patch(a, slot, "total level", edit_key(slot, 24, op), [&](gems_patch &p) { /* change p */ });
app_edit_patches(a, "new patch", [&](gems_model &g) { /* change several slots */ });
```

An edit that changes nothing records nothing. For an envelope, write the same thing by hand:

```cpp
gems_envelope before = m->env[i], after = before;  after.initial = v;
app_edit(a, "initial level", BANK_ENVELOPES, edit_key(i, 1),
         [i, after](gems_model &g) { g.env[i] = after; },
         [i, before](gems_model &g) { g.env[i] = before; });
```

`app_undo(a)` and `app_redo(a)` are bound to Ctrl+Z and Ctrl+Y by `ui_main()`.

## c) Repack and push to the driver

`app_edit` (and undo/redo) already do it: they call `gems_pack` and, for each bank
named in the mask (`BANK_PATCHES`, `BANK_ENVELOPES`, `BANK_SEQUENCES`, `BANK_SAMPLES`)
whose bytes changed, hand the new bank to the running driver with `engine_set_bank`, so the
next note uses the edit. It takes well under a millisecond for SHIP, so a slider can do
it every frame. To push without an edit, `app_push_banks(a, mask)`. The mask must name
every bank the edit changes.

Patches reach the driver's cached copies through command 3 (the core compares the old and
new patch bank and sends it for each changed patch). Sequences, envelopes and samples are read by the driver
as they play, so a replaced bank is used from the next note or loop.

## d) Audition

```cpp
app_select_channel(a, ch);   // GEMS channel 0-15 the keyboard uses
app_select_patch(a, n);      // program change on that channel
app_note_on(a, 60);          // MIDI note numbers; 60 = C4 (the driver is sent note - 12)
app_note_off(a, 60);
app_play_seq(a, n);  app_stop_seq(a);  app_stop_all(a);   // transport
```

Or talk to the engine directly (`a.eng`, `platform/win/engine.h`): `engine_start_song`,
`engine_set_env`, and so on. The engine runs the machine on its own thread; these calls only queue.
Meters are in `a.meters` (`fm_reg[2][256]` is the last value the driver wrote to each YM2612
register, handy for checking that an edit reached the chip).

## Saving and the dirty flag

`app_dirty(a)` is true when the project differs from what was last saved. Save, Save As,
Export and the confirm-before-discarding dialog are in `ui.cpp`/`project.cpp`; panels do not
need to touch them.

## Minimal example

`app/panels/hello.cpp`, listed in `ui.h`/`ui.cpp` as above:

```cpp
#include "imgui.h"
#include "../ui.h"

void panel_hello(App &a)
{
    ImGui::Begin("Hello");
    gems_model *m = app_model(a);
    if (m) {
        int slot = a.sel_patch;
        gems_patch p = m->patch[slot];                       // a) read
        int type = p.type;
        ImGui::Text("Patch %d: %s", slot, p.name);
        if (ImGui::Button("Rename to Hello"))                // b) undoable edit, c) pushed to the driver
            app_edit_patch(a, slot, "rename patch", 0, [](gems_patch &q) { gems_set_name(q.name, sizeof q.name, "Hello"); });
        if (ImGui::Button("Hear it")) { app_note_on(a, 60); }   // d) audition
        if (ImGui::IsItemDeactivated()) app_note_off(a, 60);
        (void)type;
    }
    ImGui::End();
}
```

## Testing

`gems --selftest <kit> --shot out\shot.png` (see `selftest.cpp`) drives the app through these
same functions; add a step there for your panel's edit path. It writes `shot_fm.png`,
`shot_psg.png`, `shot_noise.png` and `shot.png` beside the path you give.
