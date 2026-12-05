/*
 * seqplay: a press SEQUENCE replayed by the shim against its own clock
 * (the 3D autoplay's "follow live" mode, piu-3d-autoplay/docs/SPEC.md
 * "Live follow").  The sender (piuweb live3d.py, for the 3D page) gives a
 * list of (song time in ms, control, down/up) events and, separately, the
 * anchor: the CLOCK_MONOTONIC time at which song time 0 is (the start of the
 * music).  Each poll the shim applies every event that is due, so network
 * jitter does not matter: only the anchor has to be right.
 *
 * Controls are bits of the twitch.c `d <hex>` word (active low there):
 * P1 panels bits 0-4 (UL UR C DL DR), P2 bits 16-20.  Nothing else (coins,
 * TEST, SERVICE) can be pressed by a sequence (SEQ_ALLOWED).
 *
 * Wire format on the twitch port (one command per line, twitch.c):
 *   sq c                      clear: no sequence, every press it held let go
 *   sq e <t>,<bit>,<d> ...    add events (t: song ms, may be negative; d 1 down, 0 up)
 *   sq a <mono_ms>            anchor: song time 0 = this CLOCK_MONOTONIC ms
 *                             (Python's time.monotonic() * 1000 on the same machine)
 *   sq o <ms>                 offset, absolute (+ = press later), clamped to +-2000
 *   sq s <lead_ms> [<offset>] anchor in the game: press when the game's own step clock is at
 *                             the event's time + lead_ms (stepclock.h); offset = the clock's byte
 *                             offset in the judge struct (0x68 / 0x64 / 0x60; 0 = find it)
 *   sq s -                    no anchor in the game (only `sq a`)
 *   sq ?                      -> "sq <events> <next> <anchored 0|1> <anchor_ms> <offset> <now_ms> <word hex>"
 *                                 + " sc <enabled> <locked> <clock offset> <structs> <clock ms> <lead>" (twitch.c)
 *
 * Rules: an anchor set (or moved) applies the events already in the past
 * silently (state only) up to SEQ_CATCHUP_MS before now; after that, a press
 * whose release falls in the same poll stays down until the next poll, so the
 * game sees every tap.  SEQ_TAIL_MS after the last event the sequence clears
 * itself.  The client leaving the port clears it too (twitch.c TwitchReleaseAll).
 *
 * Time source: the game's step clock when stepclock.h has locked onto this
 * stage (twitch.c asks it every poll), else the anchor.  A stage that ends
 * (the step clock back at 0) drops the sequence.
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
#define SEQ_OFFSET_MAX 2000

struct seq_ev {
  int32_t t_ms;
  uint8_t bit;
  uint8_t down;
};

struct seqplay {
  struct seq_ev ev[SEQ_MAX];
  int n;
  int sorted;
  int anchored;
  int64_t anchor_ms;     /* CLOCK_MONOTONIC ms of song time 0 */
  int32_t offset_ms;
  int idx;               /* next event to apply */
  int catchup;           /* the first step after an anchor: apply the past silently */
  uint32_t held;         /* bits held now (1 = down) */
  int src;               /* the time source of the last step (SEQ_SRC_*): a change catches up silently */
};

enum { SEQ_SRC_NONE = 0, SEQ_SRC_HOST = 1, SEQ_SRC_STEP = 2 };

void seq_clear(struct seqplay* s);
/* -> 0, or -1 (full, or a bit a sequence may not press) */
int seq_add(struct seqplay* s, int32_t t_ms, int bit, int down);
void seq_anchor(struct seqplay* s, int64_t anchor_ms);
void seq_offset(struct seqplay* s, int32_t offset_ms);
/* advance to song time song_ms (before the offset) from the time source src (SEQ_SRC_HOST:
 * now - anchor; SEQ_SRC_STEP: the game's own step clock, stepclock.h; needs no anchor);
 * -> the active-low word as seq_step */
uint32_t seq_step_song(struct seqplay* s, int64_t song_ms, int src);
/* advance to now (the anchor); -> the active-low 32-bit word of the presses held (0xFFFFFFFF: none) */
uint32_t seq_step(struct seqplay* s, int64_t now_ms);
/* one `sq ...` command (the text after "sq "); reply (may be empty) into out */
void seq_command(struct seqplay* s, const char* args, int64_t now_ms, char* out, int outlen);

#endif
