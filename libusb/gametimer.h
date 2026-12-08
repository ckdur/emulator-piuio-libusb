/*
 * gametimer: the song timer of the gate-timed games (Zero, NX1, Exceed ..),
 * found at run time, for the press sequence (seqplay.h).
 *
 * NX2 .. Phoenix judge by a stage clock in a struct the shim finds by its
 * values (stepclock.h).  The older games have no such struct (no 41.67 ms
 * Delay, LIVETEST 2026-12-05 static pass), and the song-load gate alone times
 * them badly: the game starts the song a different time after the release from
 * stage to stage, and its clock does not run with CLOCK_MONOTONIC in QEMU
 * (Zero 16-36 % PERFECT on the gate).  So the shim looks for the timer itself:
 *
 *   after the gate's release (the stage loads), every GT_ROUND_MS: snapshot the
 *   game's writable memory (the executable's mappings, .bss, [heap], anonymous
 *   ones below 0x20000000; stepclock.c's set), and compare with the snapshot
 *   before.  A candidate is a 4-aligned word of the wanted kind (int32 ms,
 *   float ms, int32 us) that ran like a clock, (b - a) / dt within
 *   GT_RATE_TOL of 1 ms per ms, whose implied zero (now - value) lies in
 *   [release - GT_ZERO_EARLY_MS, release + GT_ZERO_MAX_MS] (a timer the stage
 *   started, not an uptime counter).  It is confirmed by a second interval
 *   (rate within GT_CONFIRM_TOL over both); of the confirmed ones the earliest
 *   zero wins (copies of the same timer tie).  Nothing found by release +
 *   GT_SEARCH_MS: the gate stays the time source (seqplay.h).
 *
 * Measured in the VM (LIVETEST 2026-12-05): Zero int32 ms (two copies), from
 * ~release + 2.6 s, ~5 % faster than CLOCK_MONOTONIC; an int32 us counter from
 * ~release + 4.5 s, ~6 % slower; NX1 a float ms in a heap object from
 * ~release + 3.2 s, frozen at the stage's end.
 *
 * Lock (gt_feed), as stepclock's: the first reading of the found timer that
 * RUNS (moved within GT_RUN_MS) locks; locked, song = timer (ms) - the timer
 * lead of `sq go` (seqplay.h).  The timer back at 0 or jumping back ends the
 * stage, and so does one that stood still for GT_STALL_MS (NX1's freezes at
 * the stage's end; a short stall only holds the song time).  Every stage is searched afresh
 * (NX1's timer is in a heap object made per stage), but the address found last
 * (the hint, kept in GT_HINT_FILE per executable) is watched every
 * GT_HINT_POLL_MS meanwhile: Exceed's timer stays at one address, and the full
 * search finds it only ~1 s after it starts, too late for a chart whose first
 * note comes ~1.4 s in (Exceed: the gate pressed it, 2 misses); the hint locks
 * ~0.2 s after the start.
 *
 * The logic is pure (tests/test_seqplay.c); gt_begin / gt_poll do the reads
 * (/proc/self/mem, a stale address never faults) and the scan thread.
 */
#ifndef GAMETIMER_H
#define GAMETIMER_H

#include <stdint.h>
#include <stddef.h>

#define GT_ROUND_MS 300        /* snapshot interval of the search */
#define GT_SEARCH_MS 9000      /* search from the release until this long after it */
#define GT_ZERO_EARLY_MS 500   /* a timer's implied zero may lie this much before the release */
#define GT_ZERO_MAX_MS 6000    /* ... and at most this long after it */
#define GT_RATE_TOL 0.15       /* one interval: |ms per ms - 1| (frame steps of 16.7 ms in 300, 5 % drift) */
#define GT_CONFIRM_TOL 0.10    /* over two intervals */
#define GT_MAX_CAND 64
#define GT_RUN_MS 150          /* the timer counts as running when it moved this recently */
#define GT_EXTRAP_MS 50        /* it moves once a frame: extrapolate at most this far */
#define GT_STALL_MS 3000       /* locked, a timer that stood still this long: the stage is over (NX1's freezes) */
#define GT_MAX_BYTES (160u << 20)   /* memory compared per round at most */
#define GT_HINT_POLL_MS 20     /* the last found address (the hint) is read this often while the search waits */
#define GT_HINT_GAP_MS 100     /* ... and must run like the timer over two spans this long */
#define GT_HINT_FILE "/tmp/.gametimer.hint"   /* the hint across launches: "<executable>:<size>:<mtime> <addr> <kind>" */

