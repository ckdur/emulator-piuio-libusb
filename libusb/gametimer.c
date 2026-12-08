/* gametimer.c: see gametimer.h */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "gametimer.h"

#include <fcntl.h>
#include <math.h>   /* isfinite only: no libm */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- pure logic ----------------------------------------------------------------- */

double gt_value(int kind, const uint8_t* p, int* ok) {
  int32_t i;
  float f;
  *ok = 1;
  switch(kind) {
  case GT_I32_MS: memcpy(&i, p, 4); return (double)i;
  case GT_I32_US: memcpy(&i, p, 4); return (double)i / 1000.0;
  case GT_F32_MS:
    memcpy(&f, p, 4);
    if(isfinite(f)) return (double)f;
    break;
  }
  *ok = 0;
  return 0;
}

static int rate_ok(double dv, double dt, double tol) {
  if(dt < 50) return 0;
  double r = dv / dt;
  return r > 1.0 - tol && r < 1.0 + tol;
}

int gt_sig_ok(const uint8_t* w, size_t before) {
  int32_t d, p, c;
  if(before < 8) return 0;
  memcpy(&d, w - 8, 4); memcpy(&p, w - 4, 4); memcpy(&c, w, 4);
  return c > 0 && p == c && d >= 1 && d <= GT_SIG_MAX_DELTA;
}

int gt_scan_pair(const uint8_t* a, const uint8_t* b, size_t len, uintptr_t addr, int64_t ta, int64_t tb,
                 int64_t release, int kind, struct gt_cand* out, int n, int max) {
  static const int any[] = {GT_I32_MS, GT_F32_MS};
  const int* kinds = kind == GT_NONE ? any : &kind;
  int nk = kind == GT_NONE ? 2 : 1;
  double dt = (double)(tb - ta);
  if(dt < 50) return n;
  for(size_t j = 0; j + 4 <= len && n < max; j += 4) {
    if(memcmp(a + j, b + j, 4) == 0) continue;
    if((addr + j) & 3) continue;
    for(int q = 0; q < nk; q++) {
      int k = kinds[q], oa, ob;
      double va = gt_value(k, a + j, &oa), vb = gt_value(k, b + j, &ob);
      if(!oa || !ob || va < 0 || vb <= 0 || vb > 3600000.0) continue;
      if(!rate_ok(vb - va, dt, GT_RATE_TOL)) continue;
      double zero = (double)tb - vb;
      if(zero < (double)(release - GT_ZERO_EARLY_MS) || zero > (double)(release + GT_ZERO_MAX_MS)) continue;
      out[n].addr = addr + j; out[n].kind = k; out[n].v0 = va; out[n].v1 = vb; out[n].t0 = ta; out[n].t1 = tb;
      out[n].sig = k == GT_I32_MS && gt_sig_ok(b + j, j);
      n++;
      break;
    }
  }
  return n;
}

int gt_confirm(const struct gt_cand* c, double v2, int64_t t2) {
  return rate_ok(v2 - c->v1, (double)(t2 - c->t1), GT_RATE_TOL) &&
         rate_ok(v2 - c->v0, (double)(t2 - c->t0), GT_CONFIRM_TOL);
}

int gt_pick(const struct gt_cand* c, const int* ok, int n) {
  int best = -1;
  for(int i = 0; i < n; i++) {
    if(!ok[i]) continue;
    if(best < 0 || (double)c[i].t1 - c[i].v1 < (double)c[best].t1 - c[best].v1) best = i;
  }
  return best;
}

void gt_reset(struct gametimer* g) {
  g->addr = 0; g->akind = 0; g->zero_ms = 0; g->ncand = 0;
  g->locked = 0; g->have_last = 0; g->lock_max = 0; g->moves = 0;
  g->moves_1s = 0; g->rate_t = 0; g->rate_n = 0; g->jump_log = 0;
}

void gt_arm(struct gametimer* g, int kind) {
  g->kind = kind;
  g->armed = kind != GT_NONE;
  g->locked = 0;
  g->have_last = 0;
}

