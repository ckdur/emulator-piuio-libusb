// Host test for the press sequence of the PIUIO shim (libusb/seqplay.c) and its
// `sq` commands on the remote-control port (libusb/twitch.c): the 3D autoplay's
// "follow live" mode (piu-3d-autoplay/docs/SPEC.md "Live follow").
//
//   gcc -std=gnu17 -Wall -I libusb -o /tmp/test_seqplay tests/test_seqplay.c libusb/seqplay.c libusb/stepclock.c libusb/gametimer.c libusb/twitch.c -lm -lpthread
//   /tmp/test_seqplay

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "piuio_emu.h"
#include "twitch.h"
#include "autoplay.h"
#include "seqplay.h"
#include "stepclock.h"
#include "gametimer.h"

// what piuio_emu.c / autoplay.c define in the real library
unsigned char bytes_l[16];
unsigned char bytes_f[16];
unsigned char bytes_t[4];
unsigned char bytes_tb[2];
unsigned char bytes_tf[2];
unsigned char bytes_ts[8];
int auto_available = 1;
int auto_1 = -1;
int auto_2 = -1;
const char* game_name = "IT UP: PHOENIX";
const char* game_ver = "v2.13.0";

static int fails = 0;
static void check(const char *what, int ok) {
    printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if(!ok) fails++;
}

static struct seqplay S;   // big: static

// bits of the `d` word (live.py PRESS_BITS)
#define UL1 0
#define C1 2
#define DR1 4
#define C2 18

static int down(uint32_t w, int bit) { return !(w & (1u << bit)); }

// the sequence on a song time (the lead taken off), as twitch.c steps it
static uint32_t at(int64_t song) { return seq_step_song(&S, song, SEQ_SRC_GATE); }

