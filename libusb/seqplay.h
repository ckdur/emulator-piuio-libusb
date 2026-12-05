/*
 * seqplay: a press SEQUENCE replayed by the shim on its own (the 3D autoplay's
 * "follow live" mode, piu-3d-autoplay/docs/SPEC.md "Live follow").
 *
 * Owner design of 2026-12-05: the web server only BUFFERS the sequence and
 * says go; the shim does everything else alone.  Nothing measured outside the
 * game (no server anchor, no offset, no re-sync) moves a press.
 *
 *   1. buffer: the sender (piuweb live3d.py, for the 3D page) gives the whole
 *      list of (song time in ms, control, down/up) events.
 *   2. go: from then on the shim finds the start of the song by itself and
 *      presses at  start + t + lead  on the game's own clock:
 *        - the game's step clock (stepclock.h: the judge struct's stage clock,
 *          NX2 .. Phoenix): the first time it runs after go, the sequence
 *          follows it (song = clock - lead), from the clock's value at that
 *          moment, so a go that comes after the song started (late) joins it
 *          where the game is;
 *        - no step clock, but the game timer of sq go's kind found after the
 *          gate's release (gametimer.h: Zero, NX1, Exceed ..): song = timer -
 *          timer lead, locked like the step clock;
 *        - no step clock and no timer (the MK3 ports; the MK5 ports before their
 *          exported clock, imperfect_stage.c 2026-12-06):
 *          the song-load gate opening (menugl/gate3d.h: the game's own
 *          gate3d.wait leaves "wait"; its mtime = the moment), song =
 *          now - release - lead.  It takes over only 2 s after the release
 *          (twitch.c GATE_WAIT_MS) with no struct found: XX makes its struct
 *          at the stage's load, and its clock must win; what fell in those
 *          2 s is applied silently (a gate game's notes come >= lead later).
 *   3. end: the step clock back at 0 (or jumping back), a new gate wait (the
 *      next stage), SEQ_TAIL_MS after the last event, `sq c`, or the client
 *      leaving the port.  The next song needs a new c / e / go.
 *
 * lead (the one parameter, per game, from the sender): step clock = c + the
 * aim inside the PERFECT window (c + 10 ms: the game takes a press at its next
 * frame, 0..16.7 ms later; JUDGE.md); gate = ms from the release to the
 * song's time 0.
 *
 * Controls are bits of the twitch.c `d <hex>` word (active low there):
 * P1 panels bits 0-4 (UL UR C DL DR), P2 bits 16-20.  Nothing else (coins,
 * TEST, SERVICE) can be pressed by a sequence (SEQ_ALLOWED).
 *
 * Wire format on the twitch port (one command per line, twitch.c):
 *   sq c                      clear: no sequence, every press it held let go
 *   sq e <t>,<bit>,<d> ...    add events (t: song ms, may be negative; d 1 down, 0 up)
 *   sq go <lead_ms> [<gate_lead_ms>]  replay the buffer from the start of the song (above); lead_ms on the
 *                             game's step clock, gate_lead_ms (default lead_ms) when the start is the gate's
 *                             opening (no step clock found): one go serves both, the shim alone knows which
 *   sq go <lead> <gate lead> <kind> <timer lead>   + the game timer (gametimer.h) of the gate games:
 *                             kind i (int32 ms), f (float ms), u (int32 us), - none; timer lead = the timer's
 *                             value at the song's time 0 (+ the aim).  The shim searches it after the gate's
 *                             release and, once locked, presses at song = timer - timer lead
 *   sq ?                      -> "sq <events> <next> <go> <src> <song_ms> <now_ms> <word hex> <lead>"
 *                                 + " sc <structs> <clock offset> <locked> <clock ms>"
 *                                 + " tm <kind> <addr> <locked> <timer ms> <candidates> <zero - release> <moves/s>"
 *                              src: 0 not started, 1 gate, 2 step clock, 3 game timer
 *
 * Rules: when the replay starts (or its time source changes) the events
 * already in the past are applied silently (state only) up to SEQ_CATCHUP_MS
 * before now; after that, a panel changes at most once per poll (a tap whose
 * release falls in the same poll stays down until the next one), so the game
 * sees every tap.
 *
 * Frames (step clock only): the game samples its input once per frame and
 * judges an edge between two samples (NX2 source; JUDGE.md), and its step
 * clock moves once per frame.  So a panel keeps each state (down, up) until the
 * clock has moved SEQ_MIN_FRAMES times since it changed: any span that holds
 * two clock moves holds a whole frame and so one input sample.  Without this a
 * 37 ms drill (a 32nd at 200 BPM, split 18 / 19 ms) lost a press or a release
 * to the VM's frame jitter now and then (Phoenix BOCA D25: 2 Bad, 1 Good).  A
 * deferred change waits for its panel only; the other panels go on.
 *
 * Pure logic, no I/O, no globals (tests/test_seqplay.c).
 */
