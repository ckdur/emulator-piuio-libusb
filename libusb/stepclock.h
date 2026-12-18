/*
 * stepclock: the press sequence (seqplay.h) timed INSIDE the game.
 *
 * The shim runs in the game's process, so it can read the game's own step
 * clock: the judge struct of the NX2 .. Phoenix engine (CStep, piu-3d-autoplay
 * docs/JUDGE.md "Step clock") holds the judge windows as floats (+8 Perfect,
 * +0xc Interval, +0x10 Delay = 41.67 ms in every game, +0x14 Miss =
 * -(Delay + MaxJudge), +0x18 MaxJudge = Perfect + 3 Interval, +0x1c regions =
 * 4) and, a little further, the stage's clock in ms (a float: +0x68 from
 * Fiesta to Phoenix, +0x64 NXA, +0x60 NX2).  The clock is 0 between stages and
 * runs from 0 when a stage starts; the game judges a press by it.  So the shim
 * presses when the step clock reaches the event's time + lead (seqplay.h):
 *
 *   step_ms = step clock + (ms since it last moved, at most SC_EXTRAP_MS)
 *   song_ms = step_ms - lead_ms
 *
 * lead_ms = c + the aim inside the PERFECT window, c being the step time of a
 * note minus its time in the sequence (~100 ms: the 3D page's charts carry
 * jspump's -100 ms; JUDGE.md).  Sent with `sq go`.
 *
 * The struct is found by its values (sc_scan_buf over the game's writable
 * memory, in a thread of its own the first time a sequence is loaded), and
 * re-checked every SC_CHECK_MS.  The clock's offset is found as the float that
 * runs with real time (sc_detect: +0x68 / +0x64 / +0x60 first).  Some games
 * (XX) make the struct at the stage's load, after the gate opened: after go,
 * until the lock, the memory is scanned again every SC_RESCAN_ARMED_MS while
 * none is known and every SC_RESCAN_IDLE_MS while the known ones stand still
 * (a struct of an earlier stage).  The clock followed is the highest of the
 * ones that run (an old struct's clock stands still at its last value).
 * (Before 2026-12-05 evening a missed first scan waited 5 s: the first notes of
 * XX's first stage after a start were lost.)
 *
 * Lock (sc_feed): after `sq go` (armed), the first reading of a RUNNING clock
 * (it moved within SC_RUN_MS) locks, whatever its value: a go that comes while
 * the stage already plays joins it at the clock's value (owner design
 * 2026-12-05: nothing from the web server decides or checks the lock).
 * Locked, the step clock is the only time source; a step clock back at 0 (or
 * jumping back, or the struct gone) ends the stage: the sequence is dropped.
 * A game where no struct was ever found (sc_noclock: the MK3 ports, Exceed ..
 * NX1) starts at the song-load gate's opening instead, or at its game timer
 * (gametimer.h; seqplay.h).  The MK5 ports publish a struct of this shape
 * since 2026-12-06 (their imperfect_stage.c: the media tick in ms at +0x68).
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
#define SC_EXTRAP_MS 50     /* the clock moves once a frame: extrapolate at most this far */
#define SC_TRANSIENT_MS 3000 /* a lock that ends within this long was a blip of the clock (not a stage): the shim waits again */
#define SC_RUN_MS 150       /* the clock counts as running when it moved this recently */
#define SC_CHECK_MS 250     /* the struct's values checked again this often */
#define SC_RESCAN_MS 5000   /* a scan that found nothing is repeated after this */
#define SC_RESCAN_ARMED_MS 300   /* after go, no struct yet: look again this often (a stage's struct is made at its load) */
#define SC_RESCAN_IDLE_MS 1000   /* after go, structs known but no clock running yet: look for a new one this often */
#define SC_DETECT_MS 200    /* the offset search compares two reads this far apart */

enum { SC_NONE = 0, SC_SONG = 1, SC_END = 2 };

struct stepclock {
  int off_hint;             /* the clock's byte offset found last (kept over a rescan) */
  int scans;                /* scans finished */
  int ever_found;           /* a struct was found once in this process */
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
  int armed;                /* `sq go` came and the clock is not locked yet */
  int locked;
  int have_last;
  float last_s;             /* the clock at the last read */
  int64_t last_change_ms;   /* when it last changed (CLOCK_MONOTONIC ms) */
  float lock_max;           /* the highest clock since the lock */
  int64_t lock_at;          /* when it locked (ms) */
  int sm;                   /* fed by the StepMania music clock (sm_poll): a short lock is a blip, see sc_unlock */
  float bval[SC_MAX_BASES]; /* each struct's clock at the last read */
  int64_t bchg[SC_MAX_BASES];  /* when it last changed (0 = never seen) */
  /* counters for `sq ?` */
  int locks, ends;
  uint32_t frames;          /* clock moves seen (one per game frame; seqplay.h frames) */
};

/* the judge struct's signature at p (needs 0x20 bytes) */
int sc_match(const uint8_t* p);
/* every match in buf (memory at addr) -> out[n..max), returns the new n (no duplicates) */
int sc_scan_buf(const uint8_t* buf, size_t len, uintptr_t addr, uintptr_t* out, int n, int max);
/* the byte offset of the float that ran like real time between two reads dt_ms apart, or 0.
 * hint first, then 0x68 / 0x64 / 0x60, then the lowest from +0x40 */
int sc_detect(const float* a, const float* b, double dt_ms, int hint);
void sc_reset(struct stepclock* c);         /* the stage state (the structs found stay known) */
void sc_arm(struct stepclock* c);           /* `sq go` */
void sc_disarm(struct stepclock* c);        /* the sequence was cleared */
/* one clock reading.  valid: s was read from a checked struct.
 * -> SC_SONG (*step_ms = the clock now, extrapolated), SC_END, SC_NONE */
int sc_feed(struct stepclock* c, int64_t now_ms, int valid, float s, int64_t* step_ms);
/* 1: this game has no step clock (a scan finished, no struct found now and none ever locked): the gate is the start */
int sc_noclock(const struct stepclock* c);

/* the shim side: read the game's memory and feed the logic; want: a sequence is loaded (search the struct) */
int sc_poll(struct stepclock* c, int64_t now_ms, int want, int64_t* step_ms);
/* StepMania-4 games (PRO 2, Pump Jump): music seconds -> ms + bias for sc_feed; 0 when it cannot be a clock */
int sc_sm_value(float seconds, float* ms);
int sc_sm_usable(int locked, float seconds);      /* before the lock: only a reading near the stage start (sample music is not it) */
/* status for `sq ?`: " sc <structs> <clock offset> <locked> <clock ms>" */
void sc_status(const struct stepclock* c, char* out, int outlen);

#endif
