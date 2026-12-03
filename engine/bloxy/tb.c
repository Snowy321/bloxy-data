/* Corner race tables: up to two attackers against up to two defenders, all within 4 rings of the
   attackers' goal corner, solved exactly. Either side may also "pass" (play elsewhere on the board).
   A[t][s]: attacker to move, D[t][s]: defender to move; value = attacker moves needed to force a win
   (1..MAXD), or 0 if it can't within MAXD. Local coordinates: the goal corner is (0,0), square = y*5+x,
   25 = absent. Table t = ((ta1*3+ta2)*3+td1)*3+td2 with types R=0 P=1 S=2.
   usage: tb OUTFILE */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8;
#define R 5
#define NS 25
#define N 26
#define NST (N * N * N * N)
#define MAXD 12
static const int PREY[3] = {2, 0, 1};
static int nb[NS][8], nnb[NS];

static u8 *A, *D;

static int idx(int a1, int a2, int d1, int d2) { return ((a1 * N + a2) * N + d1) * N + d2; }

static void solve(int t, u8 *At, u8 *Dt) {
  int ta[2] = {t / 27, t / 9 % 3}, td[2] = {t / 3 % 3, t % 3};
  memset(At, 0, NST); memset(Dt, 0, NST);
  /* valid: no two present pieces share a square, and no attacker sits on the goal */
  for (int lvl = 1; lvl <= MAXD; lvl++) {
   for (int pass = 0; pass < 2; pass++)
    for (int s = 0; s < NST; s++) {
      int p[4] = {s / (N * N * N), s / (N * N) % N, s / N % N, s % N};
      if (p[0] == 0 || p[1] == 0) continue;
      int bad = 0;
      for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) if (p[i] < NS && p[i] == p[j]) bad = 1;
      if (bad) continue;
      if (p[0] == NS && p[1] == NS) continue; /* no attackers: never wins */
      /* attacker to move */
      if (pass == 0 && !At[s]) {
        int best = 0;
        for (int k = 0; k < 2 && best != 1; k++) {
          int sq = p[k]; if (sq >= NS) continue;
          for (int m = 0; m < nnb[sq]; m++) {
            int to = nb[sq][m], q[4] = {p[0], p[1], p[2], p[3]};
            if (to == q[k ^ 1]) continue;
            int cap = -1;
            for (int j = 2; j < 4; j++) if (q[j] == to) cap = j;
            if (cap >= 0 && PREY[ta[k]] != td[cap - 2]) continue;
            if (to == 0) { best = 1; break; }
            q[k] = to; if (cap >= 0) q[cap] = NS;
            int v = Dt[idx(q[0], q[1], q[2], q[3])];
            if (v && (!best || v + 1 < best)) best = v + 1;
          }
        }
        { int v = Dt[s]; if (v && (!best || v + 1 < best)) best = v + 1; } /* pass */
        if (best) At[s] = (u8)lvl;
      }
      /* defender to move: every reply (and passing) must still lose */
      if (pass == 1 && !Dt[s]) {
        int worst = At[s];
        for (int k = 2; k < 4 && worst; k++) {
          int sq = p[k]; if (sq >= NS) continue;
          for (int m = 0; m < nnb[sq] && worst; m++) {
            int to = nb[sq][m], q[4] = {p[0], p[1], p[2], p[3]};
            if (to == q[k ^ 1]) continue;
            int cap = -1;
            for (int j = 0; j < 2; j++) if (q[j] == to) cap = j;
            if (cap >= 0 && PREY[td[k - 2]] != ta[cap]) continue;
            q[k] = to; if (cap >= 0) q[cap] = NS;
            if (q[0] == NS && q[1] == NS) { worst = 0; break; }
            int v = At[idx(q[0], q[1], q[2], q[3])];
            if (!v) worst = 0; else if (v > worst) worst = v;
          }
        }
        if (worst) Dt[s] = (u8)worst;
      }
    }
  }
}

static void tb_init_nb(void) {
  for (int s = 0; s < NS; s++) {
    int x = s % R, y = s / R; nnb[s] = 0;
    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
      if (!dx && !dy) continue;
      int nx = x + dx, ny = y + dy;
      if (nx < 0 || ny < 0 || nx >= R || ny >= R) continue;
      nb[s][nnb[s]++] = ny * R + nx;
    }
  }
}
#ifndef TB_LIB
int main(int argc, char **argv) {
  tb_init_nb();
  A = malloc((size_t)81 * NST); D = malloc((size_t)81 * NST);
  #pragma omp parallel for schedule(dynamic)
  for (int t = 0; t < 81; t++) solve(t, A + (size_t)t * NST, D + (size_t)t * NST);
  FILE *f = fopen(argv[1], "wb");
  fwrite(A, 1, (size_t)81 * NST, f); fwrite(D, 1, (size_t)81 * NST, f); fclose(f);
  long won = 0; for (size_t i = 0; i < (size_t)81 * NST; i++) won += A[i] != 0;
  printf("states %d per table, attacker-to-move wins %ld\n", NST, won);
  return 0;
}
#endif
#ifdef TB_LIB
/* solve every table into a (81 x NST attacker to move) and d (defender to move) */
void tb_build(unsigned char *a, unsigned char *d) {
  tb_init_nb();
  for (int t = 0; t < 81; t++) solve(t, a + (size_t)t * NST, d + (size_t)t * NST);
}
#endif
