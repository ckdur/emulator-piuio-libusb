// Host test for the press sequence of the PIUIO shim (libusb/seqplay.c) and its
// `sq` commands on the remote-control port (libusb/twitch.c): the 3D autoplay's
// "follow live" mode (piu-3d-autoplay/docs/SPEC.md "Live follow").
//
//   gcc -std=gnu17 -Wall -I libusb -o /tmp/test_seqplay tests/test_seqplay.c libusb/seqplay.c libusb/twitch.c -lm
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

    close(s);                          // the client (piuweb) went away
    polls(10);
    check("client gone: the sequence let go", (bytes_t[2] & (1 << (C2 - 16))) != 0 && bytes_t[0] == 0xFF);
    KeyHandler_Twitch_Exit();
}

int main(void) {
    logic_tests();
    port_tests();
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