int gt_feed(struct gametimer* g, int64_t now, int valid, double v, int64_t* ms) {
  if(!valid) {
    g->have_last = 0;
    if(g->locked) { g->locked = 0; g->armed = 0; g->ends++; return GT_R_END; }
    return GT_R_NONE;
  }
  if(!g->have_last) { g->have_last = 1; g->last_v = v; g->last_change_ms = now - GT_RUN_MS; }
  else if(v != g->last_v) {
    /* diagnostics (IMPER cold first stage): a locked clock that jumped between two reads = the game stalled (a frame
     * longer than the judge window cannot be pressed in time); at most 8 lines per lock, stderr only */
    if(g->locked && g->moves > 60 && (v - g->last_v > 80.0 || v < g->last_v) && g->jump_log < 8) {
      g->jump_log++;
      fprintf(stderr, "seqplay: timer jump %+.0f ms (%.0f -> %.0f) after %lld ms without a change\n", v - g->last_v,
              g->last_v, v, (long long)(now - g->last_change_ms));
    }
    g->last_v = v; g->last_change_ms = now; g->moves++; g->rate_n++;
  }
  if(g->rate_t == 0 || now - g->rate_t >= 1000) { g->moves_1s = g->rate_n; g->rate_n = 0; g->rate_t = now; }
  if(v <= 0.5) {
    if(g->locked) { g->locked = 0; g->armed = 0; g->ends++; return GT_R_END; }
    return GT_R_NONE;
  }
  if(g->locked && now - g->last_change_ms >= GT_STALL_MS) { g->locked = 0; g->armed = 0; g->ends++; return GT_R_END; }
  if(g->locked && v < g->lock_max - 1000.0) { g->locked = 0; g->armed = 0; g->ends++; return GT_R_END; }
  if(!g->locked) {
    if(!g->armed || now - g->last_change_ms >= GT_RUN_MS) return GT_R_NONE;
    g->locked = 1; g->armed = 0; g->lock_max = v; g->locks++;
  }
  if(v > g->lock_max) g->lock_max = v;
  int64_t ext = now - g->last_change_ms;
  if(ext < 0) ext = 0;
  if(ext > GT_EXTRAP_MS) ext = GT_EXTRAP_MS;
  *ms = (int64_t)v + ext;
  return GT_R_SONG;
}

void gt_status(const struct gametimer* g, char* out, int outlen) {
  snprintf(out, outlen, " tm %c %#lx %d %.0f %d %lld %u", g->kind ? (char)g->kind : '-', (unsigned long)g->addr, g->locked,
           g->have_last ? g->last_v : -1.0, g->ncand,
           g->addr && g->release_ms ? (long long)(g->zero_ms - g->release_ms) : 0LL, (unsigned)g->moves_1s);
}

/* ---- the shim side: the search thread --------------------------------------------- */

struct gt_job { int gen, kind; int64_t release; };

static int gt_memfd = -1;
static int gen_now = 0;                 /* atomic: the search that may publish */
static int res_ready = 0;               /* atomic */
static int res_gen;
static uintptr_t res_addr;
static int res_kind, res_ncand;
static int64_t res_zero;

static int64_t gt_mono(void) {
  struct timespec tv;
  clock_gettime(CLOCK_MONOTONIC, &tv);
  return (int64_t)tv.tv_sec * 1000 + tv.tv_nsec / 1000000;
}

static int gt_rd(uintptr_t addr, void* buf, size_t n) {
  if(gt_memfd < 0) gt_memfd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
  if(gt_memfd < 0) return 0;
  return pread64(gt_memfd, buf, n, (off64_t)addr) == (ssize_t)n;
}

/* the hint: the address found last time (this process, or an earlier run of the same executable through
 * GT_HINT_FILE).  Exceed's timer sits at the same address stage after stage and launch after launch, and a full
 * search finds it only ~1 s after it starts (two rounds), so a chart whose first note comes early was pressed by
 * the gate; the hint is watched every GT_HINT_POLL_MS while the search waits, and locks ~0.2 s after it starts */
static uintptr_t hint_addr;
static int hint_kind, hint_loaded;

/* the executable's key: its path, size and mtime (every packaged game runs as /tmp/sec/piu) */
static void gt_exe(char* exe, size_t n) {
  char p[400];
  struct stat st;
  ssize_t el = readlink("/proc/self/exe", p, sizeof(p) - 1);
  p[el > 0 ? el : 0] = 0;
  exe[0] = 0;
  if(p[0] && stat("/proc/self/exe", &st) == 0)
    snprintf(exe, n, "%s:%lld:%lld", p, (long long)st.st_size, (long long)st.st_mtime);
}

