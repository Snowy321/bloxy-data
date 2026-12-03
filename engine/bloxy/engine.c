/*
 * Intransitive engine: alpha-beta search for Intransitive (RPS V6), written from scratch.
 *
 * Rules: 9x9 board, a1 = index 0 ... i9 = index 80 (index = rank*9 + file).
 * Blue (side 0) starts near a1 and wins by putting a piece on i9; Red (side 1) the reverse.
 * Every piece steps one square in any of 8 directions, onto an empty square or onto an
 * enemy piece it beats (rock takes scissors, paper takes rock, scissors takes paper).
 * A side with no move loses; 200 plies without a capture is a draw (a win comes first).
 *
 * The same file builds natively (-DNATIVE: UCI loop, perft, self-play and tuning tools)
 * and as freestanding WebAssembly for the browser page.
 */
#include <stdint.h>
#ifndef TLS
#define TLS
#endif

typedef uint64_t u64; typedef int64_t i64; typedef uint32_t u32; typedef int32_t i32;
typedef uint16_t u16; typedef int16_t i16; typedef uint8_t u8; typedef int8_t i8;

#ifdef NATIVE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#ifdef _WIN32
static double now_ms(void) { struct timespec ts; timespec_get(&ts, TIME_UTC); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
#else
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
#endif
#define EXPORT(name)
#else
#define EXPORT(name) __attribute__((export_name(name)))
#define IMPORT(name) __attribute__((import_module("env"), import_name(name)))
IMPORT("now") double js_now(void);
IMPORT("info") void js_info(int kind);
static double now_ms(void) { return js_now(); }
void *memset(void *d, int c, unsigned long n) { u8 *p = (u8 *)d; while (n--) *p++ = (u8)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) { u8 *p = (u8 *)d; const u8 *q = (const u8 *)s; while (n--) *p++ = *q++; return d; }
void *memmove(void *d, const void *s, unsigned long n) {
  u8 *p = (u8 *)d; const u8 *q = (const u8 *)s;
  if (p < q) { while (n--) *p++ = *q++; } else { p += n; q += n; while (n--) *--p = *--q; }
  return d;
}
#endif

/* ------------------------------------------------------------------ constants */
#define NSQ 81
#define MAXPLY 96
#define MAXMOVES 192
#define QUIET_LIMIT 200
#define MATE 30000
#define MATE_BOUND 29000
#define INF 31000
#define GOAL(c) ((c) == 0 ? 80 : 0)
#define HOME(c) ((c) == 0 ? 0 : 80)

/* piece codes: 0 empty, 1..3 blue R,P,S, 4..6 red R,P,S */
#define PC(c, t) ((c) * 3 + (t) + 1)
static u8 PCOL[7] = {2, 0, 0, 0, 1, 1, 1};
static u8 PTYP[7] = {3, 0, 1, 2, 0, 1, 2};
static const int PREY[3] = {2, 0, 1}; /* R takes S, P takes R, S takes P */
static const int PRED[3] = {1, 2, 0}; /* R is taken by P, P by S, S by R */

/* moves: from | to << 7 | captured << 14 */
#define MOVE(f, t, c) ((u32)(f) | ((u32)(t) << 7) | ((u32)(c) << 14))
#define MFROM(m) ((int)((m) & 127))
#define MTO(m) ((int)(((m) >> 7) & 127))
#define MCAP(m) ((int)(((m) >> 14) & 7))

/* ------------------------------------------------------------------ tables */
static u8 NB[NSQ][8], NNB[NSQ];
static u8 CHEB[NSQ][NSQ];
static u8 GDIST[2][NSQ]; /* distance to the corner this side is heading for */
static u8 HDIST[2][NSQ]; /* distance to this side's own corner */
static u8 CANON[2][NSQ]; /* square seen from this side, folded across its diagonal: 0..44 */
static u8 CANCAP[7][7];
static u64 ZOB[7][NSQ], ZSTM;

static u64 rng_state = 0x9E3779B97F4A7C15ULL;
static u64 rng64(void) {
  u64 z = (rng_state += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}

static int iabs(int x) { return x < 0 ? -x : x; }
static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

/* ------------------------------------------------------------------ position */
static TLS u8 board[NSQ];
static TLS u8 plist[2][16];
static TLS u8 pcnt[2];
static TLS u8 pidx[NSQ];
static TLS u8 ntype[2][3];
static TLS int stm;
static TLS int rule50;
static TLS u64 key;

#ifdef NN
/* the evaluation network's first layer, for Blue's view [0] and Red's view [1], kept up to date as pieces come and go */
#ifndef NN_FILE
#define NN_FILE "nn.h"
#endif
#ifdef NN_RUNTIME
#define NN_HMAX 256
#define NN_L2 16
/* up to two networks at once (the lab plays one against the other); both are kept up to date on every move.
   Each may have its own width (nn_hs), up to NN_HMAX. */
static i16 NN_FWs[2][486][NN_HMAX]; static i32 NN_FBs[2][NN_HMAX];
static float NN_W1s[2][NN_L2][2 * NN_HMAX], NN_B1s[2][NN_L2], NN_W2s[2][NN_L2], NN_B2s[2];
static int nn_resids[2] = {1, 1}, nn_slot = 0, nn_slots = 1, nn_hs[2] = {64, 64};
#define NN_H nn_hs[nn_slot]
#define NN_FW NN_FWs[nn_slot]
#define NN_FB NN_FBs[nn_slot]
#define NN_W1 NN_W1s[nn_slot]
#define NN_B1 NN_B1s[nn_slot]
#define NN_W2 NN_W2s[nn_slot]
#define NN_B2 NN_B2s[nn_slot]
#define nn_resid nn_resids[nn_slot]
#else
#include NN_FILE
#ifdef NN_RESID
static const int nn_resid = 1;
#else
static const int nn_resid = 0;
#endif
#endif
#ifndef NN_SCALE
#define NN_SCALE 160
#endif
static int nn_on = 1;
#ifdef NN_RUNTIME
static i32 nn_accs[2][2][NN_HMAX];
#define nn_acc nn_accs[nn_slot]
static inline void nn_add(int sq, int p, int sgn) {
  for (int k = 0; k < nn_slots; k++) {
    int H = nn_hs[k];
    for (int v = 0; v < 2; v++) {
      const i16 *w = NN_FWs[k][((PCOL[p] != v) * 3 + PTYP[p]) * 81 + (v ? 80 - sq : sq)];
      i32 *a = nn_accs[k][v];
      if (sgn > 0) for (int i = 0; i < H; i++) a[i] += w[i]; else for (int i = 0; i < H; i++) a[i] -= w[i];
    }
  }
}
static void nn_reset(void) { for (int k = 0; k < nn_slots; k++) for (int v = 0; v < 2; v++) for (int i = 0; i < nn_hs[k]; i++) nn_accs[k][v][i] = NN_FBs[k][i]; }
static float NN_W1Ts[2][2 * NN_HMAX][NN_L2];
#define NN_W1T NN_W1Ts[nn_slot]
#else
static TLS i32 nn_acc[2][NN_H];
static inline void nn_add(int sq, int p, int sgn) {
  for (int v = 0; v < 2; v++) {
    const i16 *w = NN_FW[((PCOL[p] != v) * 3 + PTYP[p]) * 81 + (v ? 80 - sq : sq)];
    i32 *a = nn_acc[v];
    if (sgn > 0) for (int i = 0; i < NN_H; i++) a[i] += w[i]; else for (int i = 0; i < NN_H; i++) a[i] -= w[i];
  }
}
static void nn_reset(void) { for (int v = 0; v < 2; v++) for (int i = 0; i < NN_H; i++) nn_acc[v][i] = NN_FB[i]; }
static float NN_W1T[2 * NN_H][NN_L2];
#endif
/* win logit for the side to move, x1000. The second layer runs input by input over all its outputs at once
   (vectorises without reordering any sums) and skips inputs that are zero, about half of them. */
static void nn_init(void) { for (int j = 0; j < NN_L2; j++) for (int i = 0; i < 2 * NN_H; i++) NN_W1T[i][j] = NN_W1[j][i]; }
static int nn_eval(void) {
  float z[NN_L2];
  for (int j = 0; j < NN_L2; j++) z[j] = NN_B1[j];
  for (int k = 0; k < 2; k++) {
    const i32 *a = nn_acc[k ? stm ^ 1 : stm];
    for (int i = 0; i < NN_H; i++) {
      if (a[i] <= 0) continue;
      float x = a[i] >= 256 ? 1.0f : a[i] * (1.0f / 256);
      const float *w = NN_W1T[k * NN_H + i];
      for (int j = 0; j < NN_L2; j++) z[j] += w[j] * x;
    }
  }
  float out = NN_B2;
  for (int j = 0; j < NN_L2; j++) out += NN_W2[j] * (z[j] < 0 ? 0 : z[j] > 1 ? 1 : z[j]);
  return (int)(out * 1000);
}
#define NN_ADD(sq, p, sgn) nn_add(sq, p, sgn)
#else
#define NN_ADD(sq, p, sgn)
#endif
static inline void add_piece(int sq, int p) {
  int c = PCOL[p];
  board[sq] = (u8)p; pidx[sq] = pcnt[c]; plist[c][pcnt[c]++] = (u8)sq; ntype[c][PTYP[p]]++; key ^= ZOB[p][sq];
  NN_ADD(sq, p, 1);
}
static inline void remove_piece(int sq) {
  int p = board[sq], c = PCOL[p], i = pidx[sq];
  int last = plist[c][--pcnt[c]];
  plist[c][i] = (u8)last; pidx[last] = (u8)i;
  board[sq] = 0; ntype[c][PTYP[p]]--; key ^= ZOB[p][sq];
  NN_ADD(sq, p, -1);
}
static inline void move_piece(int from, int to) {
  int p = board[from], c = PCOL[p], i = pidx[from];
  plist[c][i] = (u8)to; pidx[to] = (u8)i;
  board[to] = (u8)p; board[from] = 0; key ^= ZOB[p][from] ^ ZOB[p][to];
  NN_ADD(from, p, -1); NN_ADD(to, p, 1);
}

typedef struct { u64 key; u8 cap; u16 r50; } Undo;
static TLS Undo ust[1024];
static TLS int usp;

static inline void make_move(u32 m) {
  int from = MFROM(m), to = MTO(m), cap = board[to];
  Undo *u = &ust[usp++];
  u->key = key; u->cap = (u8)cap; u->r50 = (u16)rule50;
  if (cap) { remove_piece(to); rule50 = 0; } else rule50++;
  move_piece(from, to);
  stm ^= 1; key ^= ZSTM;
}
static inline void unmake_move(u32 m) {
  int from = MFROM(m), to = MTO(m);
  Undo *u = &ust[--usp];
  stm ^= 1;
  move_piece(to, from);
  if (u->cap) add_piece(to, u->cap);
  rule50 = u->r50; key = u->key;
}
static inline void make_null(void) {
  Undo *u = &ust[usp++];
  u->key = key; u->cap = 0; u->r50 = (u16)rule50;
  stm ^= 1; key ^= ZSTM;
}
static inline void unmake_null(void) {
  Undo *u = &ust[--usp];
  stm ^= 1; rule50 = u->r50; key = u->key;
}

static void clear_board(void) {
  memset(board, 0, sizeof board); memset(pcnt, 0, sizeof pcnt); memset(ntype, 0, sizeof ntype);
  key = 0; stm = 0; rule50 = 0; usp = 0;
#ifdef NN
  nn_reset();
#endif
}
static void compute_key(void) {
  key = 0;
  for (int s = 0; s < NSQ; s++) if (board[s]) key ^= ZOB[board[s]][s];
  if (stm) key ^= ZSTM;
}

static const char *START_SQ[3] = {"b4c3d2", "b5c4d3e2", "c5d4e3"};
static void set_start(void) {
  clear_board();
  for (int t = 0; t < 3; t++) {
    const char *s = START_SQ[t];
    for (; *s; s += 2) {
      int f = s[0] - 'a', r = s[1] - '1';
      add_piece(r * 9 + f, PC(0, t));
      /* Red mirrors Blue across the anti-diagonal: (f, r) -> (8 - r, 8 - f) */
      add_piece((8 - f) * 9 + (8 - r), PC(1, t));
    }
  }
  stm = 0; rule50 = 0; compute_key();
}

static void init_tables(void) {
#ifdef NN
  nn_init();
#endif
  for (int s = 0; s < NSQ; s++) {
    int f = s % 9, r = s / 9; NNB[s] = 0;
    for (int dr = -1; dr <= 1; dr++)
      for (int df = -1; df <= 1; df++) {
        if (!dr && !df) continue;
        int nf = f + df, nr = r + dr;
        if (nf < 0 || nf > 8 || nr < 0 || nr > 8) continue;
        NB[s][NNB[s]++] = (u8)(nr * 9 + nf);
      }
    for (int t = 0; t < NSQ; t++) CHEB[s][t] = (u8)imax(iabs(f - t % 9), iabs(r - t / 9));
  }
  for (int c = 0; c < 2; c++)
    for (int s = 0; s < NSQ; s++) {
      GDIST[c][s] = CHEB[s][GOAL(c)]; HDIST[c][s] = CHEB[s][HOME(c)];
      int rs = c == 0 ? s : 80 - s, f = rs % 9, r = rs / 9, a = imin(f, r), b = imax(f, r);
      CANON[c][s] = (u8)(b * (b + 1) / 2 + a);
    }
  for (int p = 1; p <= 6; p++)
    for (int q = 0; q <= 6; q++)
      CANCAP[p][q] = (u8)(q && PCOL[p] != PCOL[q] && PREY[PTYP[p]] == PTYP[q]);
  for (int p = 0; p < 7; p++) for (int s = 0; s < NSQ; s++) ZOB[p][s] = rng64();
  ZSTM = rng64();
}

/* ------------------------------------------------------------------ move generation */
static int gen_moves(u32 *mv, int caps_only) {
  int n = 0, c = stm;
  for (int i = 0; i < pcnt[c]; i++) {
    int sq = plist[c][i], p = board[sq];
    for (int k = 0; k < NNB[sq]; k++) {
      int to = NB[sq][k], q = board[to];
      if (!q) { if (!caps_only) mv[n++] = MOVE(sq, to, 0); }
      else if (CANCAP[p][q]) mv[n++] = MOVE(sq, to, q);
    }
  }
  return n;
}
static int has_any_move(void) {
  int c = stm;
  for (int i = 0; i < pcnt[c]; i++) {
    int sq = plist[c][i], p = board[sq];
    for (int k = 0; k < NNB[sq]; k++) { int q = board[NB[sq][k]]; if (!q || CANCAP[p][q]) return 1; }
  }
  return 0;
}
/* the square a piece of side c can enter its goal from, or -1 */
static int win_square(int c) {
  int g = GOAL(c), o = board[g];
  if (o && PCOL[o] == c) return -1;
  for (int k = 0; k < NNB[g]; k++) {
    int s = NB[g][k], p = board[s];
    if (p && PCOL[p] == c && (!o || CANCAP[p][o])) return s;
  }
  return -1;
}
/* how many different pieces of side c could enter the goal next move */
static int win_threats(int c) {
  int g = GOAL(c), o = board[g], n = 0;
  if (o && PCOL[o] == c) return 0;
  for (int k = 0; k < NNB[g]; k++) {
    int s = NB[g][k], p = board[s];
    if (p && PCOL[p] == c && (!o || CANCAP[p][o])) n++;
  }
  return n;
}

/* ------------------------------------------------------------------ evaluation
 * The evaluation is a weighted sum of features, all linear in the weights so they can be
 * fitted to game results. Features are counted from Blue's side (Red's mirrored and subtracted);
 * a few depend on whose turn it is and are counted for the side to move.
 */
enum {
  F_MAT = 0,
  F_PST = 1,                       /* 3 types x 45 folded squares */
  F_IMMORTAL = F_PST + 135,        /* pieces the enemy has nothing left to capture */
  F_NOPREY = F_IMMORTAL + 1,       /* pieces with nothing left to capture */
  F_STRAIN = F_NOPREY + 1,         /* match-up pressure: Red's minus Blue's (x10, capped), see strain10 */
  F_MISSING = F_STRAIN + 1,        /* types a side has lost entirely while the enemy still hunts them */
  F_RUN1 = F_MISSING + 1,          /* closest piece's distance to the goal, one-hot 0..8 */
  F_RUN2 = F_RUN1 + 9,             /* second closest */
  F_RUNIMM = F_RUN2 + 9,           /* closest uncapturable piece, one-hot 0..8 */
  F_HOME1 = F_RUNIMM + 9,          /* own pieces next to own corner */
  F_HOME2 = F_HOME1 + 1,           /* own pieces two steps from own corner */
  F_CORNER = F_HOME2 + 1,          /* own piece standing on own corner */
  F_GUARD = F_CORNER + 1,          /* enemy runners within 3 that a nearby own predator covers */
  F_OPENRUN = F_GUARD + 1,         /* enemy runners within 3 with no predator of theirs near */
  F_MOB = F_OPENRUN + 1,           /* free neighbouring squares, summed */
  F_TEMPO = F_MOB + 1,             /* side to move */
  F_STM_HANG1 = F_TEMPO + 1,       /* side to move has a piece attacked */
  F_STM_HANG2 = F_STM_HANG1 + 1,   /* side to move has two or more pieces attacked */
  F_OPP_HANG = F_STM_HANG2 + 1,    /* the other side has pieces attacked (and undefended) */
  F_RACE = F_OPP_HANG + 1,         /* a runner no defender can reach in time, and it wins the race: by distance 1..8 */
  F_PRESS0 = F_RACE + 9,           /* best runner's defender arrives exactly in time */
  F_PRESS1 = F_PRESS0 + 1,         /* ... one move to spare */
  F_PRESS2 = F_PRESS1 + 1,         /* ... two moves to spare */
  F_DOOMED = F_PRESS2 + 1,         /* this side has an unstoppable runner too, but loses the race */
  F_TYPE = F_DOOMED + 1,           /* pieces of each type (R, P, S) */
  F_HUNT = F_TYPE + 3,             /* own pieces of a type x enemy pieces they can take */
  NFEAT = F_HUNT + 3
};

static int W[NFEAT];

#ifdef NATIVE
static TLS int rec_on = 0;
static TLS float rec[NFEAT];
#endif
static TLS int acc;
#ifdef NATIVE
#define ADD(i, v) do { int _v = (v); acc += W[i] * _v; if (rec_on) rec[i] += (float)_v; } while (0)
#else
#define ADD(i, v) do { acc += W[i] * (v); } while (0)
#endif

static int strain10(int c) {
  /* Match-up pressure on side c: sum over its types of (enemy pieces that take that type) / (own pieces of that type).
     This is the reverse of Snowy's strain formula, which divides by the pieces each type takes. Snowy's formula
     predicts real games far better, but as this small term it made the engine clearly weaker against HushHush
     (57% against 79% over the same 80 games), so the engine keeps this one.
     A missing type the enemy can still take counts as a big fixed amount. x10, capped at 60. */
  int e = c ^ 1, s = 0;
  for (int t = 0; t < 3; t++) {
    int hunters = ntype[e][PRED[t]], mine = ntype[c][t];
    if (mine) s += hunters * 10 / mine;
    else if (hunters) s += 30;
  }
  return s > 60 ? 60 : s;
}

/* is the piece on sq (side c) attacked by an enemy predator? */
static inline int attacked(int sq, int c) {
  int pt = PTYP[board[sq]], hunter = PC(c ^ 1, PRED[pt]);
  for (int k = 0; k < NNB[sq]; k++) if (board[NB[sq][k]] == hunter) return 1;
  return 0;
}
/* could side c recapture on sq, if an enemy piece of type t lands there? */
static inline int covered(int sq, int c, int t) {
  int hunter = PC(c, PRED[t]);
  for (int k = 0; k < NNB[sq]; k++) if (board[NB[sq][k]] == hunter) return 1;
  return 0;
}

#ifdef TB
/* Exact corner races (tb.c): up to two attackers against up to two defenders within 4 rings of the
   attackers' goal. tb_A / tb_D hold the attacker moves needed to force entry, attacker or defender to move. */
#define TBN 26
#define TBNST (TBN * TBN * TBN * TBN)
static u8 *tb_A, *tb_D;
#ifdef NATIVE
static int tb_on = 1;
#else
static int tb_on = 0;   /* the page hands the tables over after loading them (tb_ptr, tb_ready) */
static u8 tb_store[2 * 81 * TBNST];
#endif
static int tb_val = 100; /* percent of TBW: what a proven corner race is worth, by attacker moves needed */
static const int TBW[13] = {0, 1600, 1400, 1200, 1000, 850, 700, 600, 500, 420, 350, 300, 250};
/* attacker moves side c needs to win the race at its goal (0: no forced win), or -1 when the tables don't cover it */
static int tb_race(int c) {
  int e = c ^ 1, asq[2] = {25, 25}, at[2] = {0, 0}, ar[2] = {9, 9}, na = 0;
  for (int i = 0; i < pcnt[c]; i++) {
    int sq = plist[c][i], f = sq % 9, r = sq / 9, x = c ? f : 8 - f, y = c ? r : 8 - r;
    if (x > 4 || y > 4) continue;
    int ring = imax(x, y), t = PTYP[board[sq]], j;
    if (na < 2) j = na++; else { j = ar[0] > ar[1] ? 0 : 1; if (ring >= ar[j]) continue; }
    asq[j] = y * 5 + x; at[j] = t; ar[j] = ring;
  }
  if (!na) return 0;
  int rel = 0;
  for (int j = 0; j < na; j++) rel |= 1 << at[j] | 1 << PRED[at[j]];
  int dsq[2] = {25, 25}, dt[2] = {0, 0}, nd = 0, outring = 99;
  for (int i = 0; i < pcnt[e]; i++) {
    int sq = plist[e][i], t = PTYP[board[sq]];
    if (!(rel >> t & 1)) continue;
    int f = sq % 9, r = sq / 9, x = c ? f : 8 - f, y = c ? r : 8 - r;
    if (x > 4 || y > 4) { if (imax(x, y) < outring) outring = imax(x, y); continue; }
    if (nd == 2) return -1;
    dsq[nd] = y * 5 + x; dt[nd] = t; nd++;
  }
  int tab = ((at[0] * 3 + at[1]) * 3 + dt[0]) * 3 + dt[1];
  int idx = ((asq[0] * TBN + asq[1]) * TBN + dsq[0]) * TBN + dsq[1];
  int n = (stm == c ? tb_A : tb_D)[(u32)tab * TBNST + idx];
  if (n && n + 1 >= outring) return -1; /* a defender from further out might still arrive */
  return n;
}
#if defined(NATIVE) && !defined(LAB)
static void tb_load(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) { tb_on = 0; return; }
  size_t sz = (size_t)81 * TBNST;
  tb_A = malloc(sz); tb_D = malloc(sz);
  if (fread(tb_A, 1, sz, f) != sz || fread(tb_D, 1, sz, f) != sz) tb_on = 0;
  fclose(f);
}
#endif
#endif

static int evaluate(void) {
  acc = 0;
#ifdef NN
  if (nn_on && !nn_resid) goto races;
#endif
  for (int c = 0; c < 2; c++) {
    int sign = c == 0 ? 1 : -1, e = c ^ 1;
    int best = 9, second = 9, bestimm = 9, home1 = 0, home2 = 0, mob = 0;
    for (int i = 0; i < pcnt[c]; i++) {
      int sq = plist[c][i], p = board[sq], t = PTYP[p];
      ADD(F_MAT, sign);
      ADD(F_PST + t * 45 + CANON[c][sq], sign);
      int d = GDIST[c][sq];
      if (d < best) { second = best; best = d; } else if (d < second) second = d;
      if (!ntype[e][PRED[t]] && d < bestimm) bestimm = d;
      int hd = HDIST[c][sq];
      if (hd == 1) home1++; else if (hd == 2) home2++;
      for (int k = 0; k < NNB[sq]; k++) if (!board[NB[sq][k]]) mob++;
    }
    ADD(F_RUN1 + (best > 8 ? 8 : best), sign);
    ADD(F_RUN2 + (second > 8 ? 8 : second), sign);
    if (bestimm <= 8) ADD(F_RUNIMM + bestimm, sign);
    ADD(F_HOME1, sign * home1);
    ADD(F_HOME2, sign * home2);
    { int o = board[HOME(c)]; if (o && PCOL[o] == c) ADD(F_CORNER, sign); }
    ADD(F_MOB, sign * mob);
    for (int t = 0; t < 3; t++) {
      ADD(F_TYPE + t, sign * ntype[c][t]);
      ADD(F_HUNT + t, sign * ntype[c][t] * ntype[e][PREY[t]]);
      if (!ntype[e][PRED[t]]) ADD(F_IMMORTAL, sign * ntype[c][t]);
      if (!ntype[e][PREY[t]]) ADD(F_NOPREY, sign * ntype[c][t]);
      if (!ntype[c][t] && ntype[e][PRED[t]]) ADD(F_MISSING, sign);
    }
    /* enemy runners close to our corner: covered by one of our predators, or not */
    int guard = 0, open = 0;
    for (int i = 0; i < pcnt[e]; i++) {
      int sq = plist[e][i];
      if (HDIST[c][sq] <= 3) {
        int t = PTYP[board[sq]], hunter = PC(c, PRED[t]), found = 0;
        for (int j = 0; j < pcnt[c] && !found; j++) {
          int s2 = plist[c][j];
          if (board[s2] == hunter && CHEB[s2][sq] <= 2) found = 1;
        }
        if (found) guard++; else open++;
      }
    }
    ADD(F_GUARD, sign * guard);
    ADD(F_OPENRUN, -sign * open);
  }
  ADD(F_STRAIN, strain10(1) - strain10(0));
#ifdef NN
races:
#endif
  /* races to the corners. A runner of type t can only be stopped by an enemy piece of type t
     (cannot be taken) or of its predator type standing on the corner, or by a predator taking it.
     It is unstoppable when it gets there before any such defender can. */
  {
    int minH[2][3];
    for (int c = 0; c < 2; c++) {
      minH[c][0] = minH[c][1] = minH[c][2] = 99;
      for (int i = 0; i < pcnt[c]; i++) {
        int sq = plist[c][i], t = PTYP[board[sq]], h = HDIST[c][sq];
        if (h < minH[c][t]) minH[c][t] = h;
      }
    }
    int U[2] = {99, 99}, press[2] = {-99, -99}, tbwin[2] = {0, 0};
    for (int c = 0; c < 2; c++) {
      int e = c ^ 1, o = board[GOAL(c)], first = stm == c, inner = -1;
#ifdef TB
      if (tb_on) { int n = tb_race(c); if (n >= 0) { inner = 4; if (n) { U[c] = n; tbwin[c] = 1; } } }
#endif
      for (int i = 0; i < pcnt[c]; i++) {
        int sq = plist[c][i], t = PTYP[board[sq]], d = GDIST[c][sq], tdef;
        if (d <= inner) continue; /* the race tables have this one */
        if (o && PCOL[o] == e && (PTYP[o] == t || PTYP[o] == PRED[t])) tdef = 0;
        else tdef = imin(minH[e][t], minH[e][PRED[t]]);
        int margin = tdef - d + first;
        if (margin > 0) { if (d < U[c]) U[c] = d; }
        else if (margin > press[c]) press[c] = margin;
      }
    }
    if (U[0] < 99 || U[1] < 99) {
      int bluewins = stm == 0 ? U[0] <= U[1] : U[0] < U[1];
      int w = bluewins ? 0 : 1, d = U[w] > 8 ? 8 : U[w];
#ifdef TB
      if (tbwin[w]) acc += (w == 0 ? 1 : -1) * TBW[U[w] > 12 ? 12 : U[w]] * tb_val / 100; else
#endif
      ADD(F_RACE + d, w == 0 ? 1 : -1);
      if (U[w ^ 1] < 99) ADD(F_DOOMED, w == 0 ? 1 : -1);
    }
    for (int c = 0; c < 2; c++) {
      int sign = c == 0 ? 1 : -1;
      if (U[c] < 99) continue;
      if (press[c] == 0) ADD(F_PRESS0, sign);
      else if (press[c] == -1) ADD(F_PRESS1, sign);
      else if (press[c] == -2) ADD(F_PRESS2, sign);
    }
  }
#ifdef NN
  if (nn_on && !nn_resid) {
    int v = nn_eval() * NN_SCALE / 1000 + (stm == 0 ? acc : -acc);
    if (rule50 > 100) v = v * (QUIET_LIMIT - rule50) / 100;
    return v;
  }
#endif
  /* side-to-move features, stored from Blue's side */
  {
    int sgn = stm == 0 ? 1 : -1, us = stm, them = stm ^ 1, hung = 0, opp = 0;
    ADD(F_TEMPO, sgn);
    for (int i = 0; i < pcnt[us]; i++) if (attacked(plist[us][i], us)) hung++;
    if (hung >= 1) ADD(F_STM_HANG1, sgn);
    if (hung >= 2) ADD(F_STM_HANG2, sgn);
    for (int i = 0; i < pcnt[them]; i++) {
      int sq = plist[them][i];
      if (attacked(sq, them) && !covered(sq, them, PRED[PTYP[board[sq]]])) opp++;
    }
    ADD(F_OPP_HANG, sgn * imin(opp, 2));
  }
  int v = stm == 0 ? acc : -acc;
#ifdef NN
  if (nn_on && nn_resid) v += nn_eval() * NN_SCALE / 1000;   /* the network's correction to the hand-made evaluation */
#endif
  /* a long capture-free stretch heads for a draw: fade the score */
  if (rule50 > 100) v = v * (QUIET_LIMIT - rule50) / 100;
  return v;
}

#ifdef HAVE_WEIGHTS
#include "weights.h"
#endif
static void default_weights(void) {
#ifdef HAVE_WEIGHTS
  for (int i = 0; i < NFEAT; i++) W[i] = i < (int)(sizeof(W_TUNED) / sizeof(W_TUNED[0])) ? W_TUNED[i] : 0;
  return;
#endif
  memset(W, 0, sizeof W);
  W[F_MAT] = 100;
  for (int t = 0; t < 3; t++)
    for (int b = 0; b < 9; b++)
      for (int a = 0; a <= b; a++) {
        int idx = b * (b + 1) / 2 + a;
        int dgoal = 8 - a; /* own perspective: (a, b) folded, goal at (8, 8): distance = 8 - min */
        W[F_PST + t * 45 + idx] = (8 - dgoal) * 3;
      }
  int run1[9] = {0, 250, 90, 45, 25, 12, 5, 0, 0};
  for (int d = 0; d < 9; d++) W[F_RUN1 + d] = run1[d];
  int run2[9] = {0, 60, 30, 15, 8, 4, 0, 0, 0};
  for (int d = 0; d < 9; d++) W[F_RUN2 + d] = run2[d];
  int runimm[9] = {0, 300, 200, 140, 100, 70, 50, 35, 25};
  for (int d = 0; d < 9; d++) W[F_RUNIMM + d] = runimm[d];
  W[F_IMMORTAL] = 25; W[F_NOPREY] = -10; W[F_STRAIN] = 3; W[F_MISSING] = -20;
  W[F_HOME1] = 12; W[F_HOME2] = 6; W[F_CORNER] = 10; W[F_GUARD] = 15; W[F_OPENRUN] = 25;
  W[F_MOB] = 1; W[F_TEMPO] = 12; W[F_STM_HANG1] = -10; W[F_STM_HANG2] = -40; W[F_OPP_HANG] = 30;
  int race[9] = {0, 900, 800, 700, 600, 500, 400, 350, 300};
  for (int d = 0; d < 9; d++) W[F_RACE + d] = race[d];
  W[F_PRESS0] = 60; W[F_PRESS1] = 25; W[F_PRESS2] = 10; W[F_DOOMED] = 0;
}

/* ------------------------------------------------------------------ transposition table */
typedef struct { u32 lock; u32 move; i16 score; i16 eval; u8 depth; u8 flag; u8 gen; u8 pad; } TTE;
#ifndef TT_BITS
#define TT_BITS 20
#endif
#define TT_SIZE (1u << TT_BITS)
#ifdef LAB
static TTE TTbuf[2][TT_SIZE];
static TTE *TT = TTbuf[0];
#define TT_BYTES (sizeof(TTE) * TT_SIZE)
#else
static TTE TT[TT_SIZE];
#define TT_BYTES sizeof TT
#endif
static u8 tt_gen;
enum { B_NONE = 0, B_UPPER = 1, B_LOWER = 2, B_EXACT = 3 };

static inline int to_tt(int s, int ply) { return s >= MATE_BOUND ? s + ply : s <= -MATE_BOUND ? s - ply : s; }
static inline int from_tt(int s, int ply) { return s >= MATE_BOUND ? s - ply : s <= -MATE_BOUND ? s + ply : s; }

static void tt_store(int depth, int score, int eval, int flag, u32 move, int ply) {
  TTE *e = &TT[key & (TT_SIZE - 1)];
  u32 lock = (u32)(key >> 32);
  if (e->lock == lock && e->gen == tt_gen && depth < e->depth - 2 && flag != B_EXACT) return;
  if (!move && e->lock == lock) move = e->move;
  e->lock = lock; e->move = move; e->score = (i16)to_tt(score, ply); e->eval = (i16)eval;
  e->depth = (u8)(depth < 0 ? 0 : depth); e->flag = (u8)flag; e->gen = tt_gen;
}

/* ------------------------------------------------------------------ search state */
static u64 nodes;
static int stop_flag;
static double t_start, t_deadline, t_soft;
static u64 node_limit;
static int seldepth;
static u32 killers[MAXPLY][2];
static int hist[2][NSQ][NSQ];
static u32 counter_mv[7][NSQ];
static u32 move_stack[MAXPLY];
static int eval_stack[MAXPLY];
#ifdef CONTHIST
static u8 piece_stack[MAXPLY];               /* piece that made the move at each ply */
static i16 cont_hist[7 * NSQ][7 * NSQ];      /* (previous piece, its square) -> (piece, square) */
static inline int cont_idx(int p, int sq) { return p * NSQ + sq; }
#endif
static u32 pv[MAXPLY][MAXPLY];
static int pvlen[MAXPLY];
static u8 LMR[64][64];

static double ln_approx(double x) {
  /* natural log for x >= 1, no libm needed */
  int k = 0;
  while (x > 2.0) { x *= 0.5; k++; }
  double y = (x - 1) / (x + 1), y2 = y * y, s = 0, term = y;
  for (int i = 1; i < 40; i += 2) { s += term / i; term *= y2; }
  return 2 * s + k * 0.6931471805599453;
}
static void init_lmr(void) {
  for (int d = 0; d < 64; d++)
    for (int m = 0; m < 64; m++) {
#ifdef AGGR
      double r = (d && m) ? 0.8 + ln_approx(d) * ln_approx(m) / 2.0 : 0;
#else
      double r = (d && m) ? 0.6 + ln_approx(d) * ln_approx(m) / 2.4 : 0;
#endif
      LMR[d][m] = (u8)(r < 0 ? 0 : r > 30 ? 30 : r);
    }
}

static inline void check_time(void) {
  if (node_limit && nodes >= node_limit) { stop_flag = 1; return; }
  if (t_deadline > 0 && now_ms() >= t_deadline) stop_flag = 1;
}

/* static exchange on a capture: +1 if we keep the piece we take, 0 if it is an even trade */
static int see_capture(u32 m) {
  int to = MTO(m), from = MFROM(m);
  int side = stm ^ 1, onsq = PTYP[board[from]];
  int gain[24], d = 0;
  u8 used[NSQ]; memset(used, 0, sizeof used); used[from] = 1;
  gain[0] = 1;
  for (;;) {
    int hunter = PC(side, PRED[onsq]), found = -1;
    for (int k = 0; k < NNB[to]; k++) { int s = NB[to][k]; if (!used[s] && board[s] == hunter) { found = s; break; } }
    if (found < 0 || d >= 22) break;
    d++; gain[d] = 1 - gain[d - 1]; used[found] = 1; onsq = PRED[onsq]; side ^= 1;
  }
  while (d > 0) { gain[d - 1] = -imax(-gain[d - 1], gain[d]); d--; }
  return gain[0];
}

/* ------------------------------------------------------------------ quiescence */
#ifdef FORK
/* the fork law: with two or more of your pieces attacked and none of them defended, you can save only one.
   When it is your move and you stop (stand pat), the others are counted as lost. */
static int fork_on = 1, fork_pen = 100;
/* a true fork: one enemy piece next to two or more of our pieces it can take, none of them defended */
static int true_fork(void) {
  int e = stm ^ 1;
  for (int i = 0; i < pcnt[e]; i++) {
    int f = plist[e][i], prey = PC(stm, PREY[PTYP[board[f]]]), n = 0;
    for (int k = 0; k < NNB[f]; k++) { int s = NB[f][k]; if (board[s] == prey && !covered(s, stm, PTYP[board[f]])) n++; }
    if (n >= 2) return 1;
  }
  return 0;
}
static int forked(void) {
  int hang = 0;
  for (int i = 0; i < pcnt[stm]; i++) {
    int sq = plist[stm][i];
    if (attacked(sq, stm) && !covered(sq, stm, PRED[PTYP[board[sq]]])) hang++;
  }
  return hang;
}
#endif
static int qsearch(int alpha, int beta, int ply) {
  nodes++;
  if ((nodes & 2047) == 0) check_time();
  if (stop_flag) return 0;
  if (ply > seldepth) seldepth = ply;
  if (!has_any_move()) return -MATE + ply;
  if (rule50 >= QUIET_LIMIT) return 0;
  if (win_square(stm) >= 0) return MATE - ply - 1;
  if (ply >= MAXPLY - 1) return evaluate();
  int inchk = win_square(stm ^ 1) >= 0;
  u32 mv[MAXMOVES]; int sc[MAXMOVES], n, best;
  if (!inchk) {
    int e = evaluate();
#ifdef FORK
    if (fork_on == 1) { int h = forked(); if (h >= 2) e -= fork_pen * (h - 1); }
    else if (fork_on == 2 && true_fork()) e -= fork_pen;
#endif
    if (e >= beta) return e;
    if (e > alpha) alpha = e;
    best = e;
    n = gen_moves(mv, 1);
    for (int i = 0; i < n; i++) sc[i] = see_capture(mv[i]) * 100 + GDIST[stm ^ 1][MTO(mv[i])] * -1;
  } else {
    best = -MATE + ply;
    n = gen_moves(mv, 0);
    /* answers to a goal threat: captures first, then moves onto our own corner */
    for (int i = 0; i < n; i++) sc[i] = (MCAP(mv[i]) ? 1000 : 0) + (MTO(mv[i]) == HOME(stm) ? 500 : 0) - HDIST[stm][MTO(mv[i])];
  }
  for (int i = 0; i < n; i++) {
    int bi = i;
    for (int j = i + 1; j < n; j++) if (sc[j] > sc[bi]) bi = j;
    u32 m = mv[bi]; mv[bi] = mv[i]; mv[i] = m; int t = sc[bi]; sc[bi] = sc[i]; sc[i] = t;
    make_move(m);
    int s = -qsearch(-beta, -alpha, ply + 1);
    unmake_move(m);
    if (stop_flag) return 0;
    if (s > best) { best = s; if (s > alpha) { alpha = s; if (s >= beta) break; } }
  }
  return best;
}

/* ------------------------------------------------------------------ main search */
static int search(int alpha, int beta, int depth, int ply, int cutnode, int nullok) {
  int pvnode = beta - alpha > 1;
  pvlen[ply] = ply;
  if (!has_any_move()) return -MATE + ply;
  if (rule50 >= QUIET_LIMIT) return 0;
  if (win_square(stm) >= 0) return MATE - ply - 1;
  {
    int a2 = imax(alpha, -MATE + ply), b2 = imin(beta, MATE - ply - 1);
    if (a2 >= b2) return a2;
  }
  int inchk = win_square(stm ^ 1) >= 0;
  if (inchk && ply < MAXPLY / 2) depth++;
  if (depth <= 0) return qsearch(alpha, beta, ply);
  nodes++;
  if ((nodes & 2047) == 0) check_time();
  if (stop_flag) return 0;
  if (ply > seldepth) seldepth = ply;
  if (ply >= MAXPLY - 2) return evaluate();

  TTE *e = &TT[key & (TT_SIZE - 1)];
  u32 lock = (u32)(key >> 32), ttmove = 0;
  int tthit = e->lock == lock, ttscore = 0, ttdepth = -1, ttflag = 0;
  if (tthit) {
    ttmove = e->move; ttscore = from_tt(e->score, ply); ttdepth = e->depth; ttflag = e->flag;
    if (!pvnode && ttdepth >= depth && rule50 < 150 &&
        (ttflag == B_EXACT || (ttflag == B_LOWER && ttscore >= beta) || (ttflag == B_UPPER && ttscore <= alpha)))
      return ttscore;
  }
  int ev = inchk ? -INF : (tthit ? e->eval : evaluate());
  eval_stack[ply] = ev;
  int improving = !inchk && ply >= 2 && ev > eval_stack[ply - 2];

  if (!pvnode && !inchk && iabs(beta) < MATE_BOUND) {
    /* reverse futility: far above beta at low depth */
#ifdef AGGR
    if (depth <= 8 && ev - (60 * depth - (improving ? 30 : 0)) >= beta) return ev;
#else
    if (depth <= 6 && ev - (70 * depth - (improving ? 30 : 0)) >= beta) return ev;
#endif
    /* null move */
    if (nullok && depth >= 3 && ev >= beta && pcnt[stm] >= 3) {
#ifdef AGGR
      int R = 3 + depth / 3 + imin(3, (ev - beta) / 150);
#else
      int R = 3 + depth / 4 + imin(3, (ev - beta) / 150);
#endif
      move_stack[ply] = 0;
#ifdef CONTHIST
      piece_stack[ply] = 0;
#endif
      make_null();
      int s = -search(-beta, -beta + 1, depth - 1 - R, ply + 1, !cutnode, 0);
      unmake_null();
      if (stop_flag) return 0;
      if (s >= beta) return s >= MATE_BOUND ? beta : s;
    }
  }
  if (!ttmove && depth >= 5 && (pvnode || cutnode)) depth--; /* internal iterative reduction */

  u32 mv[MAXMOVES]; int sc[MAXMOVES];
  int n = gen_moves(mv, 0);
  u32 prev = ply > 0 ? move_stack[ply - 1] : 0;
  u32 cm = prev ? counter_mv[board[MTO(prev)]][MTO(prev)] : 0;
#ifdef CONTHIST
  i16 *ch1 = prev ? cont_hist[cont_idx(piece_stack[ply - 1], MTO(prev))] : 0;
  i16 *ch2 = (ply > 1 && move_stack[ply - 2]) ? cont_hist[cont_idx(piece_stack[ply - 2], MTO(move_stack[ply - 2]))] : 0;
#endif
#ifdef THREATS
  /* our pieces with an enemy predator next to them: 2 if we could not take back, 1 if a capture would be a trade */
  u8 hang[NSQ];
  for (int i = 0; i < pcnt[stm]; i++) {
    int sq = plist[stm][i];
    hang[sq] = attacked(sq, stm) ? (covered(sq, stm, PRED[PTYP[board[sq]]]) ? 1 : 2) : 0;
  }
#endif
  for (int i = 0; i < n; i++) {
    u32 m = mv[i];
    if (m == ttmove) sc[i] = 1 << 30;
    else if (MCAP(m)) sc[i] = (1 << 28) + see_capture(m) * (1 << 20) - GDIST[stm ^ 1][MTO(m)] * 4096 + (8 - GDIST[stm][MTO(m)]) * 512;
    else if (m == killers[ply][0]) sc[i] = (1 << 27);
    else if (m == killers[ply][1]) sc[i] = (1 << 27) - 1;
    else if (m == cm) sc[i] = (1 << 26);
    else {
      sc[i] = hist[stm][MFROM(m)][MTO(m)] + (GDIST[stm][MTO(m)] == 1 ? 1 << 25 : 0);
#ifdef CONTHIST
      int ci = cont_idx(board[MFROM(m)], MTO(m));
      sc[i] += (ch1 ? ch1[ci] : 0) + (ch2 ? ch2[ci] : 0);
#endif
#ifdef THREATS
      int from = MFROM(m), to = MTO(m), t = PTYP[board[from]];
      if (hang[from] == 2) sc[i] += 1 << 24;            /* an attacked piece we could not take back steps away */
      else if (hang[from] == 1) sc[i] += 1 << 22;
      if (covered(to, stm ^ 1, t)) sc[i] -= covered(to, stm, PRED[t]) ? 1 << 21 : 1 << 23;  /* steps next to a predator */
#endif
    }
  }
  int best = -INF, bestmove = 0, origalpha = alpha, movecount = 0, quiets_tried = 0;
  u32 quiets[MAXMOVES];
  for (int i = 0; i < n; i++) {
    int bi = i;
    for (int j = i + 1; j < n; j++) if (sc[j] > sc[bi]) bi = j;
    u32 m = mv[bi]; mv[bi] = mv[i]; mv[i] = m; { int t = sc[bi]; sc[bi] = sc[i]; sc[i] = t; }
    int quiet = !MCAP(m);
    movecount++;
    /* shallow pruning of late quiet moves */
    if (!pvnode && !inchk && quiet && best > -MATE_BOUND && movecount > 1) {
#ifdef AGGR
      if (depth <= 5 && movecount > 3 + depth * depth * 2 / (improving ? 1 : 2)) continue;
#else
      if (depth <= 4 && movecount > 4 + depth * depth * 2 / (improving ? 1 : 2)) continue;
#endif
      if (depth <= 3 && ev + 90 + 80 * depth <= alpha && GDIST[stm][MTO(m)] > 2) continue;
    }
    move_stack[ply] = m;
#ifdef CONTHIST
    piece_stack[ply] = board[MFROM(m)];
    int mci = cont_idx(board[MFROM(m)], MTO(m));
    int chs = quiet ? (ch1 ? ch1[mci] : 0) + (ch2 ? ch2[mci] : 0) : 0;
#endif
#ifdef THREATS
    int escape = quiet && hang[MFROM(m)] == 2;
    int danger = quiet && covered(MTO(m), stm ^ 1, PTYP[board[MFROM(m)]]) && !covered(MTO(m), stm, PRED[PTYP[board[MFROM(m)]]]);
#endif
    make_move(m);
    int gives = win_square(stm ^ 1) >= 0; /* we now threaten to enter the goal */
    int s, newdepth = depth - 1;
    if (movecount == 1) s = -search(-beta, -alpha, newdepth, ply + 1, !pvnode && !cutnode, 1);
    else {
      int r = 0;
      if (depth >= 3 && movecount > (pvnode ? 3 : 2) && quiet && !inchk && !gives) {
        r = LMR[imin(depth, 63)][imin(movecount, 63)];
        if (!pvnode) r++;
        if (improving) r--;
        if (cutnode) r++;
#ifdef CONTHIST
        int h = hist[stm ^ 1][MFROM(m)][MTO(m)] + chs;
        r -= h / 8000;
#else
        int h = hist[stm ^ 1][MFROM(m)][MTO(m)];
        r -= h / 6000;
#endif
#ifdef THREATS
        if (escape) r--;
        if (danger) r++;
#endif
        if (r < 0) r = 0;
        if (r > newdepth - 1) r = newdepth - 1;
        if (r < 0) r = 0;
      }
      s = -search(-alpha - 1, -alpha, newdepth - r, ply + 1, 1, 1);
      if (s > alpha && r > 0) s = -search(-alpha - 1, -alpha, newdepth, ply + 1, !cutnode, 1);
      if (s > alpha && s < beta && pvnode) s = -search(-beta, -alpha, newdepth, ply + 1, 0, 1);
    }
    unmake_move(m);
    if (stop_flag) return 0;
    if (s > best) {
      best = s; bestmove = m;
      if (s > alpha) {
        alpha = s;
        if (pvnode) {
          pv[ply][ply] = m;
          for (int j = ply + 1; j < pvlen[ply + 1]; j++) pv[ply][j] = pv[ply + 1][j];
          pvlen[ply] = pvlen[ply + 1] > ply + 1 ? pvlen[ply + 1] : ply + 1;
        }
        if (s >= beta) {
          if (quiet) {
            if (killers[ply][0] != m) { killers[ply][1] = killers[ply][0]; killers[ply][0] = m; }
            if (prev) counter_mv[board[MTO(prev)]][MTO(prev)] = m;
            int bonus = imin(depth * depth * 8, 4000);
            int *h = &hist[stm][MFROM(m)][MTO(m)];
            *h += bonus - *h * bonus / 16384;
#ifdef CONTHIST
            int mc = cont_idx(board[MFROM(m)], MTO(m));
            if (ch1) ch1[mc] += (i16)(bonus - ch1[mc] * bonus / 16384);
            if (ch2) ch2[mc] += (i16)(bonus - ch2[mc] * bonus / 16384);
#endif
            for (int q = 0; q < quiets_tried; q++) {
              int *hq = &hist[stm][MFROM(quiets[q])][MTO(quiets[q])];
              *hq -= bonus + *hq * bonus / 16384;
#ifdef CONTHIST
              int qc = cont_idx(board[MFROM(quiets[q])], MTO(quiets[q]));
              if (ch1) ch1[qc] -= (i16)(bonus + ch1[qc] * bonus / 16384);
              if (ch2) ch2[qc] -= (i16)(bonus + ch2[qc] * bonus / 16384);
#endif
            }
          }
          break;
        }
      }
    }
    if (quiet && quiets_tried < MAXMOVES) quiets[quiets_tried++] = m;
  }
  if (!movecount) return -MATE + ply;
  int flag = best >= beta ? B_LOWER : (best > origalpha ? B_EXACT : B_UPPER);
  tt_store(depth, best, inchk ? 0 : ev, flag, bestmove, ply);
  return best;
}

/* ------------------------------------------------------------------ root, iterative deepening, multi-PV */
typedef struct { u32 move; int score; int prev; int depth; int pvn; u32 pv[MAXPLY]; } RootMove;
static RootMove rmoves[MAXMOVES];
static int nroot;
static int multipv = 1;
static int last_depth;
static int iter_new_best;    /* this iteration: a later root move finished its search and beat the first one */

static void sort_root(int from) {
  for (int i = from + 1; i < nroot; i++) {
    RootMove t = rmoves[i]; int j = i;
    while (j > from && rmoves[j - 1].score < t.score) { rmoves[j] = rmoves[j - 1]; j--; }
    rmoves[j] = t;
  }
}

static int root_search(int alpha, int beta, int depth, int pvi) {
  int best = -INF;
  for (int i = pvi; i < nroot; i++) {
    RootMove *r = &rmoves[i];
    u32 m = r->move;
    int s;
    if (MTO(m) == GOAL(stm)) s = MATE - 1;
    else {
      move_stack[0] = m;
#ifdef CONTHIST
      piece_stack[0] = board[MFROM(m)];
#endif
      make_move(m);
      if (i == pvi) s = -search(-beta, -alpha, depth - 1, 1, 0, 1);
      else {
        s = -search(-alpha - 1, -alpha, depth - 1, 1, 1, 1);
        if (s > alpha && s < beta) s = -search(-beta, -alpha, depth - 1, 1, 0, 1);
      }
      unmake_move(m);
    }
    if (stop_flag) return best;
    if (i > pvi && s > alpha) iter_new_best = 1;
    if (i == pvi || s > alpha) {
      r->score = s; r->depth = depth;
      r->pv[0] = m; r->pvn = 1;
      if (MTO(m) != GOAL(stm)) for (int j = 1; j < pvlen[1]; j++) r->pv[r->pvn++] = pv[1][j];
    } else r->score = -INF;
    if (s > best) best = s;
    if (s > alpha) {
      alpha = s;
      if (s >= beta) return s;
    }
  }
  return best;
}

/* search result, readable by the page */
typedef struct { int score; int depth; int seldepth; int pvn; u32 pv[MAXPLY]; } Line;
static Line lines[16];
static int nlines;
static u32 best_move;

static void collect_lines(void) {
  nlines = imin(multipv, nroot);
  for (int k = 0; k < nlines; k++) {
    lines[k].score = rmoves[k].score; lines[k].depth = rmoves[k].depth; lines[k].seldepth = seldepth;
    lines[k].pvn = rmoves[k].pvn;
    for (int j = 0; j < rmoves[k].pvn; j++) lines[k].pv[j] = rmoves[k].pv[j];
  }
  best_move = nroot ? rmoves[0].move : 0;
}

static void report(int depth);

static int think(double ms, int maxdepth, u64 maxnodes) {
  t_start = now_ms();
  t_deadline = ms > 0 ? t_start + ms : 0;
  t_soft = ms > 0 ? t_start + ms * 0.7 : 0;
  node_limit = maxnodes;
  stop_flag = 0; nodes = 0; seldepth = 0; tt_gen++;
  memset(killers, 0, sizeof killers);
  for (int c = 0; c < 2; c++) for (int a = 0; a < NSQ; a++) for (int b = 0; b < NSQ; b++) hist[c][a][b] /= 4;
  u32 mv[MAXMOVES];
  nroot = 0; nlines = 0; best_move = 0; last_depth = 0;
  if (!has_any_move() || rule50 >= QUIET_LIMIT) return 0;
  int n = gen_moves(mv, 0);
  for (int i = 0; i < n; i++) { rmoves[nroot].move = mv[i]; rmoves[nroot].score = -INF; rmoves[nroot].pvn = 1; rmoves[nroot].pv[0] = mv[i]; rmoves[nroot].depth = 0; nroot++; }
  /* an immediate win needs no search */
  int ws = win_square(stm);
  if (ws >= 0) {
    for (int i = 0; i < nroot; i++) if (MTO(rmoves[i].move) == GOAL(stm)) { RootMove t = rmoves[0]; rmoves[0] = rmoves[i]; rmoves[i] = t; break; }
    rmoves[0].score = MATE - 1; rmoves[0].depth = 1;
    if (multipv <= 1 || nroot == 1) { collect_lines(); report(1); return 1; }
  }
  int prevscore = 0;
  for (int depth = 1; depth <= maxdepth && depth < MAXPLY - 4; depth++) {
    iter_new_best = 0;
    for (int i = 0; i < nroot; i++) rmoves[i].prev = rmoves[i].score;
    int mpv = imin(multipv, nroot);
    for (int pvi = 0; pvi < mpv; pvi++) {
      int delta = 25, alpha = -INF, beta = INF;
      if (depth >= 5 && iabs(rmoves[pvi].prev) < MATE_BOUND) {
        prevscore = rmoves[pvi].prev;
        alpha = imax(prevscore - delta, -INF); beta = imin(prevscore + delta, INF);
      }
      for (;;) {
        int s = root_search(alpha, beta, depth, pvi);
        sort_root(pvi);
        if (stop_flag) break;
        if (s <= alpha) { beta = (alpha + beta) / 2; alpha = imax(s - delta, -INF); }
        else if (s >= beta) { beta = imin(s + delta, INF); }
        else break;
        delta += delta / 2 + 10;
        if (delta > 600) { alpha = -INF; beta = INF; }
      }
      if (stop_flag) break;
      sort_root(0);
    }
    if (stop_flag && depth > 1) {
      /* keep the last finished iteration's order unless the partial one found a better first move */
#ifdef PARTIAL
      if (multipv == 1 && iter_new_best) { collect_lines(); report(depth); }
#endif
      break;
    }
    last_depth = depth;
    collect_lines();
    report(depth);
    if (iabs(rmoves[0].score) >= MATE_BOUND && depth > 4 && MATE - iabs(rmoves[0].score) < depth) break;
    if (t_soft > 0 && now_ms() > t_soft) break;
    if (nroot == 1 && depth >= 4 && ms > 0) break;
  }
  if (!last_depth) { collect_lines(); }
  return last_depth;
}

/* ------------------------------------------------------------------ browser interface */
#ifndef NATIVE
/* shared buffers the page reads and writes */
static u8 io_board[NSQ];
static i32 io_lines[16 * (4 + MAXPLY)];
static i32 io_meta[16];

EXPORT("init") void wasm_init(void) {
  init_tables(); init_lmr(); default_weights();
#if defined(NN) && !defined(NN_RESID)
  memset(W, 0, sizeof W);   /* the network replaces the hand-made features; only the exact races are added */
#endif
  set_start();
}
EXPORT("weights_ptr") int *wasm_weights_ptr(void) { return W; }
EXPORT("nfeat") int wasm_nfeat(void) { return NFEAT; }
EXPORT("board_ptr") u8 *wasm_board_ptr(void) { return io_board; }
EXPORT("lines_ptr") i32 *wasm_lines_ptr(void) { return io_lines; }
EXPORT("meta_ptr") i32 *wasm_meta_ptr(void) { return io_meta; }
EXPORT("clear_hash") void wasm_clear_hash(void) {
  memset(TT, 0, TT_BYTES); memset(hist, 0, sizeof hist); memset(counter_mv, 0, sizeof counter_mv);
#ifdef CONTHIST
  memset(cont_hist, 0, sizeof cont_hist);
#endif
}
EXPORT("set_position") void wasm_set_position(int side, int quiet) {
  clear_board();
  for (int s = 0; s < NSQ; s++) if (io_board[s]) add_piece(s, io_board[s]);
  stm = side; rule50 = quiet; compute_key();
}
static void report(int depth) {
  for (int k = 0; k < nlines; k++) {
    i32 *o = &io_lines[k * (4 + MAXPLY)];
    o[0] = lines[k].score; o[1] = lines[k].depth; o[2] = lines[k].pvn; o[3] = 0;
    for (int j = 0; j < lines[k].pvn; j++) o[4 + j] = (i32)lines[k].pv[j];
  }
  io_meta[0] = nlines; io_meta[1] = depth; io_meta[2] = seldepth;
  io_meta[3] = (i32)(nodes & 0x7fffffff); io_meta[4] = (i32)(now_ms() - t_start);
  js_info(1);
}
EXPORT("think") int wasm_think(double ms, int maxdepth, int mpv) {
  multipv = mpv < 1 ? 1 : mpv > 16 ? 16 : mpv;
  return think(ms, maxdepth <= 0 ? MAXPLY - 5 : maxdepth, 0);
}
EXPORT("evaluate") int wasm_evaluate(void) { return evaluate(); }
#ifdef TB
EXPORT("tb_ptr") u8 *wasm_tb_ptr(void) { return tb_store; }
EXPORT("tb_ready") void wasm_tb_ready(void) { tb_A = tb_store; tb_D = tb_store + (u32)81 * TBNST; tb_on = 1; }
#endif
#endif

/* ------------------------------------------------------------------ native tools */
#ifdef NATIVE
static int quiet_mode = 0;
static void move_str(u32 m, char *out) {
  int f = MFROM(m), t = MTO(m);
  out[0] = 'a' + f % 9; out[1] = '1' + f / 9; out[2] = 'a' + t % 9; out[3] = '1' + t / 9; out[4] = 0;
}
static void report(int depth) {
#ifdef LAB
  (void)depth; return;
#endif
  if (quiet_mode) return;
  for (int k = 0; k < nlines; k++) {
    char buf[8];
    int s = lines[k].score;
    printf("info depth %d seldepth %d multipv %d score ", depth, seldepth, k + 1);
    if (iabs(s) >= MATE_BOUND) printf("mate %d", s > 0 ? (MATE - s + 1) / 2 : -(MATE + s + 1) / 2);
    else printf("cp %d", s);
    double el = now_ms() - t_start;
    printf(" nodes %llu nps %llu time %d pv", (unsigned long long)nodes, (unsigned long long)(el > 0 ? nodes * 1000.0 / el : 0), (int)el);
    for (int j = 0; j < lines[k].pvn; j++) { move_str(lines[k].pv[j], buf); printf(" %s", buf); }
    printf("\n");
  }
  fflush(stdout);
}
static int parse_move(const char *s, u32 *out) {
  if (strlen(s) < 4) return 0;
  int f = (s[0] - 'a') + (s[1] - '1') * 9, t = (s[2] - 'a') + (s[3] - '1') * 9;
  u32 mv[MAXMOVES]; int n = gen_moves(mv, 0);
  for (int i = 0; i < n; i++) if (MFROM(mv[i]) == f && MTO(mv[i]) == t) { *out = mv[i]; return 1; }
  return 0;
}
/* engine FEN (HushHush dialect): ranks 9..1, uppercase Blue, 'w' = Blue to move, then -, -, quiet, fullmove */
static int set_fen(const char *fen) {
  clear_board();
  int r = 8, f = 0;
  const char *p = fen;
  for (; *p && *p != ' '; p++) {
    char ch = *p;
    if (ch == '/') { r--; f = 0; continue; }
    if (ch >= '1' && ch <= '9') { f += ch - '0'; continue; }
    int c = (ch >= 'a') ? 1 : 0, lc = ch | 32, t = lc == 'r' ? 0 : lc == 'p' ? 1 : lc == 's' ? 2 : -1;
    if (t < 0 || r < 0 || f > 8) return 0;
    add_piece(r * 9 + f, PC(c, t)); f++;
  }
  while (*p == ' ') p++;
  stm = (*p == 'b') ? 1 : 0;
  if (*p) p++;
  while (*p == ' ') p++;
  if (*p == '-') p++; while (*p == ' ') p++;
  if (*p == '-') p++; while (*p == ' ') p++;
  rule50 = (*p >= '0' && *p <= '9') ? atoi(p) : 0;
  compute_key();
  return 1;
}
static u64 perft(int d) {
  if (!d) return 1;
  u32 mv[MAXMOVES]; int n = gen_moves(mv, 0); u64 t = 0;
  for (int i = 0; i < n; i++) {
    u32 m = mv[i];
    if (MTO(m) == GOAL(stm)) { t += 1; continue; } /* game ends */
    make_move(m);
    if (pcnt[stm] == 0 || !has_any_move()) t += 1; else t += perft(d - 1);
    unmake_move(m);
  }
  return t;
}
static void load_weights(const char *path) {
  FILE *fp = fopen(path, "r");
  if (!fp) { fprintf(stderr, "no weights file %s\n", path); return; }
  int i = 0, v;
  while (i < NFEAT && fscanf(fp, "%d", &v) == 1) W[i++] = v;
  fclose(fp);
  fprintf(stderr, "loaded %d weights from %s\n", i, path);
}

/* features of the current position, Blue's side, for fitting */
static void features(float *out) {
  memset(rec, 0, sizeof rec); rec_on = 1;
  int r = rule50; rule50 = 0; evaluate(); rule50 = r;
  rec_on = 0;
  for (int i = 0; i < NFEAT; i++) out[i] = rec[i];
}

static void uci_loop(void) {
  char line[65536];
  set_start();
  while (fgets(line, sizeof line, stdin)) {
    char *nl = strchr(line, '\n'); if (nl) *nl = 0;
    if (!strcmp(line, "uci")) { printf("id name Bloxy Cola\nid author Claude\noption name MultiPV type spin default 1 min 1 max 16\nuciok\n"); fflush(stdout); }
    else if (!strcmp(line, "isready")) { printf("readyok\n"); fflush(stdout); }
    else if (!strncmp(line, "ucinewgame", 10)) {
      memset(TT, 0, TT_BYTES); memset(hist, 0, sizeof hist);
#ifdef CONTHIST
      memset(cont_hist, 0, sizeof cont_hist);
#endif
    }
    else if (!strncmp(line, "setoption name MultiPV value ", 29)) { multipv = atoi(line + 29); if (multipv < 1) multipv = 1; if (multipv > 16) multipv = 16; }
    else if (!strncmp(line, "setoption name Weights value ", 29)) load_weights(line + 29);
    else if (!strncmp(line, "position", 8)) {
      char *p = line + 9;
      if (!strncmp(p, "startpos", 8)) { set_start(); p += 8; }
      else if (!strncmp(p, "fen ", 4)) { p += 4; set_fen(p); }
      char *mvs = strstr(line, " moves ");
      if (mvs) {
        mvs += 7;
        char *tok = strtok(mvs, " ");
        while (tok) { u32 m; if (parse_move(tok, &m)) make_move(m); else { fprintf(stderr, "bad move %s\n", tok); break; } tok = strtok(NULL, " "); }
      }
      usp = 0;
    } else if (!strncmp(line, "go", 2)) {
      double mt = 0; int depth = MAXPLY - 5; u64 nl = 0;
      char *q;
      if ((q = strstr(line, "movetime "))) mt = atof(q + 9);
      if ((q = strstr(line, "depth "))) depth = atoi(q + 6);
      if ((q = strstr(line, "nodes "))) nl = strtoull(q + 6, 0, 10);
      think(mt, depth, nl);
      char buf[8]; if (best_move) move_str(best_move, buf); else strcpy(buf, "0000");
      printf("bestmove %s\n", buf); fflush(stdout);
    } else if (!strcmp(line, "eval")) { printf("eval %d\n", evaluate()); fflush(stdout); }
    else if (!strncmp(line, "perft ", 6)) {
      int d = atoi(line + 6); double t0 = now_ms(); u64 c = perft(d);
      printf("perft %d = %llu (%.0f ms)\n", d, (unsigned long long)c, now_ms() - t0); fflush(stdout);
    } else if (!strcmp(line, "quit")) break;
  }
}

/* ------------------------------------------------------------------ self-play for fitting the evaluation
 * Plays games from varied openings at a fixed node budget, writing one line per sampled position:
 * result (from Blue's side: 1, 0.5, 0), side to move, ply, quiet count, then the feature vector.
 */
static char openings[20000][64];
static int nopen;
static void load_openings(const char *path, int plies) {
  FILE *f = fopen(path, "r"); char line[4096]; nopen = 0;
  if (!f) return;
  while (fgets(line, sizeof line, f) && nopen < 20000) {
    int k = 0; char *p = line; int n = 0;
    while (*p && n < plies) {
      while (*p == ' ') p++;
      if (strlen(p) < 4 || p[0] < 'a' || p[0] > 'i') break;
      memcpy(&openings[nopen][k], p, 4); k += 4; p += 4; n++;
    }
    if (n == plies) { openings[nopen][k] = 0; nopen++; }
  }
  fclose(f);
  fprintf(stderr, "openings: %d\n", nopen);
}
static void selfplay(int games, u64 nodes_per_move, int random_plies, unsigned seed, const char *out) {
  FILE *fp = fopen(out, "a");
  const char *op = getenv("OPENINGS");
  if (op) load_openings(op, random_plies);
  rng_state ^= (u64)seed * 0x2545F4914F6CDD1DULL;
  quiet_mode = 1; multipv = 1;
  static float fbuf[512][NFEAT]; static int fstm[512], fply[512], fr50[512];
  for (int g = 0; g < games; g++) {
    set_start();
    memset(TT, 0, TT_BYTES); memset(hist, 0, sizeof hist);
#ifdef CONTHIST
    memset(cont_hist, 0, sizeof cont_hist);
#endif
    int ply = 0, nsamp = 0; double result = -1;
    if (nopen) {
      const char *o = openings[rng64() % nopen];
      for (int k = 0; o[k]; k += 4) { char mvs[5]; memcpy(mvs, o + k, 4); mvs[4] = 0; u32 m; if (!parse_move(mvs, &m)) break; make_move(m); ply++; }
    }
    for (;;) {
      if (!has_any_move()) { result = stm == 0 ? 0 : 1; break; }
      if (rule50 >= QUIET_LIMIT) { result = 0.5; break; }
      if (ply >= 400) { result = 0.5; break; }
      u32 mv[MAXMOVES]; int n = gen_moves(mv, 0);
      u32 m;
      if (!nopen && ply < random_plies) {
        /* opening variety: a random move that is not an outright blunder of a piece */
        m = mv[rng64() % n];
      } else {
        think(0, MAXPLY - 5, nodes_per_move);
        m = best_move;
        if (!m) m = mv[0];
        /* sample quiet positions: not in check, no capture available that wins material */
        if (ply >= 8 && nsamp < 512 && win_square(stm ^ 1) < 0 && win_square(stm) < 0 && !MCAP(m) && (rng64() % 3 == 0)) {
          features(fbuf[nsamp]); fstm[nsamp] = stm; fply[nsamp] = ply; fr50[nsamp] = rule50; nsamp++;
        }
      }
      int winner = -1;
      if (MTO(m) == GOAL(stm)) winner = stm;
      make_move(m); ply++;
      if (winner >= 0) { result = winner == 0 ? 1 : 0; break; }
      if (pcnt[stm] == 0) { result = stm == 0 ? 0 : 1; break; }
    }
    for (int i = 0; i < nsamp; i++) {
      fprintf(fp, "%.1f %d %d %d", result, fstm[i], fply[i], fr50[i]);
      for (int k = 0; k < NFEAT; k++) { if (fbuf[i][k] != 0) fprintf(fp, " %d:%g", k, fbuf[i][k]); }
      fprintf(fp, "\n");
    }
    fflush(fp);
    fprintf(stderr, "game %d result %.1f plies %d samples %d\n", g, result, ply, nsamp);
  }
  fclose(fp);
}

/* features for positions given as lines "result fen" on stdin (engine FEN) */
static void dump_features(void) {
  char line[4096];
  float f[NFEAT];
  while (fgets(line, sizeof line, stdin)) {
    char *sp = strchr(line, ' '); if (!sp) continue;
    *sp = 0;
    double res = atof(line);
    if (!set_fen(sp + 1)) continue;
    features(f);
    printf("%.2f %d", res, stm);
    for (int k = 0; k < NFEAT; k++) if (f[k] != 0) printf(" %d:%g", k, f[k]);
    printf("\n");
  }
}

#ifndef LAB
int main(int argc, char **argv) {
  init_tables(); init_lmr(); default_weights();
  const char *wfile = getenv("WEIGHTS");
  if (wfile) load_weights(wfile);
#ifdef NN
  if (getenv("NONN")) nn_on = 0;
#ifndef NN_RESID
  else memset(W, 0, sizeof W);
#endif
#endif
#ifdef TB
  { const char *tf = getenv("TBFILE"); tb_load(tf ? tf : "data/tb.bin"); if (getenv("NOTB")) tb_on = 0; if (getenv("TBVAL")) tb_val = atoi(getenv("TBVAL")); }
#endif
  if (argc > 1 && !strcmp(argv[1], "selfplay")) {
    int games = argc > 2 ? atoi(argv[2]) : 10;
    u64 nn = argc > 3 ? strtoull(argv[3], 0, 10) : 20000;
    int rp = argc > 4 ? atoi(argv[4]) : 6;
    unsigned seed = argc > 5 ? (unsigned)atoi(argv[5]) : 1;
    const char *out = argc > 6 ? argv[6] : "selfplay.txt";
    selfplay(games, nn, rp, seed, out);
    return 0;
  }
  if (argc > 1 && !strcmp(argv[1], "features")) { dump_features(); return 0; }
  if (argc > 1 && !strcmp(argv[1], "nfeat")) { printf("%d\n", NFEAT); return 0; }
  if (argc > 1 && !strcmp(argv[1], "weights")) { for (int i = 0; i < NFEAT; i++) printf("%d\n", W[i]); return 0; }
  uci_loop();
  return 0;
}
#endif
#endif
