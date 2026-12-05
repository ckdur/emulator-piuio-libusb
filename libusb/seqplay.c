/* seqplay.c: see seqplay.h */
#include "seqplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void seq_clear(struct seqplay* s) {
  s->n = 0;
  s->sorted = 1;
  s->anchored = 0;
  s->anchor_ms = 0;
  s->idx = 0;
  s->catchup = 0;
  s->held = 0;
  s->src = SEQ_SRC_NONE;
  /* the offset is the client's calibration: it stays */
}

int seq_add(struct seqplay* s, int32_t t_ms, int bit, int down) {
  if(bit < 0 || bit > 31 || !(SEQ_ALLOWED & (1u << bit)) || s->n >= SEQ_MAX) return -1;
  s->ev[s->n].t_ms = t_ms;
  s->ev[s->n].bit = (uint8_t)bit;
  s->ev[s->n].down = down ? 1 : 0;
  if(s->n > 0 && t_ms < s->ev[s->n - 1].t_ms) s->sorted = 0;
  s->n++;
  return 0;
}

/* stable sort by time (insertion sort keeps the sender's order at equal times;
 * the lists arrive sorted, so this is linear in practice) */
static void seq_sort(struct seqplay* s) {
  if(s->sorted) return;
  for(int i = 1; i < s->n; i++) {
    struct seq_ev e = s->ev[i];
    int j = i - 1;
    while(j >= 0 && s->ev[j].t_ms > e.t_ms) { s->ev[j + 1] = s->ev[j]; j--; }
    s->ev[j + 1] = e;
  }
  s->sorted = 1;
}

void seq_anchor(struct seqplay* s, int64_t anchor_ms) {
  seq_sort(s);
  s->anchored = 1;
  s->anchor_ms = anchor_ms;
  if(s->src == SEQ_SRC_STEP) return;  /* the game's own clock plays it: the anchor is only the fallback */
  s->idx = 0;
  s->held = 0;
  s->catchup = 1;
  if(s->src == SEQ_SRC_HOST) s->src = SEQ_SRC_NONE;   /* (a moved anchor: catch up again) */
}

void seq_offset(struct seqplay* s, int32_t offset_ms) {
  if(offset_ms > SEQ_OFFSET_MAX) offset_ms = SEQ_OFFSET_MAX;
  if(offset_ms < -SEQ_OFFSET_MAX) offset_ms = -SEQ_OFFSET_MAX;
  s->offset_ms = offset_ms;
}

uint32_t seq_step_song(struct seqplay* s, int64_t song_ms, int src) {
  if(s->n == 0) return 0xFFFFFFFFu;
  if(!s->sorted) seq_sort(s);       /* events added after the anchor */
  if(src != s->src) {               /* a new time source: its past is applied silently */
    s->src = src;
    s->catchup = 1;
  }
  int64_t song = song_ms - s->offset_ms;
  if(s->catchup) {
    while(s->idx < s->n && s->ev[s->idx].t_ms <= song - SEQ_CATCHUP_MS) {
      const struct seq_ev* e = &s->ev[s->idx++];
      if(e->down) s->held |= 1u << e->bit; else s->held &= ~(1u << e->bit);
    }
    s->catchup = 0;
  }
  uint32_t went_down = 0;
  while(s->idx < s->n && s->ev[s->idx].t_ms <= song) {
    const struct seq_ev* e = &s->ev[s->idx];
    uint32_t m = 1u << e->bit;
    if(!e->down && (went_down & m)) break;     /* the game sees this tap first: release next poll */
    if(e->down) { s->held |= m; went_down |= m; }
    else s->held &= ~m;
    s->idx++;
  }
  if(s->idx >= s->n && song > (int64_t)s->ev[s->n - 1].t_ms + SEQ_TAIL_MS) {
    int32_t keep = s->offset_ms;
    seq_clear(s);
    s->offset_ms = keep;
    return 0xFFFFFFFFu;
  }
  return ~s->held;
}

uint32_t seq_step(struct seqplay* s, int64_t now_ms) {
  if(!s->anchored || s->n == 0) return 0xFFFFFFFFu;
  return seq_step_song(s, now_ms - s->anchor_ms, SEQ_SRC_HOST);
}

void seq_command(struct seqplay* s, const char* a, int64_t now_ms, char* out, int outlen) {
  if(outlen > 0) out[0] = 0;
  if(!a) return;
  while(*a == ' ') a++;
  switch(a[0]) {
  case 'c':
    seq_clear(s);
    break;
  case 'e': {
    const char* p = a + 1;
    for(;;) {
      long t; int bit, d, used = 0;
      while(*p == ' ') p++;
      if(!*p) break;
      if(sscanf(p, "%ld,%d,%d%n", &t, &bit, &d, &used) != 3 || used <= 0) break;
      seq_add(s, (int32_t)t, bit, d);
      p += used;
    }
    break;
  }
  case 'a': {
    long long m;
    if(sscanf(a + 1, "%lld", &m) == 1) seq_anchor(s, (int64_t)m);
    break;
  }
  case 'o': {
    long o;
    if(sscanf(a + 1, "%ld", &o) == 1) seq_offset(s, (int32_t)o);
    break;
  }
  case '?':
    snprintf(out, outlen, "sq %d %d %d %lld %d %lld %08X\n", s->n, s->idx, s->anchored,
             (long long)s->anchor_ms, (int)s->offset_ms, (long long)now_ms, (unsigned)~s->held);
    break;
  }
}
