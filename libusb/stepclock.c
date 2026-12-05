/* stepclock.c: see stepclock.h */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "stepclock.h"

#include <fcntl.h>
#include <math.h>   /* isfinite only: no libm */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- pure logic ----------------------------------------------------------------- */

static float fab(float x) { return x < 0 ? -x : x; }
static float f32(const uint8_t* p) { float f; memcpy(&f, p, 4); return f; }
static int32_t i32(const uint8_t* p) { int32_t v; memcpy(&v, p, 4); return v; }

int sc_match(const uint8_t* p) {
  float P = f32(p + 8), I = f32(p + 0xc), D = f32(p + 0x10), M = f32(p + 0x14), X = f32(p + 0x18);
  if(i32(p + 0x1c) != 4) return 0;
  if(!(fab(D - 41.6667f) < 0.01f)) return 0;            /* Delay 2.5 frames in every game */
  /* not NX1: its timing block (nx1 0x8070ff7, P .. MaxJudge, no regions) is a global of its own with no clock
     near it (VM 2026-12-05: nothing within -0x40 .. +0x400 moves while a stage plays); taking it found a
     struct with no clock, so the gate never started either */
  if(!(I > 5 && I < 100) || !(P >= 0 && P < 200)) return 0;
  if(!(fab(X - (P + 3 * I)) < 0.01f) || !(fab(M + D + X) < 0.01f)) return 0;
  return 1;
}

int sc_scan_buf(const uint8_t* buf, size_t len, uintptr_t addr, uintptr_t* out, int n, int max) {
  if(len < 0x20) return n;
  /* the Delay float (0x4226AAAB, or ...AA) at +0x10 of a 4-aligned struct */
  for(size_t j = 0x10; j + 0x10 <= len && n < max; j += 4) {
    if(buf[j + 3] != 0x42 || buf[j + 2] != 0x26 || buf[j + 1] != 0xAA) continue;
    size_t i = j - 0x10;
    if(((addr + i) & 3) || !sc_match(buf + i)) continue;
    int dup = 0;
    for(int k = 0; k < n; k++) if(out[k] == addr + i) dup = 1;
    if(!dup) out[n++] = addr + i;
  }
  return n;
}

static int runs(const float* a, const float* b, int k, double dt_ms) {
  float d = b[k] - a[k];
  return isfinite(a[k]) && isfinite(b[k]) && a[k] >= 0 && (d > dt_ms ? d - dt_ms : dt_ms - d) < 40.0 + dt_ms * 0.1;
}

int sc_detect(const float* a, const float* b, double dt_ms, int hint) {
  static const int pref[] = {0x68, 0x64, 0x60};
  if(dt_ms < 50) return 0;
  if(hint >= 0x40 && hint < SC_SNAP * 4 && !(hint & 3) && runs(a, b, hint / 4, dt_ms)) return hint;
  for(int i = 0; i < 3; i++) if(runs(a, b, pref[i] / 4, dt_ms)) return pref[i];
  for(int k = 0x40 / 4; k < SC_SNAP; k++) if(runs(a, b, k, dt_ms)) return k * 4;
  return 0;
}

void sc_reset(struct stepclock* c) {
  c->armed = 0; c->locked = 0; c->have_last = 0; c->lock_max = 0;
}

void sc_arm(struct stepclock* c) {
  c->armed = 1;
  c->locked = 0;
  c->have_last = 0;
}

void sc_disarm(struct stepclock* c) {
  c->armed = 0;
  c->locked = 0;
}

int sc_noclock(const struct stepclock* c) {
  /* a struct that once matched but never locked and is gone now (NX1's results screen) does not make a clock game:
     the next stage would never start (LIVETEST 2026-12-06); a clock that locked once does */
  return c->scans > 0 && c->locks == 0 && (!c->ever_found || c->nbase == 0);
}