static void hint_load(void) {
  if(hint_loaded) return;
  hint_loaded = 1;
  char exe[512], line[700], path[600];
  unsigned long a = 0;
  char k = 0;
  gt_exe(exe, sizeof(exe));
  FILE* f = fopen(GT_HINT_FILE, "r");
  if(!f || !exe[0]) { if(f) fclose(f); return; }
  while(fgets(line, sizeof(line), f))
    if(sscanf(line, "%599s %lx %c", path, &a, &k) == 3 && strcmp(path, exe) == 0 &&
       (k == GT_I32_MS || k == GT_F32_MS || k == GT_I32_US)) { hint_addr = a; hint_kind = k; }
  fclose(f);
}

static void hint_save(uintptr_t addr, int kind) {
  char exe[512];
  hint_addr = addr; hint_kind = kind; hint_loaded = 1;
  gt_exe(exe, sizeof(exe));
  if(!exe[0]) return;
  FILE* f = fopen(GT_HINT_FILE, "w");   /* one game runs at a time: its line only */
  if(!f) return;
  fprintf(f, "%s %#lx %c\n", exe, (unsigned long)addr, (char)kind);
  fclose(f);
}

/* watch the hint until t (or the search ends): 1 = it runs as this stage's timer (*c filled) */
static int hint_wait(int64_t until, const struct gt_job* job, struct gt_cand* c) {
  int st = 0;                            /* 0 nothing, 1 first read, 2 a running pair (c) */
  double v0 = 0;
  int64_t t0 = 0;
  for(;;) {
    int64_t now = gt_mono();
    if(now >= until) return 0;
    if(hint_addr && (job->kind == GT_NONE || job->kind == hint_kind)) {
      uint8_t w[4];
      int ok = 0;
      double v = gt_rd(hint_addr, w, 4) ? gt_value(hint_kind, w, &ok) : 0;
      if(!ok) st = 0;
      else if(st == 0) { v0 = v; t0 = now; st = 1; }
      else if(st == 1 && now - t0 >= GT_HINT_GAP_MS) {
        uint8_t a[4], b[4];
        memcpy(b, w, 4);
        if(hint_kind == GT_F32_MS) { float f = (float)v0; memcpy(a, &f, 4); }
        else { int32_t i = (int32_t)(hint_kind == GT_I32_US ? v0 * 1000.0 : v0); memcpy(a, &i, 4); }
        if(gt_scan_pair(a, b, 4, hint_addr, t0, now, job->release, hint_kind, c, 0, 1) == 1) st = 2;
        else { v0 = v; t0 = now; }
      } else if(st == 2 && now - c->t1 >= GT_HINT_GAP_MS) {
        if(gt_confirm(c, v, now)) return 1;
        v0 = v; t0 = now; st = 1;
      }
    }
    int64_t d = until - now;
    usleep((useconds_t)((d < GT_HINT_POLL_MS ? d : GT_HINT_POLL_MS) * 1000));
    if(__atomic_load_n(&gen_now, __ATOMIC_ACQUIRE) != job->gen) return 0;
  }
}

#define GT_MAX_REG 256
#define GT_CHUNK (1u << 20)
struct gt_reg { uintptr_t lo, hi; };

/* the game's writable memory, as stepclock.c's scan */
static int gt_regions(struct gt_reg* r, int max) {
  char exe[512] = "";
  ssize_t el = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  exe[el > 0 ? el : 0] = 0;
  FILE* f = fopen("/proc/self/maps", "r");
  if(!f) return 0;
  char line[1024];
  uintptr_t prev_hi = 0;
  int prev_ours = 0, n = 0;
  size_t total = 0;
  while(fgets(line, sizeof(line), f) && n < max) {
    unsigned long lo, hi;
    char perm[8] = "", path[600] = "";
    if(sscanf(line, "%lx-%lx %7s %*s %*s %*s %599[^\n]", &lo, &hi, perm, path) < 3) continue;
    char* p = path;
    while(*p == ' ') p++;
    int is_exe = exe[0] && strcmp(p, exe) == 0;
    int anon = *p == 0;
    int ours = is_exe || strcmp(p, "[heap]") == 0 || (anon && prev_ours && lo == prev_hi) ||
               (anon && sizeof(void*) == 4 && hi <= 0x20000000ul);
    prev_ours = is_exe || (anon && prev_ours && lo == prev_hi);
    prev_hi = hi;
    if(!ours || perm[0] != 'r' || perm[1] != 'w') continue;
    if(total + (hi - lo) > GT_MAX_BYTES) continue;
    total += hi - lo;
    r[n].lo = lo; r[n].hi = hi; n++;
  }
  fclose(f);
  return n;
}

