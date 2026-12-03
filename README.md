# bloxy-data

Source and data for Bloxy Cola, the rock–paper–scissors chess engine in the Intransitive+ browser extension for [meaf.us/rps2](https://meaf.us/rps2). Unofficial: not made or endorsed by meaf.

- `engine/`: the engine's complete source (Fairy-Stockfish search, Xero's RPS V6 adaptation, Bloxy Cola's evaluation and network). How to build it is in `engine/SOURCE.md`.
- `tables/tb.bin.gz`: the solved corner race tables the engine uses, with their SHA-256 in `tables/SHA256SUMS`. The extension downloads them from here.

The engine plays in bot games and in Analysis only.

License: GPL-3.0-or-later (`LICENSE`).
