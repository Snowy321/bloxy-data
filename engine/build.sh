#!/bin/sh
# Browser build of Bloxy Cola (Fairy-Stockfish + HushHush V6 + Bloxy Cola's evaluation). Run from this folder
# after preparing Fairy-Stockfish/ as in SOURCE.md.
set -e
SRC=Fairy-Stockfish/src
cp bloxy/engine.c bloxy/nn.h bloxy/weights.h bloxy/bloxy_eval.c $SRC/
mkdir -p dist
(cd $SRC && emcc -O3 -pthread -msimd128 -c -Wno-unused-function -I. '-DNN_FILE="nn.h"' bloxy_eval.c -o bloxy_eval_wasm.o)
SRCS="benchmark.cpp bitbase.cpp bitboard.cpp endgame.cpp evaluate.cpp material.cpp misc.cpp movegen.cpp movepick.cpp pawns.cpp position.cpp psqt.cpp search.cpp thread.cpp timeman.cpp tt.cpp uci.cpp ucioption.cpp tune.cpp syzygy/tbprobe.cpp nnue/evaluate_nnue.cpp nnue/features/half_ka_v2.cpp partner.cpp parser.cpp piece.cpp variant.cpp xboard.cpp nnue/features/half_ka_v2_variants.cpp rps_wasm.cpp rps_tb_stub.cpp"
(cd $SRC && em++ -std=c++17 -O3 -flto -Wall -Wno-unused-variable -pthread -I. -DNDEBUG -DLARGEBOARDS -DPRECOMPUTED_MAGICS -DNNUE_EMBEDDING_OFF -DUSE_POPCNT \
  -msimd128 -msse -msse2 -msse3 -mssse3 -msse4.1 -DUSE_SSE2 -DUSE_SSSE3 -DUSE_SSE41 $SRCS bloxy_eval_wasm.o \
  -sPTHREAD_POOL_SIZE=8 -sPTHREAD_POOL_SIZE_STRICT=0 -sDEFAULT_PTHREAD_STACK_SIZE=8MB -sSTACK_SIZE=1MB \
  -sINITIAL_MEMORY=256MB -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=2GB -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=RpsEngineModule \
  -sENVIRONMENT=web,worker,node -sFORCE_FILESYSTEM=1 -sEXIT_RUNTIME=0 -sEXPORTED_RUNTIME_METHODS=FS,UTF8ToString,HEAPU8 \
  -sEXPORTED_FUNCTIONS=_malloc,_free,_bloxy_set_tables,_bloxy_tables_size --bind -o ../../dist/rps-engine.js)
# the extension's copy: threads start from a page-owned URL when one is given
sed 's|new Worker(new URL("rps-engine.js",import.meta.url),workerOptions)|new Worker(globalThis.__bloxyWorkerUrl\|\|new URL("rps-engine.js",import.meta.url),workerOptions)|' dist/rps-engine.js > dist/bloxy-sf.js
