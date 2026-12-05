/*
 * stepclock: the press sequence (seqplay.h) anchored INSIDE the game.
 *
 * The shim runs in the game's process, so it can read the game's own step
 * clock: the judge struct of the NX2 .. Phoenix engine (CStep, piu-3d-autoplay
 * docs/JUDGE.md "Step clock") holds the judge windows as floats (+8 Perfect,
 * +0xc Interval, +0x10 Delay = 41.67 ms in every game, +0x14 Miss =
 * -(Delay + MaxJudge), +0x18 MaxJudge = Perfect + 3 Interval, +0x1c regions =
 * 4) and, a little further, the stage's clock in ms (a float: +0x68 from
 * Fiesta to Phoenix, +0x64 NXA, +0x60 NX2).  The clock is 0 between stages and
 * runs from 0 when a stage starts; the game judges a press by it.  So instead
 * of a CLOCK_MONOTONIC anchor estimated by the web server (the start of the
 * music seen from outside: +-65 ms from stage to stage in QEMU, outliers of
 * 300-700 ms, and +42 ms jumps of the game's clock inside a song), the shim
 * presses when the step clock reaches the event's time + lead:
 *
 *   song_ms = step_ms + (ms since the step clock last moved, at most
 *             SC_EXTRAP_MS) - lead_ms
 *
 * lead_ms = c + the aim inside the PERFECT window, c being the step time of a
 * note minus its time in the sequence (~100 ms: the 3D page's charts carry
 * jspump's -100 ms; JUDGE.md).  Sent by the web server per game (`sq s`).
 *
 * The struct is found by its values (sc_scan_buf over the game's writable
 * memory, in a thread of its own the first time a sequence asks for it), and
 * re-checked every SC_CHECK_MS.  The clock's offset is the per-game hint, else
 * found as the float that runs with real time (sc_detect).
 *
 * Lock (sc_feed): a sequence is loaded (armed) and the step clock runs, and
 * it is a NEW stage (a 0 was seen since the sequence came, or the clock is
 * still below SC_FRESH_MS when first seen running), or it agrees with the
 * web server's anchor within SC_AGREE_MS (the sequence came late).  Locked,
 * the step clock is the only time source; a step clock back at 0 (or jumping
 * back) ends the stage: the sequence is dropped.  No struct, no lock: the
 * server's anchor (`sq a`) as before (MK3 / MK5 ports, Exceed .. NX1).
 *
 * The logic is pure (tests/test_seqplay.c); sc_poll() does the reads
 * (/proc/self/mem, so a stale address never faults).
 */
#ifndef STEPCLOCK_H
#define STEPCLOCK_H

#include <stdint.h>
#include <stddef.h>

#define SC_MAX_BASES 4
#define SC_SNAP 40          /* floats read at a struct for the offset search (+0 .. +0x9c) */
#define SC_FRESH_MS 2000    /* a clock first seen running below this is a new stage */
#define SC_AGREE_MS 1500    /* ... or within this of the server's anchor */
#define SC_EXTRAP_MS 50     /* the clock moves once a frame: extrapolate at most this far */
#define SC_RUN_MS 150       /* the clock counts as running when it moved this recently */
#define SC_CHECK_MS 250     /* the struct's values checked again this often */
#define SC_RESCAN_MS 5000   /* a scan that found nothing is repeated after this */
#define SC_DETECT_MS 200    /* the offset search compares two reads this far apart */
#define SC_HOST_NONE INT64_MIN

enum { SC_NONE = 0, SC_SONG = 1, SC_END = 2 };

struct stepclock {
  int enabled;              /* `sq s <lead>`: anchor in the game when possible */
  int32_t lead_ms;
  int off_hint;             /* byte offset of the clock from `sq s` (0 = find it) */
  /* the judge structs found (written by the scan thread, then published) */
  uintptr_t base[SC_MAX_BASES];
  int nbase;
  int off;                  /* the clock's byte offset in use (0 = unknown) */
  /* offset search */
  float snap[SC_MAX_BASES][SC_SNAP];
  int64_t snap_ms;
  int snap_ok;
  int64_t check_ms;         /* last check of the structs' values */
  /* stage lock */
  int armed;                /* a sequence is loaded and not locked yet */
  int zero_seen;            /* the clock read 0 since the sequence came */
  int locked;
  int have_last;
  float last_s;             /* the clock at the last read */
  int64_t last_change_ms;   /* when it last changed (CLOCK_MONOTONIC ms) */
  float lock_max;           /* the highest clock since the lock */
  /* counters for `sq ?` */
  int locks, ends;
};

/* the judge struct's signature at p (needs 0x20 bytes) */
int sc_match(const uint8_t* p);
/* every match in buf (memory at addr) -> out[n..max), returns the new n (no duplicates) */
int sc_scan_buf(const uint8_t* buf, size_t len, uintptr_t addr, uintptr_t* out, int n, int max);
/* the byte offset of the float that ran like real time between two reads dt_ms apart, or 0.
 * hint first, then 0x68 / 0x64 / 0x60, then the lowest from +0x40 */
int sc_detect(const float* a, const float* b, double dt_ms, int hint);
void sc_reset(struct stepclock* c);         /* everything (a new game: rescan) */
void sc_arm(struct stepclock* c);           /* a sequence came */
void sc_disarm(struct stepclock* c);        /* the sequence was cleared */
/* one clock reading.  valid: s was read from a checked struct.  host_song: the server
 * anchor's song time now (SC_HOST_NONE without one).  -> SC_SONG (*song set), SC_END, SC_NONE */
int sc_feed(struct stepclock* c, int64_t now_ms, int valid, float s, int64_t host_song, int64_t* song);
/* `sq s <lead_ms> [offset]` / `sq s -` (off) */
void sc_command(struct stepclock* c, const char* args);

/* the shim side: read the game's memory and feed the logic; armed: a sequence is loaded */
int sc_poll(struct stepclock* c, int64_t now_ms, int loaded, int64_t host_song, int64_t* song);
/* status for `sq ?`: " sc <enabled> <locked> <off> <nbase> <clock ms> <lead>" */
void sc_status(const struct stepclock* c, char* out, int outlen);

#endif
