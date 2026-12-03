# Bloxy Cola engine: source

Bloxy Cola's browser engine (`bloxy/sf/bloxy-sf.js` and `bloxy/sf/rps-engine.wasm` in this extension) is
Fairy-Stockfish's search with Bloxy Cola's evaluation. It is free software under the GNU General Public
License, version 3 or later (`COPYING.txt`), and this folder is its complete corresponding source.

It is built from three layers:

1. **Fairy-Stockfish** (https://github.com/fairy-stockfish/Fairy-Stockfish), the commit in
   `patches/engine-upstream.json`.
2. **HushHush**, Xero's (Wilson Wang's) adaptation of Fairy-Stockfish to RPS V6 for meaf.us:
   `patches/rps-v6.patch`, `rps_wasm.cpp` (the browser entry point) and `rps_tb_stub.cpp`.
   Copyright (C) 2026 Wilson Wang, GPL-3.0-or-later. HushHush's neural network is not used or included.
3. **Bloxy Cola** by Snowy (Intransitive+): `patches/bloxy-cola.patch` (the evaluation hook in
   `evaluate.cpp` and its start-up in `main.cpp`), `patches/rps_wasm-bloxy.patch`, and `bloxy/`: the
   evaluation itself (`engine.c`, with `bloxy_eval.c` as its interface), its trained network (`nn.h`),
   its fitted weights (`weights.h`) and the program that solves its corner race tables (`tb.c`;
   the extension ships the solved tables as `bloxy/tb.bin.gz`).

## Building

```sh
git clone https://github.com/fairy-stockfish/Fairy-Stockfish.git
cd Fairy-Stockfish
git checkout 226c7f18c854372d5612be2a7d7f14449ae5a239
git apply ../patches/rps-v6.patch
git apply ../patches/bloxy-cola.patch
cp ../rps_wasm.cpp ../rps_tb_stub.cpp src/ && (cd src && patch < ../../patches/rps_wasm-bloxy.patch)
cd .. && sh build.sh          # needs the Emscripten SDK 3.1.64 on PATH
```

`build.sh` writes `dist/rps-engine.js` and `dist/rps-engine.wasm`. The extension's `bloxy-sf.js` is
`rps-engine.js` with one change: its threads start from `globalThis.__bloxyWorkerUrl` when that is set
(see `build.sh`), so the engine can run from an extension inside the site's page.