#ifndef SEQPLAY_H
#define SEQPLAY_H

#include <stdint.h>

#define SEQ_MAX 16384
#define SEQ_ALLOWED 0x001F001Fu
#define SEQ_CATCHUP_MS 30
#define SEQ_TAIL_MS 3000
#define SEQ_LEAD_MAX 10000
#define SEQ_MIN_FRAMES 2

struct seq_ev {
  int32_t t_ms;
  uint8_t bit;
  uint8_t down;
  uint8_t done;          /* applied (events may be applied out of order across panels) */
};

enum { SEQ_SRC_NONE = 0, SEQ_SRC_GATE = 1, SEQ_SRC_STEP = 2, SEQ_SRC_TIMER = 3 };

struct seqplay {
  struct seq_ev ev[SEQ_MAX];
  int n;
  int sorted;
  int go;                /* `sq go` came: replay from the song's start */
  int32_t lead_ms;
  int32_t gate_lead_ms;  /* the lead when the gate is the time source (sq go's second number, else lead_ms) */
  int timer_kind;        /* the game timer's kind (gametimer.h GT_*: 'i' 'f' 'u'; 0 none): sq go's third field */
  int32_t timer_lead_ms; /* the timer's value (ms) at the song's time 0 (sq go's fourth field) */
  int src;               /* where the song time comes from (SEQ_SRC_*; twitch.c sets it) */
  int64_t t0_ms;         /* gate: CLOCK_MONOTONIC ms of the release */
  long long gate_since;  /* gate: the `since` of the wait that was released (a new one = the next stage) */
  int64_t song_ms;       /* the song time of the last step (status) */
  int idx;               /* next event to apply */
  int catchup;           /* the next step applies the past silently */
  uint32_t held;         /* bits held now (1 = down) */
  int step_src;          /* the source of the last step: a change catches up silently */
  /* frames (the caller sets frame / frames_ok before seq_step_song; 0 = no frame count, polls only) */
  int frames_ok;
  uint32_t frame;        /* the step clock's move count */
  uint32_t bit_frame[32];/* frame of each panel's last change */
  uint32_t bit_seen;     /* panels with a bit_frame */
};

void seq_clear(struct seqplay* s);
/* -> 0, or -1 (full, or a bit a sequence may not press) */
int seq_add(struct seqplay* s, int32_t t_ms, int bit, int down);
void seq_go(struct seqplay* s, int32_t lead_ms);
/* advance to song time song_ms (the lead already taken off) from the time source src;
 * -> the active-low 32-bit word of the presses held (0xFFFFFFFF: none).  Nothing before go. */
uint32_t seq_step_song(struct seqplay* s, int64_t song_ms, int src);
/* one `sq ...` command (the text after "sq "): c, e, go; `?` writes the first part of the status */
void seq_command(struct seqplay* s, const char* args, int64_t now_ms, char* out, int outlen);
/* the game's gate3d.wait line "W1 <pid> <since> <state> <text>" for process pid:
 * -> 0 none / another process, 1 held (wait), 2 released (go or timeout); *since set */
int seq_gate_state(const char* line, int pid, long long* since);

#endif