static void logic_tests(void) {
    seq_clear(&S);
    check("empty, no go: nothing held", at(1000) == 0xFFFFFFFFu);
    check("coin bit refused", seq_add(&S, 0, 10, 1) == -1);
    check("TEST bit refused", seq_add(&S, 0, 9, 1) == -1);
    check("P1 C accepted", seq_add(&S, 1000, C1, 1) == 0);
    seq_add(&S, 1060, C1, 0);
    seq_add(&S, 1000, C2, 1);          // P2 C at the same time
    seq_add(&S, 1060, C2, 0);
    seq_add(&S, 2000, UL1, 1);         // a hold
    seq_add(&S, 3000, UL1, 0);
    check("buffered, no go: nothing pressed", at(1000) == 0xFFFFFFFFu && S.idx == 0);

    seq_go(&S, 118);
    check("go: lead kept, not started", S.go && S.lead_ms == 118 && S.src == SEQ_SRC_NONE);
    check("before the first event: nothing", at(999) == 0xFFFFFFFFu);
    uint32_t w = at(1000);
    check("at 1000 ms: P1 C and P2 C down", down(w, C1) && down(w, C2) && !down(w, UL1));
    w = at(1030);
    check("still down at 1030", down(w, C1) && down(w, C2));
    w = at(1060);
    check("released at 1060", !down(w, C1) && !down(w, C2));
    w = at(2500);
    check("hold: UL down at 2500", down(w, UL1));
    w = at(3001);
    check("hold released after 3000", !down(w, UL1));

    // a tap whose down and up fall in one poll: down this poll, up the next
    seq_clear(&S);
    seq_add(&S, 100, DR1, 1);
    seq_add(&S, 110, DR1, 0);
    seq_add(&S, 500, DR1, 1);
    seq_add(&S, 540, DR1, 0);
    seq_go(&S, 0);
    check("poll before: nothing", at(50) == 0xFFFFFFFFu);
    w = at(120);                       // both due: the game must still see the tap
    check("short tap in one poll: down", down(w, DR1));
    w = at(121);
    check("short tap: up on the next poll", !down(w, DR1));

    // frames (step clock, seqplay.h): each panel keeps a state SEQ_MIN_FRAMES clock moves; a 37 ms drill
    // (18 / 19 ms) waits for the frames, the other panels do not wait for it
    seq_clear(&S);
    seq_add(&S, 100, C1, 1); seq_add(&S, 118, C1, 0); seq_add(&S, 137, C1, 1); seq_add(&S, 155, C1, 0);
    seq_add(&S, 120, UL1, 1); seq_add(&S, 200, UL1, 0);
    seq_go(&S, 0);
    S.frames_ok = 1;
    S.frame = 10; w = seq_step_song(&S, 100, SEQ_SRC_STEP);
    check("frames: C down at 100", down(w, C1));
    S.frame = 11; w = seq_step_song(&S, 119, SEQ_SRC_STEP);
    check("frames: C up due, one frame only: still down", down(w, C1));
    S.frame = 12; w = seq_step_song(&S, 125, SEQ_SRC_STEP);
    check("frames: two frames: C up; UL down on time", !down(w, C1) && down(w, UL1));
    S.frame = 13; w = seq_step_song(&S, 140, SEQ_SRC_STEP);
    check("frames: the next C due, one frame up: still up", !down(w, C1));
    S.frame = 14; w = seq_step_song(&S, 150, SEQ_SRC_STEP);
    check("frames: the next C down", down(w, C1));
    S.frame = 15; w = seq_step_song(&S, 160, SEQ_SRC_STEP);
    check("frames: its up waits a frame", down(w, C1));
    S.frame = 16; w = seq_step_song(&S, 170, SEQ_SRC_STEP);
    check("frames: up, UL still held", !down(w, C1) && down(w, UL1));
    S.frame = 17; w = seq_step_song(&S, 300, SEQ_SRC_STEP);
    check("frames: all applied in the end", w == 0xFFFFFFFFu && S.idx == S.n);
    // the same with no frame count (gate): polls only
    seq_go(&S, 0);
    S.frames_ok = 0;
    check("no frames: C down", down(at(100), C1));
    check("no frames: C up at 119 (next poll)", !down(at(119), C1));
    check("no frames: C down at 140", down(at(140), C1));

    // a start in the past (a late go): the past is applied silently, not as a burst of taps
    seq_clear(&S);
    for(int i = 0; i < 50; i++) { seq_add(&S, i * 100, C1, 1); seq_add(&S, i * 100 + 50, C1, 0); }
    seq_add(&S, 10000, UL1, 1);        // a long hold that started in the past
    seq_add(&S, 20000, UL1, 0);
    seq_go(&S, 118);
    S.src = SEQ_SRC_STEP;
    w = seq_step_song(&S, 15000, SEQ_SRC_STEP);   // joined at song 15 s
    check("late go: the hold that started before is held", down(w, UL1));
    check("late go: no old tap pressed", !down(w, C1));
    char out[200];
    seq_command(&S, "?", 115000, out, sizeof(out));
    check("sq ?: index past the old taps, go, step, song, lead", strcmp(out, "sq 102 101 1 2 15000 115000 FFFFFFFE 118\n") == 0);

    // the tail: the sequence clears itself SEQ_TAIL_MS after its last event
    seq_clear(&S);
    seq_add(&S, 1000, C1, 1);
    seq_add(&S, 1100, C1, 0);
    seq_go(&S, 0);
    at(1200);
    check("after the last event, within the tail: still loaded", S.n == 2);
    at(1100 + SEQ_TAIL_MS + 1);
    check("after the tail: cleared", S.n == 0 && !S.go);

    // unsorted input is sorted at go (stable at equal times)
    seq_clear(&S);
    seq_add(&S, 300, C1, 1);
    seq_add(&S, 100, UL1, 1);
    seq_add(&S, 200, UL1, 0);
    seq_add(&S, 400, C1, 0);
    seq_go(&S, 0);
    check("unsorted: UL at 150", down(at(150), UL1));
    w = at(350);
    check("unsorted: C at 350, UL up", down(w, C1) && !down(w, UL1));

    // a source change (gate -> step clock) catches up silently
    seq_clear(&S);
    seq_add(&S, 100, C1, 1); seq_add(&S, 160, C1, 0);
    seq_add(&S, 1000, UL1, 1); seq_add(&S, 1060, UL1, 0);
    seq_go(&S, 0);
    check("gate: pressed at 100", down(at(100), C1));
    w = seq_step_song(&S, 2000, SEQ_SRC_STEP);
    check("step after gate, past: nothing pressed, all applied", w == 0xFFFFFFFFu && S.idx == 4);

    // the wire parser
    seq_clear(&S);
    seq_command(&S, "go 100", 0, out, sizeof(out));
    check("sq go with no events: nothing", !S.go);
    seq_command(&S, "e 1000,2,1 1060,2,0 -500,0,1 -400,0,0 junk", 0, out, sizeof(out));
    check("sq e: four events (negative times too)", S.n == 4);
    seq_command(&S, "e 0,10,1", 0, out, sizeof(out));
    check("sq e: a coin is dropped", S.n == 4);
    seq_command(&S, "go 118", 0, out, sizeof(out));
    check("sq go: go, lead (the gate's lead the same)", S.go && S.lead_ms == 118 && S.gate_lead_ms == 118);
    seq_command(&S, "go 110 4060", 0, out, sizeof(out));
    check("sq go <step lead> <gate lead>", S.go && S.lead_ms == 110 && S.gate_lead_ms == 4060 && S.timer_kind == 0);
    seq_command(&S, "go 110 4060 i 1530", 0, out, sizeof(out));
    check("sq go ... <timer kind> <timer lead>", S.go && S.gate_lead_ms == 4060 && S.timer_kind == 'i' && S.timer_lead_ms == 1530);
    seq_command(&S, "go 110 4060 - 0", 0, out, sizeof(out));
    check("sq go ... - (no timer)", S.go && S.timer_kind == 0);
    seq_command(&S, "go 110 4060 x 99", 0, out, sizeof(out));
    check("sq go ... an unknown timer kind: none", S.go && S.timer_kind == 0);
    seq_command(&S, "go 99999", 0, out, sizeof(out));
    check("sq go: lead clamped", S.lead_ms == SEQ_LEAD_MAX);
    seq_command(&S, "a 5000", 0, out, sizeof(out));
    seq_command(&S, "o -25", 0, out, sizeof(out));
    check("the old sq a / o do nothing", S.go && S.n == 4);
    seq_command(&S, "c", 0, out, sizeof(out));
    check("sq c: cleared", S.n == 0 && !S.go);

    // the gate file
    long long since = 0;
    check("gate: wait of this process", seq_gate_state("W1 77 12345 wait D/1/2/x.NX\n", 77, &since) == 1 && since == 12345);
    check("gate: go", seq_gate_state("W1 77 12345 go D/1/2/x.NX\n", 77, &since) == 2);
    check("gate: timeout", seq_gate_state("W1 77 12346 timeout RUN 12 -n\n", 77, &since) == 2 && since == 12346);
    check("gate: another process", seq_gate_state("W1 78 12345 go x\n", 77, &since) == 0);
    check("gate: junk", seq_gate_state("G1 arm 5\n", 77, &since) == 0);

    // The PIUIO bytes every PIUIO game reads, the MK3 / MK5 ports (src/platform/piuio_decode.h: byte 0 P1 and
    // byte 2 P2, bits 0..4 UL UR C DL DR, active low) and the older / newer games alike: each of the ten
    // panels lands on its own bit of byte 0 or 2 and nothing reaches TEST / COIN / SERVICE (bytes 1, 3)
    static const int panels[10] = {0, 1, 2, 3, 4, 16, 17, 18, 19, 20};
    int ok = 1;
    for(int i = 0; i < 10; i++) {
        seq_clear(&S);
        seq_add(&S, 0, panels[i], 1);
        seq_go(&S, 0);
        uint32_t w = at(10);
        uint8_t b[4] = {(uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24)};
        int byte = panels[i] / 8, bit = panels[i] % 8;
        for(int k = 0; k < 4; k++) {
            uint8_t want = k == byte ? (uint8_t)~(1u << bit) : 0xFF;
            if(b[k] != want) ok = 0;
        }
    }
    check("each of the ten panels is one bit of PIUIO byte 0 (P1) or 2 (P2), active low", ok);
}

