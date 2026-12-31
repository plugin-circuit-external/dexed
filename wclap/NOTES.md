# Dexed

A WCLAP port of [Dexed](https://github.com/asb2m10/dexed) by Pascal Gauthier (GPL-3.0, version 1.1.1, tag `v1.1.1` at c314161).
It is not an official build.

Build: `scripts/build-port.sh ../dexed` in `circuit-forge`.

## What works

`check-port.sh` passes. Tried by script in the kit's test page, in Chromium, each time looking at the module's state and sound:

- the original editor, meters, algorithm display, keyboard, scaling up to 150 %, hiding the keyboard
- cartridge manager: LOAD, SAVE, browsing the user's cartridges, choosing programs, dragging programs into the active cartridge
- STORE into the session, over the current cartridge, as a new cartridge and into an external file; INIT; the program menu
- tuning with SCL and KBM files, the tuning window, reset; engine type, pitch bend range, MPE switch, profiles
- MIDI learn and its removal, program change, mono mode, state saved and loaded with the editor open

There is no screenshot on the original's website or in its README, so the editor was compared with a picture that the unchanged
original source drew of its own editor on macOS.

The sound is the original's: 3176 renders of 1056 programs in all three engine types, with chords, controllers, program changes,
mono mode, tuning and saved states, rendered natively for Intel by the original source and by this one, are identical to the bit.

## What doesn't

- The original's 33 cartridges are missing: nobody states their licence. There is one with 32 times Dexed's own INIT VOICE. Load
  your own `.syx` files with LOAD, which copies them into the user's folder. One with the name of another gets a free name.
- Sending to a DX7 does nothing, and sysex from the host doesn't arrive: the kit has neither.
- SHOW DIR does nothing, and files can't be dropped onto the editor.
- Whether saved cartridges, profiles and settings survive a restart depends on the host giving the plugin a folder. The active
  cartridge and program are part of the session's state.

Not tested: MTS-ESP, MPE with an MPE controller, the page in a native host, long sessions.

## What was changed

Two modules: `module.wasm` plays, `ui.wasm` holds a second processor that is only edited and shown. `wclap/sync.h` lists what they
exchange beside parameters. In `source/`:

- **Real time:** panic and mono mode are flags instead of queued functions, a program change makes no strings, MIDI learn is
  finished on the message thread (`MidiCCHandler`), without MIDI output no sysex is made for a parameter change (`SysexComm`).
  Loading a cartridge and resetting the tuning take the callback lock.
- **`DEXED_NO_EDITOR`:** the module is built without the editor, its images and its dialogs.
- **Cartridge manager:** reads the folders from a timer if there are no threads.
- **Bugs of the original:** controller 127 was read behind the end of an array, a profile whose name starts with `~` was lost, values
  of a profile that are no numbers reached the sound.

## Licences in the source tree

- `builtin_pgm.zip` (cartridges) has no licence and isn't in the bundle.
- tuning-library reads the lines of tuning files with a function from a gist without a licence. It isn't in the bundle:
  `wclap/shim/getline.h` is written anew, and `CMakeLists.txt` puts it into a copy of the library.
- msfa and Noto Sans are Apache 2.0. The OPL engine and the filter are GPL-3.0 or later like Dexed itself.
- The artwork by AZur Studio has no licence of its own; it is part of the GPL repository.
