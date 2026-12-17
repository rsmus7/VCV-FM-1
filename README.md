# VibeFM – VCV Rack plugin

Run **VIBE FM / M-VAVE FM-1** firmwares (WebAssembly) as a VCV Rack module.

The plugin embeds [WAMR](https://github.com/bytecodealliance/wasm-micro-runtime)
(classic interpreter, shared memory + atomics) and implements the firmware ABI of
the [VIBE FM SDK](https://github.com/Vibe-FM-SDK/vibe-fm-sdk) (Apache-2.0):
host log/request/store natives, event queue, audio I/O, display framebuffer,
LEDs, parameters, MIDI in/out (incl. SysEx), persistent store and a media folder.

## Module "Vibe" (40 HP)

- 480x320 display with touch support
- 25 keys, 16 pads, 7 encoders (E1-E4, A, B, DATA)
- Audio In 1/2, Audio Out L/R, CV out, Gate out
- MIDI In / MIDI Out (DIN-style jacks, SysEx supported)
- Firmware loaded at runtime via context menu from a `.wasm` or `.zip` file
- Per-firmware persistent store, user-selectable media folder

## Build

Requires the [VCV Rack SDK](https://vcvrack.com/manual/Building) next to the
plugin directory (`../Rack-SDK`). Built against Rack SDK **2.6.6**, runs on
Rack **2.6.x** (for another minor version, rebuild with the matching SDK):

```sh
make -j$(nproc)
```

## Firmware compatibility

Firmwares are the official M-VAVE FM-1 / VIBE FM `.wasm` builds (e.g. from
thefirmwarehub.com). Verified with the SDK's test firmwares
(OberVave 3.4, VIBE DJ 1.2) using `tests/harness.cpp`.

## License

GPL-3.0-or-later (see LICENSE). The vendored WAMR subset is
Apache-2.0-with-LLVM-exception, miniz is MIT/public domain.