static void* gt_thread(void* arg) {
  struct gt_job job = *(struct gt_job*)arg;
  free(arg);
  struct gt_reg reg[GT_MAX_REG];
  int nreg = 0;
  size_t total = 0, nch = 0;
  uint8_t *snap = NULL, *buf = malloc(GT_CHUNK);
  int64_t* tch = NULL;
  struct gt_cand cand[GT_MAX_CAND];
  int okc[GT_MAX_CAND];
  uintptr_t addr = 0;
  int kind = 0, seen = 0;
  int64_t zero = 0, round_at = 0;
  int have = 0;                       /* snap holds a full snapshot of reg[] */
  while(buf && __atomic_load_n(&gen_now, __ATOMIC_ACQUIRE) == job.gen && gt_mono() < job.release + GT_SEARCH_MS) {
    if(hint_wait(round_at + GT_ROUND_MS, &job, &cand[0])) {
      addr = cand[0].addr; kind = cand[0].kind; zero = cand[0].t1 - (int64_t)cand[0].v1; seen = 1;
      fprintf(stderr, "seqplay: game timer at %#lx (%c) from the hint, zero release%+lld ms\n", (unsigned long)addr,
              (char)kind, (long long)(zero - job.release));
      break;
    }
    round_at = gt_mono();
    struct gt_reg r2[GT_MAX_REG];
    int n2 = gt_regions(r2, GT_MAX_REG);
    if(!have || n2 != nreg || memcmp(r2, reg, sizeof(reg[0]) * (size_t)n2) != 0) {   /* (new) layout: snapshot */
      memcpy(reg, r2, sizeof(reg[0]) * (size_t)n2);
      nreg = n2;
      total = 0;
      for(int i = 0; i < nreg; i++) total += reg[i].hi - reg[i].lo;
      free(snap); free(tch);
      nch = total / GT_CHUNK + (size_t)nreg + 1;
      snap = malloc(total);
      tch = calloc(nch, sizeof(int64_t));
      have = 0;
      if(!snap || !tch) break;
    }
    int nc = 0;
    size_t off = 0, ci = 0;
    for(int i = 0; i < nreg; i++) {
      for(uintptr_t a = reg[i].lo; a < reg[i].hi; a += GT_CHUNK, ci++) {
        size_t len = reg[i].hi - a < GT_CHUNK ? reg[i].hi - a : GT_CHUNK;
        int64_t t = gt_mono();
        if(!gt_rd(a, buf, len)) memset(buf, 0, len);
        if(have) nc = gt_scan_pair(snap + off, buf, len, a, tch[ci], t, job.release, job.kind, cand, nc, GT_MAX_CAND);
        memcpy(snap + off, buf, len);
        tch[ci] = t;
        off += len;
      }
    }
    have = 1;
    if(nc == 0) continue;
    seen = nc;
    {                                             /* the Exceed frame-clock signature: one interval is proof enough, no confirming wait */
      int nsig = 0;
      for(int i = 0; i < nc; i++) { okc[i] = cand[i].sig; nsig += okc[i]; }
      int bs = nsig ? gt_pick(cand, okc, nc) : -1;
      if(bs >= 0) {
        addr = cand[bs].addr; kind = cand[bs].kind; zero = cand[bs].t1 - (int64_t)cand[bs].v1;
        fprintf(stderr, "seqplay: game timer at %#lx (%c) by its signature, zero release%+lld ms, %d of %d candidates\n",
                (unsigned long)addr, (char)kind, (long long)(zero - job.release), nsig, nc);
        break;
      }
    }
    {                                             /* confirm over a second interval (the hint may win meanwhile) */
      struct gt_cand hc;
      if(hint_wait(gt_mono() + GT_ROUND_MS, &job, &hc)) {
        addr = hc.addr; kind = hc.kind; zero = hc.t1 - (int64_t)hc.v1; seen = nc;
        fprintf(stderr, "seqplay: game timer at %#lx (%c) from the hint, zero release%+lld ms\n", (unsigned long)addr,
                (char)kind, (long long)(zero - job.release));
        break;
      }
    }
    for(int i = 0; i < nc; i++) {
      uint8_t w[4];
      int ok = 0;
      int64_t t = gt_mono();
      double v = gt_rd(cand[i].addr, w, 4) ? gt_value(cand[i].kind, w, &ok) : 0;
      okc[i] = ok && gt_confirm(&cand[i], v, t);
    }
    int b = gt_pick(cand, okc, nc);
    if(b >= 0) {
      addr = cand[b].addr; kind = cand[b].kind; zero = cand[b].t1 - (int64_t)cand[b].v1;
      int nok = 0;
      for(int i = 0; i < nc; i++) nok += okc[i];
      fprintf(stderr, "seqplay: game timer at %#lx (%c), zero release%+lld ms, %d of %d candidates\n",
              (unsigned long)addr, (char)kind, (long long)(zero - job.release), nok, nc);
      for(int i = 0; i < nc && i < 8; i++)
        if(okc[i]) fprintf(stderr, "seqplay:   candidate %#lx (%c) %.0f ms, zero release%+lld\n", (unsigned long)cand[i].addr,
                           (char)cand[i].kind, cand[i].v1, (long long)(cand[i].t1 - (int64_t)cand[i].v1 - job.release));
      break;
    }
    have = 0;                                     /* the confirm wait: snapshot afresh */
  }
  free(snap); free(tch); free(buf);
  if(!addr) fprintf(stderr, "seqplay: no game timer found (%d candidates)\n", seen);
  else if(__atomic_load_n(&gen_now, __ATOMIC_ACQUIRE) == job.gen && (addr != hint_addr || kind != hint_kind))
    hint_save(addr, kind);
  if(__atomic_load_n(&gen_now, __ATOMIC_ACQUIRE) == job.gen) {
    res_gen = job.gen; res_addr = addr; res_kind = kind; res_zero = zero; res_ncand = seen;
    __atomic_store_n(&res_ready, 1, __ATOMIC_RELEASE);
  }
  return NULL;
}