int sc_feed(struct stepclock* c, int64_t now, int valid, float s, int64_t* step) {
  if(!valid || !isfinite(s)) {
    c->have_last = 0;
    if(c->locked) { c->locked = 0; c->armed = 0; c->ends++; return SC_END; }   /* the struct went away */
    return SC_NONE;
  }
  if(!c->have_last) { c->have_last = 1; c->last_s = s; c->last_change_ms = now - SC_RUN_MS; }
  else if(s != c->last_s) { c->last_s = s; c->last_change_ms = now; c->frames++; }
  if(s <= 0.5f) {                   /* between stages */
    if(c->locked) { c->locked = 0; c->armed = 0; c->ends++; return SC_END; }
    return SC_NONE;
  }
  if(c->locked && s < c->lock_max - 1000.0f) {   /* jumped back: another stage */
    c->locked = 0; c->armed = 0; c->ends++;
    return SC_END;
  }
  if(!c->locked) {                  /* go came: the first running clock is this song's, whatever its value */
    if(!c->armed || now - c->last_change_ms >= SC_RUN_MS) return SC_NONE;
    c->locked = 1; c->armed = 0; c->lock_max = s; c->locks++;
  }
  if(s > c->lock_max) c->lock_max = s;
  int64_t ext = now - c->last_change_ms;
  if(ext < 0) ext = 0;
  if(ext > SC_EXTRAP_MS) ext = SC_EXTRAP_MS;
  *step = (int64_t)s + ext;
  return SC_SONG;
}

void sc_status(const struct stepclock* c, char* out, int outlen) {
  snprintf(out, outlen, " sc %d %#x %d %.0f", c->nbase, (unsigned)c->off, c->locked,
           c->have_last ? (double)c->last_s : -1.0);
}

/* ---- the shim side: the game's own memory ------------------------------------------- */

static int memfd = -1;
static int64_t scan_at = 0;
static int scanning = 0;                       /* atomic */
static int found_ready = 0;                    /* atomic: found[] holds a new result */
static uintptr_t found[SC_MAX_BASES];
static int nfound;

static int rd(uintptr_t addr, void* buf, size_t n) {
  if(memfd < 0) memfd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
  if(memfd < 0) return 0;
  return pread64(memfd, buf, n, (off64_t)addr) == (ssize_t)n;
}

/* the game's writable memory: its executable's own mappings, the anonymous ones right after them
 * (.bss), [heap], and (32-bit) any anonymous mapping below 0x20000000 (H's stepclock.py) */
static void* scan_thread(void* arg) {
  (void)arg;
  char exe[512] = "";
  ssize_t el = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  exe[el > 0 ? el : 0] = 0;
  uintptr_t out[SC_MAX_BASES];
  int n = 0;
  FILE* f = fopen("/proc/self/maps", "r");
  const size_t CH = 1 << 20;
  uint8_t* buf = malloc(CH + 0x40);
  if(f && buf) {
    char line[1024];
    uintptr_t prev_hi = 0;
    int prev_ours = 0;
    while(fgets(line, sizeof(line), f) && n < SC_MAX_BASES) {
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
      for(uintptr_t a = lo; a < hi && n < SC_MAX_BASES; a += CH) {
        size_t len = hi - a < CH + 0x40 ? hi - a : CH + 0x40;
        if(!rd(a, buf, len)) break;
        n = sc_scan_buf(buf, len, a, out, n, SC_MAX_BASES);
      }
    }
  }
  if(f) fclose(f);
  free(buf);
  memcpy(found, out, sizeof(out));
  nfound = n;
  __atomic_store_n(&found_ready, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&scanning, 0, __ATOMIC_RELEASE);
  return NULL;
}

static void start_scan(int64_t now) {
  if(__atomic_load_n(&scanning, __ATOMIC_ACQUIRE)) return;
  scan_at = now;
  __atomic_store_n(&scanning, 1, __ATOMIC_RELEASE);
  pthread_t th;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  if(pthread_create(&th, &at, scan_thread, NULL) != 0) __atomic_store_n(&scanning, 0, __ATOMIC_RELEASE);
  pthread_attr_destroy(&at);
}

