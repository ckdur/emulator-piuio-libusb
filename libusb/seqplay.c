/* seqplay.c: see seqplay.h */
#include "seqplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void seq_clear(struct seqplay* s) {
  s->n = 0;
  s->sorted = 1;
  s->go = 0;
  s->lead_ms = 0;
  s->gate_lead_ms = 0;
  s->timer_kind = 0;
  s->timer_lead_ms = 0;
  s->src = SEQ_SRC_NONE;
  s->t0_ms = 0;
  s->gate_since = 0;
  s->song_ms = 0;
  s->idx = 0;
  s->catchup = 0;
  s->held = 0;
  s->step_src = SEQ_SRC_NONE;
  s->frames_ok = 0;
  s->bit_seen = 0;
}

int seq_add(struct seqplay* s, int32_t t_ms, int bit, int down) {
  if(bit < 0 || bit > 31 || !(SEQ_ALLOWED & (1u << bit)) || s->n >= SEQ_MAX) return -1;
  s->ev[s->n].t_ms = t_ms;
  s->ev[s->n].bit = (uint8_t)bit;
  s->ev[s->n].down = down ? 1 : 0;
  s->ev[s->n].done = 0;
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

void seq_go(struct seqplay* s, int32_t lead_ms) {
  if(lead_ms > SEQ_LEAD_MAX) lead_ms = SEQ_LEAD_MAX;
  if(lead_ms < -SEQ_LEAD_MAX) lead_ms = -SEQ_LEAD_MAX;
  seq_sort(s);
  s->go = 1;
  s->lead_ms = lead_ms;
  s->gate_lead_ms = lead_ms;
  s->timer_kind = 0;
  s->timer_lead_ms = 0;
  s->src = SEQ_SRC_NONE;
  s->idx = 0;
  s->held = 0;
  s->catchup = 1;
  s->step_src = SEQ_SRC_NONE;
  s->bit_seen = 0;
  for(int i = 0; i < s->n; i++) s->ev[i].done = 0;
}

uint32_t seq_step_song(struct seqplay* s, int64_t song, int src) {
  if(!s->go || s->n == 0) return 0xFFFFFFFFu;
  if(!s->sorted) seq_sort(s);       /* events added after go */
  if(src != s->step_src) {          /* a new time source: its past is applied silently */
    s->step_src = src;
    s->catchup = 1;
  }
  s->song_ms = song;
  if(s->catchup) {
    while(s->idx < s->n && s->ev[s->idx].t_ms <= song - SEQ_CATCHUP_MS) {
      struct seq_ev* e = &s->ev[s->idx++];
      if(e->done) continue;
      e->done = 1;
      if(e->down) s->held |= 1u << e->bit; else s->held &= ~(1u << e->bit);
    }
    s->bit_seen = 0;                /* nothing the game saw yet: no frame wait */
    s->catchup = 0;
  }
  /* each panel changes at most once per poll and, with frames, only SEQ_MIN_FRAMES clock moves after its
     last change (seqplay.h); a panel that waits blocks its own later events only */
  uint32_t went = 0, blocked = 0;
  for(int i = s->idx; i < s->n && s->ev[i].t_ms <= song; i++) {
    struct seq_ev* e = &s->ev[i];
    if(e->done) continue;
    uint32_t m = 1u << e->bit;
    if((blocked | went) & m) { blocked |= m; continue; }        /* in order per panel */
    if(!!(s->held & m) == e->down) { e->done = 1; continue; }   /* no change: nothing to wait for */
    if(s->frames_ok && (s->bit_seen & m) && s->frame - s->bit_frame[e->bit] < SEQ_MIN_FRAMES) {
      blocked |= m;
      continue;
    }
    if(e->down) s->held |= m; else s->held &= ~m;
    e->done = 1;
    went |= m;
    s->bit_frame[e->bit] = s->frame;
    s->bit_seen |= m;
  }
  while(s->idx < s->n && s->ev[s->idx].done) s->idx++;
  if(s->idx >= s->n && song > (int64_t)s->ev[s->n - 1].t_ms + SEQ_TAIL_MS) {
    seq_clear(s);
    return 0xFFFFFFFFu;
  }
  return ~s->held;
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
  case 'g': {
    long lead = 0, gate = 0, tlead = 0;
    char kind = 0;
    if(a[1] != 'o') break;
    int k = sscanf(a + 2, "%ld %ld %c %ld", &lead, &gate, &kind, &tlead);
    if(s->n > 0) {
      seq_go(s, (int32_t)lead);
      if(k >= 2) s->gate_lead_ms = (int32_t)(gate > SEQ_LEAD_MAX ? SEQ_LEAD_MAX : gate < -SEQ_LEAD_MAX ? -SEQ_LEAD_MAX : gate);
      if(k == 4 && (kind == 'i' || kind == 'f' || kind == 'u')) {
        s->timer_kind = kind;
        s->timer_lead_ms = (int32_t)(tlead > SEQ_LEAD_MAX ? SEQ_LEAD_MAX : tlead < -SEQ_LEAD_MAX ? -SEQ_LEAD_MAX : tlead);
      }
    }
    break;
  }
  case '?':
    snprintf(out, outlen, "sq %d %d %d %d %lld %lld %08X %d\n", s->n, s->idx, s->go, s->src,
             (long long)s->song_ms, (long long)now_ms, (unsigned)~s->held, (int)s->lead_ms);
    break;
  }
}

int seq_gate_state(const char* line, int pid, long long* since) {
  int p = 0;
  long long t = 0;
  char st[16] = "";
  if(!line || sscanf(line, "W1 %d %lld %15s", &p, &t, st) != 3 || p != pid) return 0;
  *since = t;
  if(strcmp(st, "wait") == 0) return 1;
  if(strcmp(st, "go") == 0 || strcmp(st, "timeout") == 0) return 2;
  return 0;
}
