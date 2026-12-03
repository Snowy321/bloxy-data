/*
  Hushhush RPS V6, an analysis engine derived from Fairy-Stockfish.
  Copyright (C) 2026 Wilson Wang

  Modified from Fairy-Stockfish (https://github.com/fairy-stockfish/Fairy-Stockfish)
  in September 2026: a 9x9 "rps-v6" variant, a WebAssembly port, and the
  analysis layer in js/. See SOURCE.md.

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.

  The neural network file rps-v6.nnue is NOT covered by this licence:
  it is trained data, loaded at run time, Copyright (C) 2026 Wilson Wang,
  all rights reserved.
*/

/*
  Browser build of the RPS V6 engine: no generated tablebases.

  The native engine links rps_tb.cpp, which memory-maps the 66 GB table set and
  needs OpenMP. Neither travels to a browser, so the WASM build links this stub
  instead. search.cpp and ucioption.cpp keep their tablebase call sites; every
  probe simply reports "not available", exactly as it does natively when
  "RPS Tablebase Path" is unset.
*/

#include "rps_tb.h"

namespace Stockfish {

class Position;

namespace RpsTablebase {

void init(const std::string&) noexcept {}

bool enabled() noexcept { return false; }

bool probe(const Position&, std::uint64_t, int&, int&, std::uint64_t&) noexcept {
    return false;
}

}
}