int sc_poll(struct stepclock* c, int64_t now, int want, int64_t* song) {
  if(__atomic_load_n(&found_ready, __ATOMIC_ACQUIRE)) {
    __atomic_store_n(&found_ready, 0, __ATOMIC_RELAXED);
    float bv[SC_MAX_BASES] = {0};
    int64_t bc[SC_MAX_BASES] = {0};
    for(int k = 0; k < nfound; k++)           /* a struct seen before keeps its clock history */
      for(int j = 0; j < c->nbase; j++)
        if(found[k] == c->base[j]) { bv[k] = c->bval[j]; bc[k] = c->bchg[j]; }
    memcpy(c->base, found, sizeof(found));
    memcpy(c->bval, bv, sizeof(bv));
    memcpy(c->bchg, bc, sizeof(bc));
    c->nbase = nfound;
    c->off = c->off_hint;
    c->snap_ok = 0;
    c->check_ms = now;
    c->scans++;
    if(c->nbase) c->ever_found = 1;
    if(c->nbase) fprintf(stderr, "seqplay: the game's judge struct at %#lx (%d found), clock +%#x\n",
                         (unsigned long)c->base[0], c->nbase, c->off);
  }
  if(!want && !c->locked) return SC_NONE;
  if(c->nbase == 0) {
    if(scan_at == 0 || now - scan_at >= (c->armed ? SC_RESCAN_ARMED_MS : SC_RESCAN_MS)) start_scan(now);
    return SC_NONE;
  }
  if(now - c->check_ms >= SC_CHECK_MS) {
    c->check_ms = now;
    int m = 0;
    for(int k = 0; k < c->nbase; k++) {
      uint8_t b[0x20];
      if(rd(c->base[k], b, sizeof(b)) && sc_match(b)) {
        c->bval[m] = c->bval[k]; c->bchg[m] = c->bchg[k];
        c->base[m++] = c->base[k];
      }
    }
    if(m == 0) { c->nbase = 0; scan_at = 0; return sc_feed(c, now, 0, 0, song); }
    c->nbase = m;
  }
  if(!c->off) {                               /* which float is the clock: the one that runs */
    if(now - c->snap_ms >= SC_DETECT_MS) {
      float cur[SC_MAX_BASES][SC_SNAP];
      int ok = 1;
      for(int k = 0; k < c->nbase; k++) if(!rd(c->base[k], cur[k], sizeof(cur[k]))) ok = 0;
      if(ok && c->snap_ok)
        for(int k = 0; k < c->nbase && !c->off; k++) c->off = sc_detect(c->snap[k], cur[k], (double)(now - c->snap_ms), c->off_hint);
      memcpy(c->snap, cur, sizeof(cur));
      c->snap_ok = ok;
      c->snap_ms = now;
      if(c->off) { c->off_hint = c->off; fprintf(stderr, "seqplay: the game's step clock at +%#x\n", c->off); }
    }
    if(!c->off) return SC_NONE;
  }
  /* the players' clocks: the highest of the ones that run; none runs: the one nearest the last reading
     (a clock that paused a moment, not an old stage's struct standing at its last value) */
  float best = 0, best_run = 0;
  int ok = 0, run = 0;
  for(int k = 0; k < c->nbase; k++) {
    float s;
    if(!rd(c->base[k] + c->off, &s, 4) || !isfinite(s)) continue;
    if(c->bchg[k] == 0 || s != c->bval[k]) { c->bchg[k] = c->bchg[k] == 0 ? now - SC_RUN_MS : now; c->bval[k] = s; }
    if(!ok || (c->have_last ? fabsf(s - c->last_s) < fabsf(best - c->last_s) : s > best)) best = s;
    ok = 1;
    if(now - c->bchg[k] < SC_RUN_MS && (!run || s > best_run)) { best_run = s; run = 1; }
  }
  if(c->armed && !c->locked && !run && now - scan_at >= SC_RESCAN_IDLE_MS) start_scan(now);
  return sc_feed(c, now, ok, run ? best_run : best, song);
}
