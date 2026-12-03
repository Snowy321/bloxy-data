/* Bloxy Cola's evaluation (hand-made features + network correction + exact corner races), as a library
   for Fairy-Stockfish's search. Board codes: 0 empty, 1..3 Blue R,P,S, 4..6 Red R,P,S; side 0 = Blue. */
#define NATIVE
#define TLS _Thread_local
#define LAB
#define TB
#define PARTIAL
#define NN
#define HAVE_WEIGHTS
#include "engine.c"
static int bloxy_ready = 0;
int bloxy_init(const char *tbpath) {
  init_tables(); init_lmr(); default_weights();
  if (!tbpath) { tb_on = 0; bloxy_ready = 1; return 0; }
  FILE *f = fopen(tbpath, "rb"); size_t sz = (size_t)81 * TBNST;
  tb_A = malloc(sz); tb_D = malloc(sz);
  if (!f || fread(tb_A, 1, sz, f) != sz || fread(tb_D, 1, sz, f) != sz) { tb_on = 0; } else tb_on = 1;
  if (f) fclose(f);
  bloxy_ready = 1; return tb_on;
}
int bloxy_eval(const unsigned char *b, int side, int quiet) {
  clear_board();
  for (int s = 0; s < 81; s++) if (b[s]) add_piece(s, b[s]);
  stm = side; rule50 = quiet;
  return evaluate();
}
/* the browser build hands the race tables over in memory instead of a file */
int bloxy_set_tables(unsigned char *p) { tb_A = p; tb_D = p + (size_t)81 * TBNST; tb_on = 1; return 1; }
int bloxy_tables_size(void) { return 2 * 81 * TBNST; }