void gt_disarm(struct gametimer* g) {
  if(!g->armed && !g->locked && !g->release_ms) return;
  g->armed = 0;
  g->locked = 0;
  g->release_ms = 0;
  __atomic_add_fetch(&gen_now, 1, __ATOMIC_ACQ_REL);   /* a running search stops */
}

void gt_begin(struct gametimer* g, int64_t release, int64_t now) {
  if(g->kind == GT_NONE || release == g->release_ms || now - release > GT_SEARCH_MS) return;
  hint_load();
  gt_reset(g);
  g->release_ms = release;
  g->searches++;
  struct gt_job* j = malloc(sizeof(*j));
  if(!j) return;
  j->gen = __atomic_add_fetch(&gen_now, 1, __ATOMIC_ACQ_REL);
  j->kind = g->kind;
  j->release = release;
  pthread_t th;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  if(pthread_create(&th, &at, gt_thread, j) != 0) free(j);
  pthread_attr_destroy(&at);
}

int gt_poll(struct gametimer* g, int64_t now, int64_t* ms) {
  if(__atomic_load_n(&res_ready, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&res_ready, 0, __ATOMIC_RELAXED);
    if(res_gen == __atomic_load_n(&gen_now, __ATOMIC_ACQUIRE)) {
      g->addr = res_addr; g->akind = res_kind; g->zero_ms = res_zero; g->ncand = res_ncand;
      if(g->addr) g->found++;
    }
  }
  if(!g->addr) return GT_R_NONE;
  uint8_t w[4];
  int ok = 0;
  double v = gt_rd(g->addr, w, 4) ? gt_value(g->akind, w, &ok) : 0;
  return gt_feed(g, now, ok, v, ms);
}