// -- the anchor inside the game (stepclock.h) ---------------------------------------

// a judge struct as the games have it (JUDGE.md: +8 P, +0xc I, +0x10 D, +0x14 Miss, +0x18 MaxJudge,
// +0x1c regions 4, the step clock at +0x68), in this process's own .bss: the scan finds it
static struct { float w[7]; int32_t regions; float rest[32]; } __attribute__((aligned(16))) fake_judge;
extern int twitch_gate_wait_ms;       // twitch.c
static volatile int32_t fake_timer;   // a gate game's song timer (int ms), in this process's .bss (gametimer.h)
static void fake_judge_init(float P) {
    memset(&fake_judge, 0, sizeof(fake_judge));
    fake_judge.w[2] = P; fake_judge.w[3] = 41.666668f; fake_judge.w[4] = 41.666668f;
    fake_judge.w[6] = P + 3 * 41.666668f; fake_judge.w[5] = -(41.666668f + fake_judge.w[6]);
    fake_judge.regions = 4;
}
static float* fake_clock(void) { return (float*)((uint8_t*)&fake_judge + 0x68); }

static struct stepclock C;

static void stepclock_tests(void) {
    fake_judge_init(75.0f);
    const uint8_t* fj = (const uint8_t*)&fake_judge;
    check("sc_match: the judge struct", sc_match(fj));
    uint8_t bad[0x20];
    memcpy(bad, fj, 0x20); bad[0x1c] = 3;
    check("sc_match: regions != 4 refused (NX1's clockless timing block too)", !sc_match(bad));
    memcpy(bad, fj, 0x20); { float d = 50; memcpy(bad + 0x10, &d, 4); }
    check("sc_match: another Delay refused", !sc_match(bad));
    // scan a buffer with the struct at +0x104
    static uint8_t mem[4096];
    memset(mem, 0, sizeof(mem));
    memcpy(mem + 0x104, fj, sizeof(fake_judge));
    uintptr_t out[4];
    int n = sc_scan_buf(mem, sizeof(mem), 0x9000000, out, 0, 4);
    check("sc_scan_buf: one struct at its address", n == 1 && out[0] == 0x9000104);
    n = sc_scan_buf(mem, sizeof(mem), 0x9000000, out, n, 4);
    check("sc_scan_buf: no duplicate", n == 1);
    check("sc_scan_buf: a misaligned address is no struct", sc_scan_buf(mem, sizeof(mem), 0x9000002, out, 0, 4) == 0);
    memset(mem, 0, sizeof(mem));       // (the port test's scan must find only fake_judge)
    // the offset: the float that runs like time
    float a[SC_SNAP] = {0}, b[SC_SNAP] = {0};
    a[0x68 / 4] = 1000; b[0x68 / 4] = 1200;
    a[0x50 / 4] = 5; b[0x50 / 4] = 205;          // another timer, lower offset
    check("sc_detect: 0x68 preferred", sc_detect(a, b, 200, 0) == 0x68);
    a[0x68 / 4] = b[0x68 / 4] = 0;
    check("sc_detect: else the lowest that runs", sc_detect(a, b, 200, 0) == 0x50);
    check("sc_detect: the hint first", sc_detect(a, b, 200, 0x50) == 0x50);
    check("sc_detect: nothing runs", sc_detect(b, b, 200, 0) == 0);

    // the lock (sc_feed)
    memset(&C, 0, sizeof(C));
    int64_t step = 0;
    check("no struct scanned yet: not 'no clock'", !sc_noclock(&C));
    C.scans = 1;
    check("scanned, never found: no clock (the gate starts it)", sc_noclock(&C));
    C.ever_found = 1;
    check("found once, gone, never locked: still no clock (NX1's results screen)", sc_noclock(&C));
    C.nbase = 1;
    check("found and there: a clock game", !sc_noclock(&C));
    C.nbase = 0; C.locks = 1;
    check("locked once: a clock game", !sc_noclock(&C));
    C.locks = 0;
    check("no go: nothing", sc_feed(&C, 1000, 1, 500, &step) == SC_NONE);
    sc_arm(&C);
    check("go, clock at 0 (stage held): nothing", sc_feed(&C, 2000, 1, 0, &step) == SC_NONE);
    check("first move: running: locked", sc_feed(&C, 3016, 1, 16, &step) == SC_SONG && C.locked);
    check("step = the clock", step == 16);
    check("between frames: extrapolated", sc_feed(&C, 3026, 1, 16, &step) == SC_SONG && step == 16 + 10);
    check("extrapolation capped", sc_feed(&C, 3200, 1, 16, &step) == SC_SONG && step == 16 + SC_EXTRAP_MS);
    check("+42 ms jump followed", sc_feed(&C, 3210, 1, 16 + 42 + 194, &step) == SC_SONG && step == 252);
    check("clock back at 0: the stage ended", sc_feed(&C, 9000, 1, 0, &step) == SC_END && !C.locked);
    check("after the end: not armed", sc_feed(&C, 9100, 1, 30, &step) == SC_NONE);
    // StepMania-4 games: the music position in seconds, negative before the music: ms + bias, locks while it is still negative
    {
        struct stepclock S;
        float m = 0;
        int64_t st = 0;
        memset(&S, 0, sizeof(S));
        check("sm: -2.5 s is a value", sc_sm_value(-2.5f, &m) && m > 97000.0f && m < 97600.0f);
        check("sm: NaN / absurd values are not", !sc_sm_value(1.0f / 0.0f, &m) && !sc_sm_value(1e9f, &m));
        sc_arm(&S);
        sc_sm_value(-2.5f, &m); sc_feed(&S, 1000, 1, m, &st);
        sc_sm_value(-2.484f, &m);
        check("sm: locks on the first running reading (still before the music)", sc_feed(&S, 1016, 1, m, &st) == SC_SONG && S.locked);
        check("sm: the song time is the music position (bias taken off by sc_poll)", (int64_t)m + 0 - 100000 == -2484 || (int64_t)m - 100000 == -2483);
        sc_sm_value(31.5f, &m);
        check("sm: follows into the song", sc_feed(&S, 40000, 1, m, &st) == SC_SONG);
        sc_sm_value(0.0f, &m);
        check("sm: the next stage's reset (jump back) ends it", sc_feed(&S, 100000, 1, m, &st) == SC_END);
    }
    {   // a blip of the music position before the stage (Infinity, VM 2026-12-19: a few seconds of its own, then 0)
        struct stepclock S;
        float m = 0;
        int64_t st = 0;
        memset(&S, 0, sizeof(S));
        S.sm = 1;
        sc_arm(&S);
        sc_sm_value(2.0f, &m); sc_feed(&S, 1000, 1, m, &st);
        check("sm blip: locks on the blip", sc_feed(&S, 1016, 1, m, &st) == SC_SONG || (sc_sm_value(2.016f, &m), sc_feed(&S, 1032, 1, m, &st) == SC_SONG));
        sc_sm_value(0.0f, &m);
        check("sm blip: the jump back within 3 s is no end, the shim waits again", sc_feed(&S, 1500, 1, m, &st) == SC_NONE && !S.locked && S.armed && S.ends == 0);
        sc_sm_value(0.016f, &m); sc_feed(&S, 2000, 1, m, &st);
        sc_sm_value(0.032f, &m);
        check("sm blip: locks again on the stage's clock", sc_feed(&S, 2016, 1, m, &st) == SC_SONG && S.locked);
        sc_sm_value(31.5f, &m); sc_feed(&S, 40000, 1, m, &st);
        sc_sm_value(0.0f, &m);
        check("sm blip: a lock that lasted is a stage: the jump back ends it", sc_feed(&S, 100000, 1, m, &st) == SC_END && S.ends == 1);
    }
      // the song select's sample music keeps the position: not a stage's start (VM 2026-12-18, PRO 2: 23 s)
  check("sm: lock only near the stage start", !sc_sm_usable(0, 23.0f) && sc_sm_usable(0, -2.5f) && sc_sm_usable(0, 0.4f) && sc_sm_usable(1, 90.0f));
// a stale clock that does not run is never locked
    sc_disarm(&C); sc_arm(&C);
    check("go on a frozen clock: nothing", sc_feed(&C, 10000, 1, 900, &step) == SC_NONE &&
          sc_feed(&C, 10500, 1, 900, &step) == SC_NONE);
    // a go that comes while the song already plays: locked at the clock's value (no server check)
    sc_disarm(&C); sc_arm(&C);
    sc_feed(&C, 20000, 1, 30000, &step);
    check("late go, running: locked at the clock now", sc_feed(&C, 20016, 1, 30016, &step) == SC_SONG && step == 30016);
    check("a jump back: another stage", sc_feed(&C, 20032, 1, 2000, &step) == SC_END);
    sc_arm(&C);
    sc_feed(&C, 30000, 1, 500, &step); sc_feed(&C, 30016, 1, 516, &step);
    check("struct gone while locked: the stage ended", sc_feed(&C, 30032, 0, 0, &step) == SC_END && !C.locked);
    check("struct gone, armed: nothing", (sc_arm(&C), sc_feed(&C, 30048, 0, 0, &step)) == SC_NONE);
    sc_disarm(&C);
}