/* kinds (`sq go`'s timer letter) */
enum { GT_NONE = 0, GT_I32_MS = 'i', GT_F32_MS = 'f', GT_I32_US = 'u' };
enum { GT_R_NONE = 0, GT_R_SONG = 1, GT_R_END = 2 };

struct gt_cand {
  uintptr_t addr;
  int kind;
  double v0, v1;          /* values (ms) at the two reads */
  int64_t t0, t1;         /* CLOCK_MONOTONIC ms of the reads */
  int sig;                /* 1: the word has the frame-clock signature (gt_sig_ok): delta, copy, clock */
};

struct gametimer {
  int kind;               /* wanted kind (GT_NONE: no search) */
  int64_t release_ms;     /* the gate's release of this stage (0: none) */
  /* found (published by the scan thread) */
  uintptr_t addr;         /* 0: not (yet) found */
  int akind;              /* its kind */
  int64_t zero_ms;        /* its implied zero when found */
  int ncand;              /* candidates seen in the last search (status) */
  /* lock */
  int armed, locked;
  int have_last;
  double last_v;          /* ms */
  int64_t last_change_ms;
  double lock_max;
  uint32_t moves;         /* timer moves since the lock (frames) */
  uint32_t moves_1s;      /* moves in the last second (a frame timer: <= ~70) */
  uint32_t jump_log;      /* clock-jump lines printed since the search began (diagnostic, max 8) */
  int64_t rate_t;
  uint32_t rate_n;
  int locks, ends, searches, found;
};

/* value (ms) of a word of kind k; 0 if not finite */
double gt_value(int kind, const uint8_t* p, int* ok);
/* one interval: every word that ran like a timer of kind (GT_NONE: int32 ms and float ms), from a (read at ta)
 * to b (read at tb), with its implied zero in the window -> out[n..max), returns the new n */
int gt_scan_pair(const uint8_t* a, const uint8_t* b, size_t len, uintptr_t addr, int64_t ta, int64_t tb,
                 int64_t release_ms, int kind, struct gt_cand* out, int n, int max);
/* The signature of the Exceed / Exceed Mini / Exceed 2 judge clock (SHEET_exceed_mini.md 1, 0x80568b4 .. 0x80568c8 in the mini): once a frame the
 * game stores `cur` at CPlay+0x3c888, then `prev := cur` at +0x3c884 and `delta := cur - old prev` at +0x3c880, so three int32 in a row read
 * {delta, cur, cur} with delta the last frame's step (1 .. GT_SIG_MAX_DELTA ms).  w points at the clock word (the third), `before` = how many bytes
 * of its own region precede it (a snapshot's edge).  One snapshot is enough to tell it from any other counter, so a lock needs no confirming interval. */
#define GT_SIG_MAX_DELTA 100
int gt_sig_ok(const uint8_t* w, size_t before);

/* a candidate read again (v2 at t2): still a timer over both intervals? */
int gt_confirm(const struct gt_cand* c, double v2, int64_t t2);
/* the winner of the confirmed ones: the earliest implied zero (-1: none) */
int gt_pick(const struct gt_cand* c, const int* ok, int n);

void gt_reset(struct gametimer* g);         /* new stage: nothing found, not locked (the hint stays) */
void gt_arm(struct gametimer* g, int kind); /* `sq go` with a timer kind */
void gt_disarm(struct gametimer* g);
/* one reading of the found timer (valid: read), v in ms -> GT_R_SONG (*ms = timer now, extrapolated), GT_R_END, GT_R_NONE */
int gt_feed(struct gametimer* g, int64_t now_ms, int valid, double v, int64_t* ms);

/* the shim side: the gate released at release_ms: search (a thread) unless this release is searched already */
void gt_begin(struct gametimer* g, int64_t release_ms, int64_t now_ms);
int gt_poll(struct gametimer* g, int64_t now_ms, int64_t* ms);
/* status for `sq ?`: " tm <kind> <addr hex> <locked> <ms> <candidates> <zero - release> <moves per s>" */
void gt_status(const struct gametimer* g, char* out, int outlen);

#endif
