// Host test for the press sequence of the PIUIO shim (libusb/seqplay.c) and its
// `sq` commands on the remote-control port (libusb/twitch.c): the 3D autoplay's
// "follow live" mode (piu-3d-autoplay/docs/SPEC.md "Live follow").
//
//   gcc -std=gnu17 -Wall -I libusb -o /tmp/test_seqplay tests/test_seqplay.c libusb/seqplay.c libusb/stepclock.c libusb/twitch.c -lm -lpthread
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

static void logic_tests(void) {
    seq_clear(&S);
    check("empty, not anchored: nothing held", seq_step(&S, 1000) == 0xFFFFFFFFu);
    check("coin bit refused", seq_add(&S, 0, 10, 1) == -1);
    check("TEST bit refused", seq_add(&S, 0, 9, 1) == -1);
    check("P1 C accepted", seq_add(&S, 1000, C1, 1) == 0);
    seq_add(&S, 1060, C1, 0);
    seq_add(&S, 1000, C2, 1);          // P2 C at the same time
    seq_add(&S, 1060, C2, 0);
    seq_add(&S, 2000, UL1, 1);         // a hold
    seq_add(&S, 3000, UL1, 0);
    check("not anchored: nothing pressed", seq_step(&S, 5000) == 0xFFFFFFFFu);

    seq_anchor(&S, 10000);             // song time 0 at mono 10000 ms
    check("before the first event: nothing", seq_step(&S, 10999) == 0xFFFFFFFFu);
    uint32_t w = seq_step(&S, 11000);
    check("at 1000 ms: P1 C and P2 C down", down(w, C1) && down(w, C2) && !down(w, UL1));
    w = seq_step(&S, 11030);
    check("still down at 1030", down(w, C1) && down(w, C2));
    w = seq_step(&S, 11060);
    check("released at 1060", !down(w, C1) && !down(w, C2));
    w = seq_step(&S, 12500);
    check("hold: UL down at 2500", down(w, UL1));
    w = seq_step(&S, 13001);
    check("hold released after 3000", !down(w, UL1));

    // a tap whose down and up fall in one poll: down this poll, up the next
    seq_clear(&S);
    seq_add(&S, 100, DR1, 1);
    seq_add(&S, 110, DR1, 0);
    seq_add(&S, 500, DR1, 1);
    seq_add(&S, 540, DR1, 0);
    seq_anchor(&S, 0);
    check("poll before: nothing", seq_step(&S, 50) == 0xFFFFFFFFu);
    w = seq_step(&S, 120);             // both due: the game must still see the tap
    check("short tap in one poll: down", down(w, DR1));
    w = seq_step(&S, 121);
    check("short tap: up on the next poll", !down(w, DR1));

    // an anchor in the past: the past is applied silently, not as a burst of taps
    seq_clear(&S);
    for(int i = 0; i < 50; i++) { seq_add(&S, i * 100, C1, 1); seq_add(&S, i * 100 + 50, C1, 0); }
    seq_add(&S, 10000, UL1, 1);        // a long hold that started in the past
    seq_add(&S, 20000, UL1, 0);
    seq_anchor(&S, 100000);
    w = seq_step(&S, 100000 + 15000);  // joined at song 15 s
    check("late anchor: the hold that started before is held", down(w, UL1));
    check("late anchor: no old tap pressed", !down(w, C1));
    char out[200];
    seq_command(&S, "?", 115000, out, sizeof(out));
    check("late anchor: index past the old taps", strncmp(out, "sq 102 101 1 100000 0 115000 ", 29) == 0);

    // offset: + = later
    seq_clear(&S);
    seq_add(&S, 1000, C1, 1);
    seq_add(&S, 1100, C1, 0);
    seq_anchor(&S, 0);
    seq_offset(&S, 40);
    check("offset +40: not yet at 1020", !down(seq_step(&S, 1020), C1));
    check("offset +40: down at 1040", down(seq_step(&S, 1040), C1));
    seq_offset(&S, 99999);
    check("offset clamped", S.offset_ms == SEQ_OFFSET_MAX);
    seq_offset(&S, 0);

    // the tail: the sequence clears itself SEQ_TAIL_MS after its last event
    seq_step(&S, 1200);
    check("after the last event, within the tail: still loaded", S.n == 2);
    seq_step(&S, 1100 + SEQ_TAIL_MS + 1);
    check("after the tail: cleared", S.n == 0 && !S.anchored);

    // unsorted input is sorted at the anchor (stable at equal times)
    seq_clear(&S);
    seq_add(&S, 300, C1, 1);
    seq_add(&S, 100, UL1, 1);
    seq_add(&S, 200, UL1, 0);
    seq_add(&S, 400, C1, 0);
    seq_anchor(&S, 0);
    check("unsorted: UL at 150", down(seq_step(&S, 150), UL1));
    w = seq_step(&S, 350);
    check("unsorted: C at 350, UL up", down(w, C1) && !down(w, UL1));

    // the wire parser
    seq_clear(&S);
    seq_command(&S, "e 1000,2,1 1060,2,0 -500,0,1 -400,0,0 junk", 0, out, sizeof(out));
    check("sq e: four events (negative times too)", S.n == 4);
    seq_command(&S, "e 0,10,1", 0, out, sizeof(out));
    check("sq e: a coin is dropped", S.n == 4);
    seq_command(&S, "a 5000", 0, out, sizeof(out));
    check("sq a: anchored", S.anchored && S.anchor_ms == 5000);
    seq_command(&S, "o -25", 0, out, sizeof(out));
    check("sq o: offset", S.offset_ms == -25);
    seq_command(&S, "c", 0, out, sizeof(out));
    check("sq c: cleared, offset kept", S.n == 0 && !S.anchored && S.offset_ms == -25);

    // The PIUIO bytes every PIUIO game reads, the MK3 / MK5 ports (src/platform/piuio_decode.h: byte 0 P1 and
    // byte 2 P2, bits 0..4 UL UR C DL DR, active low) and the older / newer games alike: each of the ten
    // panels lands on its own bit of byte 0 or 2 and nothing reaches TEST / COIN / SERVICE (bytes 1, 3)
    static const int panels[10] = {0, 1, 2, 3, 4, 16, 17, 18, 19, 20};
    int ok = 1;
    for(int i = 0; i < 10; i++) {
        seq_clear(&S);
        seq_add(&S, 0, panels[i], 1);
        seq_anchor(&S, 0);
        uint32_t w = seq_step(&S, 10);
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
    check("sc_match: regions != 4 refused", !sc_match(bad));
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

    // the lock (sc_feed): lead 120 ms
    memset(&C, 0, sizeof(C));
    sc_command(&C, " 120 0x68");
    check("sq s: enabled, lead, offset hint", C.enabled && C.lead_ms == 120 && C.off_hint == 0x68 && C.off == 0x68);
    int64_t song = 0;
    check("not armed: nothing", sc_feed(&C, 1000, 1, 500, SC_HOST_NONE, &song) == SC_NONE);
    sc_arm(&C);
    check("armed, clock at 0 (stage held): nothing", sc_feed(&C, 2000, 1, 0, SC_HOST_NONE, &song) == SC_NONE && C.zero_seen);
    check("first move: running, new stage: locked", sc_feed(&C, 3016, 1, 16, SC_HOST_NONE, &song) == SC_SONG && C.locked);
    check("song = clock - lead", song == 16 - 120);
    check("between frames: extrapolated", sc_feed(&C, 3026, 1, 16, SC_HOST_NONE, &song) == SC_SONG && song == 16 + 10 - 120);
    check("extrapolation capped", sc_feed(&C, 3200, 1, 16, SC_HOST_NONE, &song) == SC_SONG && song == 16 + SC_EXTRAP_MS - 120);
    check("+42 ms jump followed", sc_feed(&C, 3210, 1, 16 + 42 + 194, SC_HOST_NONE, &song) == SC_SONG && song == 252 - 120);
    check("a host anchor far off does not move it", sc_feed(&C, 3220, 1, 260, 5000, &song) == SC_SONG && song == 260 - 120);
    check("clock back at 0: the stage ended", sc_feed(&C, 9000, 1, 0, SC_HOST_NONE, &song) == SC_END && !C.locked);
    check("after the end: not armed", sc_feed(&C, 9100, 1, 30, SC_HOST_NONE, &song) == SC_NONE);
    // a stale clock that does not run is never locked
    sc_disarm(&C); sc_arm(&C);
    check("armed on a frozen clock: nothing", sc_feed(&C, 10000, 1, 900, SC_HOST_NONE, &song) == SC_NONE &&
          sc_feed(&C, 10500, 1, 900, SC_HOST_NONE, &song) == SC_NONE);
    // a clock already far into a song (the sequence came late): only with the server's anchor
    sc_disarm(&C); sc_arm(&C);
    sc_feed(&C, 20000, 1, 30000, SC_HOST_NONE, &song);
    check("late, running, no anchor: no lock", sc_feed(&C, 20016, 1, 30016, SC_HOST_NONE, &song) == SC_NONE);
    check("late, the anchor 3 s off: no lock", sc_feed(&C, 20032, 1, 30032, 30032 - 120 - 3000, &song) == SC_NONE);
    check("late, the anchor agrees: locked", sc_feed(&C, 20048, 1, 30048, 30048 - 120 + 400, &song) == SC_SONG && song == 30048 - 120);
    check("a jump back: another stage", sc_feed(&C, 20064, 1, 2000, SC_HOST_NONE, &song) == SC_END);
    check("struct gone: no lock", (sc_arm(&C), sc_feed(&C, 30000, 0, 0, SC_HOST_NONE, &song)) == SC_NONE && !C.locked);
    sc_command(&C, " -");
    check("sq s -: off", !C.enabled);

    // seq_step_song: the sequence on the step clock, a source change catches up silently
    seq_clear(&S);
    seq_add(&S, 100, C1, 1); seq_add(&S, 160, C1, 0);
    seq_add(&S, 1000, UL1, 1); seq_add(&S, 1060, UL1, 0);
    check("step source, before: nothing", seq_step_song(&S, 50, SEQ_SRC_STEP) == 0xFFFFFFFFu);
    check("step source: pressed at 100", down(seq_step_song(&S, 100, SEQ_SRC_STEP), C1));
    seq_anchor(&S, 0);                 // a server anchor afterwards: recorded, the playback stays
    check("an anchor under the step clock keeps the index", S.idx == 1 && S.anchored);
    check("step source: released at 160", !down(seq_step_song(&S, 170, SEQ_SRC_STEP), C1));
    seq_offset(&S, 40);
    check("offset on the step clock: + = later", !down(seq_step_song(&S, 1020, SEQ_SRC_STEP), UL1) &&
          down(seq_step_song(&S, 1040, SEQ_SRC_STEP), UL1));
    seq_offset(&S, 0);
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
    check("sq ?: 200 events loaded, not anchored", strncmp(st, "sq 200 0 0 ", 11) == 0);

    long long t0 = now_ms();
    snprintf(line, sizeof(line), "sq e 300,%d,1 400,%d,0\nsq a %lld\n", DR1, DR1, t0);   // DR at 300 ms from now
    ask(s, line);                      // (~20 ms of polls)
    check("anchored, nothing pressed yet", (bytes_t[0] & (1 << DR1)) != 0);
    while(now_ms() < t0 + 320) polls(1);
    check("DR pressed by the shim's own clock at ~300 ms", (bytes_t[0] & (1 << DR1)) == 0);
    while(now_ms() < t0 + 420) polls(1);
    check("DR released at ~400 ms", (bytes_t[0] & (1 << DR1)) != 0);

    // a `d` press of the live pad page and the sequence add up (AND, active low)
    snprintf(line, sizeof(line), "d FFFFFFFE\nsq c\nsq e 0,%d,1 5000,%d,0\nsq a %lld\n", C2, C2, now_ms());
    ask(s, line);
    polls(3);
    check("d and sq together: UL1 (d) and C2 (sq)", (bytes_t[0] & 1) == 0 && (bytes_t[2] & (1 << (C2 - 16))) == 0);

    // the anchor inside the game: `sq s` finds the fake judge struct in this process's memory and presses
    // by its clock; the server's anchor is far off (2 s) and must not matter
    fake_judge_init(75.0f);
    *fake_clock() = 0;
    snprintf(line, sizeof(line), "d FFFFFFFF\nsq c\nsq s 120 0x68\nsq e 500,%d,1 560,%d,0 900,%d,1 960,%d,0\nsq a %lld\n",
             DR1, DR1, C1, C1, now_ms() + 2000);
    ask(s, line);
    for(int i = 0; i < 100 && !strstr(st = ask(s, "sq ?\n"), " sc 1 0 0x68 1 "); i++) polls(5);   // the scan thread
    check("sq ?: the struct found, clock +0x68", strstr(st, " sc 1 0 0x68 1 ") != NULL);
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
    check("sq ?: locked", strstr(st, " sc 1 1 0x68 1 ") != NULL);
    *fake_clock() = 0;                 // the stage ends (C1's release at 960 + 120 is still ahead): the sequence is dropped
    polls(5);
    st = ask(s, "sq ?\n");
    check("stage over (clock 0): the sequence dropped", strncmp(st, "sq 0 0 ", 7) == 0);
    fake_judge.regions = 0;            // (no struct for the rest)

    close(s);                          // the client (piuweb) went away
    polls(10);
    check("client gone: the sequence let go", (bytes_t[2] & (1 << (C2 - 16))) != 0 && bytes_t[0] == 0xFF);
    KeyHandler_Twitch_Exit();
}

int main(void) {
    logic_tests();
    stepclock_tests();
    port_tests();
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