// -- the game timer of the gate games (gametimer.h) ----------------------------------

static struct gametimer T;

static void gametimer_tests(void) {
    // two snapshots 300 ms apart: an int ms timer that started 1 s after the release (2000), an uptime counter
    // (ms, zero long before), a float ms timer, an int us timer, a word that moved too fast, a frame counter
    int32_t a[8] = {0}, b[8] = {0};
    a[0] = 700;  b[0] = 1000;           // int ms, read at 3700 / 4000: zero 3000 = release + 1000
    a[1] = 90000; b[1] = 90300;         // uptime: zero far before the release
    float fa = 500.0f, fb = 816.0f;     // float ms (+316 in 300: frame steps), zero 4000 - 816 = 3184
    memcpy(&a[2], &fa, 4); memcpy(&b[2], &fb, 4);
    a[3] = 400000; b[3] = 700000;       // int us 400 -> 700 ms
    a[4] = 100; b[4] = 900;             // too fast
    a[5] = 40; b[5] = 58;               // frames
    struct gt_cand c[8];
    int n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 2000, GT_I32_MS, c, 0, 8);
    check("gt_scan_pair int ms: the stage's timer only (not the uptime, not too fast, not frames)",
          n == 1 && c[0].addr == 0x9000000 && c[0].kind == GT_I32_MS);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 2000, GT_F32_MS, c, 0, 8);
    check("gt_scan_pair float ms", n == 1 && c[0].addr == 0x9000008);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 2000, GT_I32_US, c, 0, 8);
    check("gt_scan_pair int us", n == 1 && c[0].addr == 0x900000c);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 2000, GT_NONE, c, 0, 8);
    check("gt_scan_pair any kind: int ms and float ms", n == 2);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 4000 + GT_ZERO_EARLY_MS + 1, GT_I32_MS, c, 0, 8);
    check("gt_scan_pair: a zero before release - GT_ZERO_EARLY_MS refused", n == 0);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 3000 - GT_ZERO_MAX_MS - 1, GT_I32_MS, c, 0, 8);
    check("gt_scan_pair: a zero after release + GT_ZERO_MAX_MS refused", n == 0);
    n = gt_scan_pair((uint8_t*)a, (uint8_t*)b, sizeof(a), 0x9000000, 3700, 4000, 2000, GT_I32_MS, c, 0, 8);
    {   // the Exceed frame clock: {delta, prev copy, cur} in a row (SHEET_exceed_mini.md 1); a lone counter has no signature
      static int32_t sa[8], sb[8];
      sa[0] = 17; sa[1] = 700; sa[2] = 700;   sa[3] = 40;  sa[4] = 41; sa[5] = 42;  sa[6] = 5; sa[7] = 6;
      sb[0] = 16; sb[1] = 1000; sb[2] = 1000; sb[3] = 40;  sb[4] = 41; sb[5] = 43;  sb[6] = 5; sb[7] = 7;
      struct gt_cand sc[8];
      int m = gt_scan_pair((uint8_t*)sa, (uint8_t*)sb, sizeof(sa), 0x9100000, 3700, 4000, 2000, GT_I32_MS, sc, 0, 8);
      check("gt_scan_pair: the {delta, copy, cur} clock carries the signature", m >= 1 && sc[m - 1].addr == 0x9100008 + 0 && sc[m - 1].sig == 1);
      check("gt_sig_ok: cur needs delta 1..100 and an equal copy right below", gt_sig_ok((uint8_t*)&sb[2], 8) && !gt_sig_ok((uint8_t*)&sb[5], 20) &&
            !gt_sig_ok((uint8_t*)&sb[2], 4) && !gt_sig_ok((uint8_t*)&sb[7], 28));
      sb[0] = 0;
      check("gt_sig_ok: a zero delta is no frame clock", !gt_sig_ok((uint8_t*)&sb[2], 8));
    }
    check("gt_confirm: ran on", gt_confirm(&c[0], 1300, 4300));
    check("gt_confirm: 5 % fast still a timer", gt_confirm(&c[0], 1315, 4300));
    check("gt_confirm: stood still: no", !gt_confirm(&c[0], 1000, 4300));
    check("gt_confirm: jumped: no", !gt_confirm(&c[0], 1900, 4300));
    struct gt_cand two[2] = {c[0], c[0]};
    two[1].addr = 0x9000100; two[1].v1 = 1100;     // zero 100 ms earlier
    int ok2[2] = {1, 1};
    check("gt_pick: the earliest zero", gt_pick(two, ok2, 2) == 1);
    ok2[1] = 0;
    check("gt_pick: only confirmed ones", gt_pick(two, ok2, 2) == 0);
    ok2[0] = 0;
    check("gt_pick: none", gt_pick(two, ok2, 2) == -1);

    // the lock (gt_feed), as the step clock's
    memset(&T, 0, sizeof(T));
    int64_t ms = 0;
    check("gt: not armed: nothing", gt_feed(&T, 1000, 1, 500, &ms) == GT_R_NONE);
    gt_arm(&T, GT_I32_MS);
    check("gt: armed, timer at 0: nothing", gt_feed(&T, 2000, 1, 0, &ms) == GT_R_NONE);
    check("gt: first move: locked", gt_feed(&T, 2016, 1, 16, &ms) == GT_R_SONG && T.locked && ms == 16);
    check("gt: extrapolated between moves", gt_feed(&T, 2026, 1, 16, &ms) == GT_R_SONG && ms == 26);
    check("gt: extrapolation capped", gt_feed(&T, 2200, 1, 16, &ms) == GT_R_SONG && ms == 16 + GT_EXTRAP_MS);
    check("gt: stood still GT_STALL_MS: the stage ended", gt_feed(&T, 2016 + GT_STALL_MS, 1, 16, &ms) == GT_R_END && !T.locked);
    gt_arm(&T, GT_I32_MS);
    gt_feed(&T, 9000, 1, 5000, &ms);
    check("gt: late arm, running: locked at its value", gt_feed(&T, 9016, 1, 5016, &ms) == GT_R_SONG && ms == 5016);
    check("gt: back at 0: the stage ended", gt_feed(&T, 9032, 1, 0, &ms) == GT_R_END);
    gt_arm(&T, GT_I32_MS);
    gt_feed(&T, 9100, 1, 300, &ms); gt_feed(&T, 9116, 1, 316, &ms);
    check("gt: jumped back: ended", gt_feed(&T, 9132, 1, 316 + 5000, &ms) == GT_R_SONG && gt_feed(&T, 9148, 1, 20, &ms) == GT_R_END);
    gt_arm(&T, GT_I32_MS);
    gt_feed(&T, 9200, 1, 300, &ms); gt_feed(&T, 9216, 1, 316, &ms);
    check("gt: unreadable while locked: ended", gt_feed(&T, 9232, 0, 0, &ms) == GT_R_END);
    check("gt: frozen timer never locks", (gt_arm(&T, GT_I32_MS), gt_feed(&T, 9300, 1, 700, &ms)) == GT_R_NONE &&
          gt_feed(&T, 9800, 1, 700, &ms) == GT_R_NONE);
    int32_t w = 1234; int ok = 0;
    check("gt_value int ms", gt_value(GT_I32_MS, (uint8_t*)&w, &ok) == 1234.0 && ok);
    w = 1234000;
    check("gt_value int us", gt_value(GT_I32_US, (uint8_t*)&w, &ok) == 1234.0 && ok);
    float nanf = 0.0f / 0.0f;
    gt_value(GT_F32_MS, (uint8_t*)&nanf, &ok);
    check("gt_value: a NaN float is no value", !ok);
}

// -- end to end through the twitch port --------------------------------------------

static void polls(int n) {
    struct timespec ts = {0, 2000000};
    for(int i = 0; i < n; i++) {
        KeyHandler_Twitch_Poll();
        nanosleep(&ts, NULL);
    }
}

static int port;

static int client(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if(connect(s, (struct sockaddr*)&a, sizeof(a)) != 0) { perror("connect"); exit(2); }
    polls(5);
    return s;
}

static const char* ask(int s, const char* line) {
    static char out[512];
    send(s, line, strlen(line), 0);
    polls(10);
    struct timeval tv = {0, 200000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int len = 0, n;
    while((n = recv(s, out + len, sizeof(out) - 1 - len, 0)) > 0) len += n;
    out[len] = 0;
    return out;
}

static long long now_ms(void) {
    struct timespec tv;
    clock_gettime(CLOCK_MONOTONIC, &tv);
    return (long long)tv.tv_sec * 1000 + tv.tv_nsec / 1000000;
}

static void port_tests(void) {
    char env[16], line[256];
    port = 20000 + (getpid() % 20000);
    snprintf(env, sizeof(env), "%d", port);
    setenv("_PIUIOEMU_TWITCH_PORT", env, 1);
    KeyHandler_Twitch_Init();
    int s = client();
    memset(&fake_judge, 0, sizeof(fake_judge));   // (the logic tests left a valid one: no step clock at first)
    twitch_gate_wait_ms = 0;                       // the gate tests below time from the release itself

    // a long list in many lines (more than one recv of 255 bytes)
    ask(s, "sq c\n");
    char big[4096] = "sq e";
    for(int i = 0; i < 100; i++) {
        char ev[32];
        snprintf(ev, sizeof(ev), " %d,%d,1 %d,%d,0", 10000 + i * 200, C1, 10000 + i * 200 + 60, C1);
        strcat(big, ev);
    }
    strcat(big, "\n");
    send(s, big, strlen(big), 0);
    polls(40);
    const char* st = ask(s, "sq ?\n");
    check("sq ?: 200 events loaded, no go", strncmp(st, "sq 200 0 0 0 ", 13) == 0);

    // no step clock in this process yet (fake_judge zeroed): the song-load gate starts the sequence
    char gpath[64], wpath[80];
    snprintf(gpath, sizeof(gpath), "/tmp/test_seqplay_gate.%d", (int)getpid());
    snprintf(wpath, sizeof(wpath), "%s.wait", gpath);
    setenv("_PIUWEB_GATE_PATH", gpath, 1);
    FILE* wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 1000 wait D/1/2/x.NX\n", (int)getpid()); fclose(wf);
    snprintf(line, sizeof(line), "sq c\nsq e 300,%d,1 400,%d,0\nsq go 200\n", DR1, DR1);
    ask(s, line);
    long long w0 = now_ms();
    while(now_ms() < w0 + 300) polls(1);            // held: the scan finishes, nothing found
    check("gate held: nothing pressed", (bytes_t[0] & (1 << DR1)) != 0);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 1000 go D/1/2/x.NX\n", (int)getpid()); fclose(wf);
    long long r0 = now_ms();                        // released: DR at r0 + 300 + 200
    int g_down = -1, g_up = -1;
    while(now_ms() < r0 + 700) {
        polls(1);
        int t = (int)(now_ms() - r0);
        if(g_down < 0 && (bytes_t[0] & (1 << DR1)) == 0) g_down = t;
        if(g_down >= 0 && g_up < 0 && (bytes_t[0] & (1 << DR1)) != 0) g_up = t;
    }
    printf("     gate: DR down at %d, up at %d (want 500, 600)\n", g_down, g_up);
    check("gate: DR pressed at release + 300 + lead 200", g_down >= 495 && g_down <= 530);
    check("gate: DR released at release + 400 + 200", g_up >= 595 && g_up <= 630);
    st = ask(s, "sq ?\n");
    check("sq ?: src gate", strncmp(st, "sq 2 2 1 1 ", 11) == 0);
    // a late go: the gate opened 200 ms before
    snprintf(line, sizeof(line), "sq c\nsq e 300,%d,1 400,%d,0\n", C1, C1);
    ask(s, line);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 2000 go D/1/2/y.NX\n", (int)getpid()); fclose(wf);
    r0 = now_ms();
    while(now_ms() < r0 + 200) polls(1);
    send(s, "sq go 100\n", 10, 0);                 // C at r0 + 300 + 100 (the file's mtime)
    g_down = -1;
    while(now_ms() < r0 + 600) {
        polls(1);
        if(g_down < 0 && (bytes_t[0] & (1 << C1)) == 0) g_down = (int)(now_ms() - r0);
    }
    printf("     late gate: C down at %d (want 400)\n", g_down);
    check("late go: C pressed at the release (mtime) + 300 + 100", g_down >= 395 && g_down <= 415);
    // the next stage held: the sequence goes
    snprintf(line, sizeof(line), "sq c\nsq e 300,%d,1 10000,%d,0\nsq go 0\n", C1, C1);
    ask(s, line);
    while(!strstr(st = ask(s, "sq ?\n"), " 1 1 ")) polls(5);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 3000 wait D/1/2/z.NX\n", (int)getpid()); fclose(wf);
    polls(150);
    st = ask(s, "sq ?\n");
    check("gate: a new wait (the next stage) drops the sequence", strncmp(st, "sq 0 0 ", 7) == 0);
    unlink(wpath);

    // the gate waits twitch_gate_wait_ms after the release (a step clock found meanwhile wins); the start
    // stays the release: what fell in the wait is applied silently, later events on time
    twitch_gate_wait_ms = 500;
    snprintf(line, sizeof(line), "sq c\nsq e 100,%d,1 200,%d,0 900,%d,1 1000,%d,0\nsq go 0\n", DR1, DR1, DR1, DR1);
    ask(s, line);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 3500 go D/1/2/w.NX\n", (int)getpid()); fclose(wf);
    r0 = now_ms();
    int early = 0;
    g_down = -1;
    while(now_ms() < r0 + 1000) {
        polls(1);
        int t = (int)(now_ms() - r0);
        if((bytes_t[0] & (1 << DR1)) == 0) { if(t < 800) early = 1; else if(g_down < 0) g_down = t; }
    }
    printf("     gate wait: DR down at %d (want 900), early press %d\n", g_down, early);
    check("gate wait: nothing in the wait pressed, the next tap at release + 900", !early && g_down >= 895 && g_down <= 925);
    twitch_gate_wait_ms = 0;
    unlink(wpath);

    // the game timer (gametimer.h): an int ms counter in this process's .bss starts 400 ms after the release
    // (5 % fast, by frames of 16 ms); the shim finds it and presses at timer = event + timer lead.  The gate
    // lead is far off (8000): a press on the gate would come late
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 5000 wait D/1/2/t.NX\n", (int)getpid()); fclose(wf);
    snprintf(line, sizeof(line), "sq c\nsq e 1600,%d,1 1660,%d,0 2000,%d,1 2060,%d,0\nsq go 120 8000 i 300\n", DR1, DR1, C1, C1);
    ask(s, line);
    polls(20);
    fake_timer = 0;
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 5000 go D/1/2/t.NX\n", (int)getpid()); fclose(wf);
    r0 = now_ms();
    int t_down = -1, t_up = -1, t_c = -1;
    while(now_ms() < r0 + 3000) {
        long long e = now_ms() - r0 - 400;
        fake_timer = e > 0 ? (int32_t)((e * 105 / 100) / 16 * 16) : 0;
        polls(1);
        if(t_down < 0 && (bytes_t[0] & (1 << DR1)) == 0) t_down = fake_timer;
        if(t_down >= 0 && t_up < 0 && (bytes_t[0] & (1 << DR1)) != 0) t_up = fake_timer;
        if(t_c < 0 && (bytes_t[0] & (1 << C1)) == 0) t_c = fake_timer;
    }
    st = ask(s, "sq ?\n");
    printf("     game timer: DR down at %d, up at %d, C at %d (want 1900, 1960, 2300); %s", t_down, t_up, t_c, st);
    check("game timer: found, locked, source 3", strncmp(st, "sq 4 ", 5) == 0 && strstr(st, " 1 3 ") && strstr(st, " tm i ") &&
          strstr(st, " tm i 0x") && strstr(strstr(st, " tm i "), " 1 "));
    check("game timer: DR pressed when the timer reached 1600 + 300", t_down >= 1900 - 16 && t_down <= 1900);
    check("game timer: DR released at 1660 + 300", t_up >= 1960 - 16 && t_up <= 1960);
    check("game timer: C at 2000 + 300", t_c >= 2300 - 16 && t_c <= 2300);
    fake_timer = 0;                    // the stage is over: the timer back at 0 drops the sequence
    polls(5);
    st = ask(s, "sq ?\n");
    check("game timer back at 0: the sequence dropped", strncmp(st, "sq 0 0 ", 7) == 0);
    // the next stage: the address found is the hint, watched while the search waits, so a first note only
    // 450 ms into the timer (full search: ~600-900 ms) is pressed on the timer (the gate lead 8000 is far off)
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 5500 wait D/1/2/h.NX\n", (int)getpid()); fclose(wf);
    snprintf(line, sizeof(line), "sq c\nsq e 150,%d,1 210,%d,0\nsq go 120 8000 i 300\n", DR1, DR1);
    ask(s, line);
    polls(20);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 5500 go D/1/2/h.NX\n", (int)getpid()); fclose(wf);
    r0 = now_ms();
    t_down = -1;
    while(now_ms() < r0 + 1500) {
        long long e = now_ms() - r0 - 300;
        fake_timer = e > 0 ? (int32_t)((e * 105 / 100) / 16 * 16) : 0;
        polls(1);
        if(t_down < 0 && (bytes_t[0] & (1 << DR1)) == 0) t_down = fake_timer;
    }
    printf("     hint: DR down at timer %d (want 450)\n", t_down);
    check("hint: the second stage's timer locked within ~0.3 s, the early note pressed on it", t_down >= 450 - 16 && t_down <= 450);
    fake_timer = 0;
    polls(5);
    ask(s, "sq c\n");
    // a timer kind but no timer in memory: the gate still starts the sequence (fallback)
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 6000 wait D/1/2/u.NX\n", (int)getpid()); fclose(wf);
    snprintf(line, sizeof(line), "sq c\nsq e 300,%d,1 400,%d,0\nsq go 120 200 i 300\n", DR1, DR1);
    ask(s, line);
    polls(20);
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 6000 go D/1/2/u.NX\n", (int)getpid()); fclose(wf);
    r0 = now_ms();
    g_down = -1;
    while(now_ms() < r0 + 800) {
        polls(1);
        if(g_down < 0 && (bytes_t[0] & (1 << DR1)) == 0) g_down = (int)(now_ms() - r0);
    }
    printf("     no timer: DR down at %d (want 500 on the gate)\n", g_down);
    check("timer kind, no timer: the gate presses (release + 300 + gate lead 200)", g_down >= 495 && g_down <= 530);
    ask(s, "sq c\n");
    unlink(wpath);

    // a `d` press of the live pad page and the sequence add up (AND, active low)
    wf = fopen(wpath, "w"); fprintf(wf, "W1 %d 4000 go D/1/2/x.NX\n", (int)getpid()); fclose(wf);
    snprintf(line, sizeof(line), "d FFFFFFFE\nsq c\nsq e 0,%d,1 5000,%d,0\nsq go 0\n", C2, C2);
    ask(s, line);
    polls(30);
    check("d and sq together: UL1 (d) and C2 (sq)", (bytes_t[0] & 1) == 0 && (bytes_t[2] & (1 << (C2 - 16))) == 0);
    unlink(wpath);

    // the step clock: the fake judge struct in this process's memory, made after go (XX makes it at the
    // stage's load): after go the shim looks again every SC_RESCAN_ARMED_MS, not SC_RESCAN_MS
    snprintf(line, sizeof(line), "d FFFFFFFF\nsq c\nsq e 500,%d,1 560,%d,0 900,%d,1 960,%d,0\nsq go 120\n",
             DR1, DR1, C1, C1);
    ask(s, line);
    polls(50);
    fake_judge_init(75.0f);
    *fake_clock() = 0;
    long long f0 = now_ms();
    for(int i = 0; i < 1000 && !strstr(st = ask(s, "sq ?\n"), " sc 1 "); i++) polls(5);   // the scan thread
    printf("     struct made after go: found after %lld ms\n", now_ms() - f0);
    check("sq ?: the struct made after go found within 2 s", strstr(st, " sc 1 ") != NULL && now_ms() - f0 < 2000);
    long long g0 = now_ms();           // the stage starts: the clock runs from 0 (by frames of 16 ms)
    int pressed_at = -1, released_at = -1, c1_at = -1;
    while(now_ms() < g0 + 1100) {
        float clk = (float)((now_ms() - g0) / 16 * 16);
        *fake_clock() = clk;
        polls(1);
        if(pressed_at < 0 && (bytes_t[0] & (1 << DR1)) == 0) pressed_at = (int)clk;
        if(pressed_at >= 0 && released_at < 0 && (bytes_t[0] & (1 << DR1)) != 0) released_at = (int)clk;
        if(c1_at < 0 && (bytes_t[0] & (1 << C1)) == 0) c1_at = (int)clk;
    }
    printf("     step clock: DR down at %d, up at %d, C at %d (want 620, 680, 1020 - frame)\n", pressed_at, released_at, c1_at);
    check("DR pressed when the step clock reached 500 + 120", pressed_at >= 620 - 16 && pressed_at <= 620);
    check("DR released at 560 + 120", released_at >= 680 - 16 && released_at <= 680);
    check("C pressed at 900 + 120", c1_at >= 1020 - 16 && c1_at <= 1020);
    st = ask(s, "sq ?\n");
    check("sq ?: step source, locked, +0x68", strncmp(st, "sq 4 ", 5) == 0 && strstr(st, " 1 2 ") && strstr(st, " sc 1 0x68 1 ") != NULL);
    *fake_clock() = 0;                 // the stage ends (C1's release at 960 + 120 is still ahead): the sequence is dropped
    polls(5);
    st = ask(s, "sq ?\n");
    check("stage over (clock 0): the sequence dropped", strncmp(st, "sq 0 0 ", 7) == 0);
    // a late go on the step clock: the song already 3 s in
    snprintf(line, sizeof(line), "sq c\nsq e 3500,%d,1 3560,%d,0 100,%d,1 160,%d,0\n", DR1, DR1, C1, C1);
    ask(s, line);
    g0 = now_ms() - 3000;
    for(int i = 0; i < 20; i++) { *fake_clock() = (float)((now_ms() - g0) / 16 * 16); polls(1); }
    send(s, "sq go 120\n", 10, 0);
    pressed_at = -1; c1_at = -1;
    while(now_ms() < g0 + 3800) {
        float clk = (float)((now_ms() - g0) / 16 * 16);
        *fake_clock() = clk;
        polls(1);
        if(pressed_at < 0 && (bytes_t[0] & (1 << DR1)) == 0) pressed_at = (int)clk;
        if(c1_at < 0 && (bytes_t[0] & (1 << C1)) == 0) c1_at = (int)clk;
    }
    printf("     late step: DR down at %d (want 3620), C %d (past: never)\n", pressed_at, c1_at);
    check("late go on the step clock: DR at 3500 + 120, the past not pressed", pressed_at >= 3620 - 16 && pressed_at <= 3620 && c1_at < 0);
    *fake_clock() = 0;
    polls(5);
    fake_judge.regions = 0;            // (no struct for the rest)
    snprintf(line, sizeof(line), "sq c\nsq e 0,%d,1 50000,%d,0\n", C2, C2);
    ask(s, line);

    close(s);                          // the client (piuweb) went away
    polls(10);
    check("client gone: the sequence let go", (bytes_t[2] & (1 << (C2 - 16))) != 0 && bytes_t[0] == 0xFF);
    char wpath2[80];
    snprintf(wpath2, sizeof(wpath2), "/tmp/test_seqplay_gate.%d.wait", (int)getpid());
    unlink(wpath2);
    KeyHandler_Twitch_Exit();
}

int main(void) {
    logic_tests();
    stepclock_tests();
    gametimer_tests();
    port_tests();
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
