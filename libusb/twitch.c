#ifndef _GNU_SOURCE
#define _GNU_SOURCE     // accept4
#endif
#include "piuio_emu.h"
#include "twitch.h"
#include "autoplay.h"
#include "seqplay.h"
#include "stepclock.h"
#include "gametimer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/types.h> 
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <math.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>

//char bytes_t[4];
//char bytes_tb[2];
char bytes_g[4];
char bytes_gb[2];
unsigned char bytes_gf[2] = {0xFF, 0xFF};
unsigned char bytes_gs[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
int HandleBuffer(int deploy_full);
void HandleRequest(int req);
unsigned long GetCurrentTime(void);

struct command_spec* comms = NULL;
int scomms = 0;
int cap_comms = 128;

int sockfd, newsockfd, portno;
socklen_t clilen;
char buffer[256];
struct sockaddr_in serv_addr, cli_addr;
int n;

/*static void check_comms_capacity(int size) {
  if(size < cap_comms) {
    cap_comms = (size/128 + 1) * 128;
    comms = (struct command_spec*)realloc(comms, sizeof(struct command_spec)*cap_comms);
  }
}*/

static void error(const char *msg)
{
  perror(msg);
  exit(1);
}

static pid_t twitch_pid = 0;        // the process that opened the port

void KeyHandler_Twitch_Init(void) {
	bytes_g[0] = 0xFF;
	bytes_g[1] = 0xFF;
	bytes_g[2] = 0xFF;
	bytes_g[3] = 0xFF;
	bytes_gb[0] = 0xFF;
	bytes_gb[1] = 0xFF;
	bytes_t[0] = 0xFF;
	bytes_t[1] = 0xFF;
	bytes_t[2] = 0xFF;
	bytes_t[3] = 0xFF;
	bytes_tb[0] = 0xFF;
	bytes_tb[1] = 0xFF;
	bytes_gf[0] = bytes_gf[1] = 0xFF;
	bytes_tf[0] = bytes_tf[1] = 0xFF;
	tlastchange = GetCurrentTime();
	
  //pthread_t server;
  
  comms = (struct command_spec*)malloc(sizeof(struct command_spec)*cap_comms);
  
  //if (pthread_mutex_init(&mutex, NULL) != 0) { 
  //  PRINTF("\n mutex init has failed for twitch server\n"); 
  //  return; 
  //} 

	//if(pthread_create(&server, NULL, runserver, NULL) != 0){
	//	puts("Could not create server twitch thread");
	//}
	
  twitch_pid = getpid();
  // close-on-exec: the helpers the games run must not keep the port open
  sockfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (sockfd < 0) 
    error("ERROR opening socket");

  int opt = 1;
  if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
    perror("setsockopt failed");
    close(sockfd);
    exit(EXIT_FAILURE);
  }
  
  const char *val;
  int net_port = 1025;

  if ((val = getenv("_PIUIOEMU_TWITCH_PORT"))) {
    net_port = atoi(val);
    if(net_port <= 0 || net_port >= 65536) net_port = 1025; 
  }

  // Put it non/blocking
  int flags = fcntl(sockfd, F_GETFL);
  fcntl(sockfd, F_SETFL, flags | O_NONBLOCK);
  
  bzero((char *) &serv_addr, sizeof(serv_addr));
  serv_addr.sin_family = AF_INET;
  /* Loopback only: the profile web of the cabinet (piuweb/live.py) is the
   * one watcher and shows the pads to the network itself; anything that may
   * press the pads stays off the network.  _PIUIOEMU_TWITCH_BIND=0.0.0.0
   * opens it again (desktop tests from another machine). */
  serv_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if ((val = getenv("_PIUIOEMU_TWITCH_BIND")) && inet_aton(val, &serv_addr.sin_addr) == 0)
    serv_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  serv_addr.sin_port = htons(net_port);
  if (bind(sockfd, (struct sockaddr *) &serv_addr,
          sizeof(serv_addr)) < 0) 
          error("ERROR on binding");
  listen(sockfd,5);
  PRINTF("Twitch server listening on %s:%d\n", inet_ntoa(serv_addr.sin_addr), net_port);
}

#define MAXBUF (1*1024*1024)
char buf[MAXBUF];
int siz = 0;

char isListen = 0;

/* Every reply to the remote-control client. The client may be gone at any
 * moment (the profile web's pages, a test tool that is killed, a reset
 * connection), and a plain send() to it raises SIGPIPE, whose default action
 * ends the game (IMPER-169: Phoenix died so). MSG_NOSIGNAL holds for this call
 * only; the game's own signal handling is not touched. The next recv() finds
 * the client gone and releases what it held. */
static void twitch_send(const char* msg) {
  if(newsockfd >= 0) send(newsockfd, msg, strlen(msg), MSG_NOSIGNAL);
}

void KeyHandler_Twitch_Exit(void) {
  /* In a forked child (its exit handlers can end up here) the sockets are
   * copies: a Q and a shutdown() would end the parent's client connection
   * (and with it autoplay). Only close the copies. */
  if(twitch_pid != 0 && getpid() != twitch_pid) {
    if(isListen && newsockfd >= 0) close(newsockfd);
    close(sockfd);
    newsockfd = -1;
    isListen = 0;
    return;
  }
  if(isListen || newsockfd >= 0) { 
    twitch_send("Q\n"); // Notify of exit
    shutdown(newsockfd, SHUT_RDWR);
    close(newsockfd); 
    newsockfd = -1; 
    isListen = 0;
  }
  close(sockfd);
}

/* Nothing pressed by the network client any more (it quit or vanished), and
 * no autoplay: the client that turned it on (the profile web's live pages,
 * IMPER-85) is the only one that may keep it on. */
static struct seqplay seqp;          /* `sq`: the 3D autoplay's press sequence (seqplay.h) */
static struct stepclock stepc;       /* ... timed on the game's own step clock (stepclock.h) */
static struct gametimer gtm;         /* ... or on the song timer of a gate game (gametimer.h) */
static long long mono_ms(void) {
  struct timespec tv;
  clock_gettime(CLOCK_MONOTONIC, &tv);
  return (long long)tv.tv_sec * 1000 + tv.tv_nsec / 1000000;
}

/* The song-load gate (menugl/gate3d.h), for games without a step clock (seqplay.h): the game's own
 * gate3d.wait line -> 0 none, 1 held, 2 released; *since = its wait, *at = CLOCK_MONOTONIC ms of the
 * file's last write (the release: the game rewrites the file when the gate opens).  Raw open / read
 * (the games' helpers hook open()). */
#define GATE_POLL_MS 20
/* The gate starts a sequence only this long after the release: a game with a step clock may make its
 * judge struct at the stage's load (XX), after the first scan missed it; its clock must win (the start
 * stays the release time, so a game without one loses nothing: its notes come >= lead_ms after it). */
#define GATE_WAIT_MS 2000
int twitch_gate_wait_ms = GATE_WAIT_MS;   /* (tests) */
static long long gate_check_ms = 0;
static int gate_read(long long* since, long long* at) {
  char path[300], b[256];
  const char* g = getenv("_PIUWEB_GATE_PATH");
  snprintf(path, sizeof(path), "%s.wait", (g && *g) ? g : "/tmp/piuweb/gate3d");
  int fd = (int)syscall(SYS_open, path, O_RDONLY | O_CLOEXEC, 0);
  if(fd < 0) return 0;
  long n = (long)syscall(SYS_read, fd, b, sizeof(b) - 1);
  struct stat st;
  int sok = fstat(fd, &st) == 0;
  syscall(SYS_close, fd);
  if(n <= 0) return 0;
  b[n] = 0;
  int r = seq_gate_state(b, (int)getpid(), since);
  if(r && sok) {
    struct timespec rt;
    clock_gettime(CLOCK_REALTIME, &rt);
    long long age = ((long long)rt.tv_sec - (long long)st.st_mtim.tv_sec) * 1000 +
                    ((long long)rt.tv_nsec - (long long)st.st_mtim.tv_nsec) / 1000000;
    if(age < 0) age = 0;
    *at = mono_ms() - age;
  } else *at = mono_ms();
  return r;
}

static void TwitchReleaseAll(void) {
  seq_clear(&seqp);
  sc_disarm(&stepc);
  gt_disarm(&gtm);
  bytes_g[0] = bytes_g[1] = bytes_g[2] = bytes_g[3] = 0xFF;
  bytes_gb[0] = bytes_gb[1] = 0xFF;
  bytes_gf[0] = bytes_gf[1] = 0xFF;
  memset(bytes_gs, 0xFF, sizeof(bytes_gs));
  auto_1 = -1;
  auto_2 = -1;
}

unsigned long tlastaccept = 0;
static void handle_socket(void){
  if(!isListen) {
    // Try to accept the connection
    clilen = sizeof(cli_addr);
    newsockfd = accept4(sockfd,
               (struct sockaddr *) &cli_addr,
               &clilen, SOCK_CLOEXEC);
    if (newsockfd < 0) {
      if(!(errno == EAGAIN || errno == EWOULDBLOCK)) {
        error("ERROR on accept");
      }
      //continue;
    }
    else {
      isListen = 1;
      tlastaccept = GetCurrentTime();
      return; // Let another iteration handle the socket
    }
  }
  
  else { // Is listening
    bzero(buffer,256);
    n = recv(newsockfd,buffer,255,MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        /* The client went away (closed, or the connection broke): let go of
         * whatever it was pressing and take the next client. */
        if (n < 0) perror("ERROR reading from socket");
        PRINTF("Twitch client gone, released\n");
        TwitchReleaseAll();
        isListen = 0;
        close(newsockfd);
        newsockfd = -1;
        siz = 0;
        return;
    }
    else {
#ifdef DIE_AFTER_X_SECONDS
      unsigned long t2 = GetCurrentTime();
      if((t2 - tlastaccept) > (DIE_AFTER_X_SECONDS*1000000))
      {
        PRINTF("Timeout\n");
        isListen = 0;
        close(newsockfd);
        return; // Try in the next iteration to do the accept
      }
#endif
    }
    
    if(buffer[0] == 'Q') {
      PRINTF("Quiting the client\n");
      TwitchReleaseAll();
      twitch_send("Q\n"); // Notify of exit
      isListen = 0;
      close(newsockfd);
      newsockfd = -1;   // the exit path must not write to a number the game reuses
      return; // Try in the next iteration to do the accept
    }
    
    int req;
    if(n > 0) {
      // Renew the time of last connection
      tlastaccept = GetCurrentTime();
      while((siz+n) >= MAXBUF) {
        req = HandleBuffer(1);
        HandleRequest(req);
      }
      memcpy(buf + siz, buffer, n);
      siz += n;
      //PRINTF("Here is the message (%d): %s\n", n, buffer);
      //n = write(newsockfd, "I got your message", 18);
      //if (n < 0) {
      //  error("ERROR writing to socket");
      //  break;
      //}
    }
    req = HandleBuffer(0);
    HandleRequest(req);
  }
}

static void RebaseBuffer(int index) {
  // It is possible that ask us to rebase beyond the size. In this case
  // Make it empty
  if(index >= siz) {
    siz = 0;
    buf[siz] = 0;
    return;
  }
  if(index <= 0) return; // Do nothing here
  for(int k = 0, l = index; l < siz; k++, l++) {
    buf[k] = buf[l];
  }
  siz -= index;
  buf[siz] = 0;
}

unsigned long GetCurrentTime(void)
{
  struct timespec tv;
  clock_gettime(CLOCK_MONOTONIC, &tv);
  return 1000000 * tv.tv_sec + tv.tv_nsec/1000;
}

double GetBeat(unsigned long t)
{
  return (double)(t-tlastchange) / 60000000.0 * fBPM ;
}

static double GetBeat2(unsigned long t, double BPM)
{
  return (double)(t) / 60000000.0 * BPM ;
}

/*static unsigned long GetTime(double b)
{
  if(b < 0) return 0;
  return (unsigned long) ((b) * 60000000.0 / fBPM );
}

static unsigned long GetTime2(double b, double BPM)
{
  if(b < 0) return 0;
  return (unsigned long) ((b) * 60000000.0 / BPM );
}*/

double GetCurrentBeat(void)
{
  unsigned long t = GetCurrentTime();
  return GetBeat(t);
}

unsigned long delay = 0;
int poll_change_lights = 0;
int poll_change_steps = 0;

int HandleBuffer(int deploy_full) {
  if(siz <= 0) return 0;
  //PRINTF("Entering: HandleBuffer\n");
  buf[siz] = 0; // To treat is as string
  char* bufaux = buf;
  char* bufend = buf + siz;
  int req = STATE_REQUEST_NONE;
  while(siz != 0) {
    char* f = strchr(bufaux, '\n');
    if(f == NULL) {
      // It ended?
      int remsiz = strlen(bufaux);
      if((bufaux+remsiz) >= bufend) {
        // Rebase at the last buffer, maybe transmission is not complete yet
        RebaseBuffer((int)(bufaux - buf));
        break;
      }
      else if(deploy_full) {
        // Drop the buffer
        siz = 0;
        buf[siz] = 0;
        PRINTF("WARN: Buffer dropped\n");
        break;
      }
    }
    else {
      // It found the \n, convert it to \0 and do the parsing
      (*f) = 0;
      //PRINTF("Command: %s\n", bufaux);
      char* f2 = bufaux;
      char* fs = bufaux;
      // Now, analyze the command
      
      while(1) {
        // Try to find the first space
        f2 = strchr(f2, ' ');
        if(f2 == NULL) f2 = f; // If there is no space, just take the command whole
        
        // Nullify the space, so we can treat it like a string
        (*f2) = 0;
        
        // Now, we have here an argument try to see what it is
        // Assume that they are already filtered
        //PRINTF("  Argument: %s\n", fs);
        
        // Common commands
        if(strcmp(fs, "delay")  == 0) {
          char* conv = f2+1;
          long k;
          int arg = sscanf(conv, "%ld", &k);
          if(arg == 1) {
            if(((long)delay + k*1000) <= 0) delay = 0;
            delay = (unsigned long)((long)delay + k*1000);
            if(delay > 30000000) delay = 30000000;
          }
          break;
        }

        /* `sq ...`: a press sequence the shim replays by itself (seqplay.h: c, e, go, ?) */
        if(strcmp(fs, "sq") == 0) {
          char reply[320];
          const char* a = f2 < f ? f2 + 1 : "";
          while(*a == ' ') a++;
          seq_command(&seqp, a, mono_ms(), reply, sizeof(reply));
          if(a[0] == 'c') { sc_disarm(&stepc); gt_disarm(&gtm); }
          else if(a[0] == 'g' && seqp.go) {
            sc_arm(&stepc); gate_check_ms = 0;
            gt_disarm(&gtm); gt_arm(&gtm, seqp.timer_kind);     /* the timer is searched at the next release */
          }
          if(a[0] == '?' && reply[0]) {          /* + the step clock's state */
            size_t l = strlen(reply);
            if(l && reply[l - 1] == '\n') reply[--l] = 0;
            sc_status(&stepc, reply + l, (int)(sizeof(reply) - l - 1));
            l = strlen(reply);
            gt_status(&gtm, reply + l, (int)(sizeof(reply) - l - 1));
            strcat(reply, "\n");
          }
          if(reply[0]) twitch_send(reply);
          break;
        }

        if(strcmp(fs, "req")  == 0) {
          char* conv = f2+1;
          int k;
          int arg = sscanf(conv, "%d", &k);
          /* every request of the buffer is answered, in order: a client that
           * sends "req 9\nreq 12\n" in one packet must not lose the first */
          if(arg == 1 && k > STATE_REQUEST_NONE && k < STATE_REQUEST_END) {
            HandleRequest(k);
          }
          break;
        }

        if(strcmp(fs, "d") == 0) {
          uint32_t st;
          char* conv = f2+1;
          int arg = sscanf(conv, "%x", &st);
          if(arg == 1) {
            uint32_t* pt_g = (uint32_t*)bytes_g;
            (*pt_g) = st;
          }
          break;
        }

        /* `e <p1> <p2>`: single sensors. Each word is active low, byte k =
         * sensor k of the five panels (bits 0-4 UL UR C DL DR), the layout of
         * the `s` report; `d` presses all four sensors of a panel at once. */
        if(strcmp(fs, "e") == 0) {
          uint32_t a1, a2;
          char* conv = f2+1;
          if(sscanf(conv, "%x %x", &a1, &a2) == 2) {
            for(int k = 0; k < 4; k++) {
              bytes_gs[k] = (a1 >> (8*k)) & 0xFF;
              bytes_gs[4+k] = (a2 >> (8*k)) & 0xFF;
            }
          }
          break;
        }

        /* `b <hex>`: the front buttons as a button board has them, active
         * low: bit 0 red, 1 left, 2 right, 3 green, bits 4-7 the same for
         * P2. One red per player: an LXIO game gets UL+UR from it. */
        if(strcmp(fs, "b") == 0) {
          uint32_t st;
          char* conv = f2+1;
          int arg = sscanf(conv, "%x", &st);
          if(arg == 1) {
            uint16_t* pt_gb = (uint16_t*)bytes_gb;
            (*pt_gb) = (uint16_t)st;
          }
          break;
        }

        /* `f <hex>`: the front buttons as an LXIO has them, active low:
         * bits 0-4 UL UR C DL DR of P1, bits 8-12 of P2. UL and UR are
         * separate buttons here (IMPER-113); a button-board game takes
         * either as its red. */
        if(strcmp(fs, "f") == 0) {
          uint32_t st;
          char* conv = f2+1;
          int arg = sscanf(conv, "%x", &st);
          if(arg == 1) {
            bytes_gf[0] = st & 0xFF;
            bytes_gf[1] = (st >> 8) & 0xFF;
          }
          break;
        }
        
        // Try to put the search pointer afterwards;
        f2++;
        fs = f2;
        if(f2 >= f) break; // Nothing more to see here
      }

      bufaux = f + 1;
      if(bufaux >= bufend) {
        // Just drop it, nothing else to see here
        siz = 0;
        buf[siz] = 0;
        break;
      }
    }
  }
  //PRINTF("Current state of the buf: %s\n", buf);
  return req;
}

static void OnUpdateBPM(unsigned long bef, double bBPM) {
  // In this function, we want to update the beat of all the stuff, as the reference updated
  
  double beats = GetBeat2(tlastchange - bef, bBPM);
  (void)beats;
  PRINTF("The number of beats to update: %g\n", beats);

  // NOTE: Here was a procedure to change all beats. It does not exist anymore
}

void KeyHandler_Twitch_Poll(void) {
  KeyHandler_Twitch_UpdateLights(bytes_l);
  
  bytes_t[0] = bytes_g[0];
  bytes_t[1] = bytes_g[1];
  bytes_t[2] = bytes_g[2];
  bytes_t[3] = bytes_g[3];
  bytes_tb[0] = bytes_gb[0];
  bytes_tb[1] = bytes_gb[1];
  bytes_tf[0] = bytes_gf[0];
  bytes_tf[1] = bytes_gf[1];
  memcpy(bytes_ts, bytes_gs, sizeof(bytes_ts));
  {
    /* the sequence (seqplay.h): after go, on the game's own step clock, else (no step clock in this game)
     * from the song-load gate's opening; nothing from the web server times it */
    long long now = mono_ms();
    int64_t step = 0;
    uint32_t sw = 0xFFFFFFFFu;
    int r = sc_poll(&stepc, now, seqp.n > 0, &step);
    if(r == SC_END) {                      /* the stage is over: its sequence goes */
      seq_clear(&seqp);
    } else if(r == SC_SONG && seqp.go) {
      seqp.src = SEQ_SRC_STEP;
      seqp.frames_ok = 1;                  /* the clock moves once a frame: each press / release spans a frame */
      seqp.frame = stepc.frames;
      sw = seq_step_song(&seqp, step - seqp.lead_ms, SEQ_SRC_STEP);
    } else if(seqp.go && seqp.src != SEQ_SRC_STEP && (sc_noclock(&stepc) || seqp.src != SEQ_SRC_NONE)) {
      /* (a source taken stays until its end: a struct-like block found later, NX1 after a failed stage,
         must not freeze the game timer or the gate; a running step clock still wins above) */
      if(now - gate_check_ms >= (seqp.src != SEQ_SRC_NONE ? 250 : GATE_POLL_MS)) {
        long long since = 0, at = 0;
        int g = gate_read(&since, &at);
        gate_check_ms = now;
        if(seqp.src == SEQ_SRC_NONE && g == 2) {           /* released (also before go) */
          if(seqp.timer_kind) gt_begin(&gtm, at, now);     /* the game timer's search starts at the release */
          if(now - at >= twitch_gate_wait_ms) { seqp.src = SEQ_SRC_GATE; seqp.t0_ms = at; seqp.gate_since = since; }
          else if(seqp.gate_since == 0) seqp.gate_since = since;
        } else if(seqp.src != SEQ_SRC_NONE && g == 1 && since != seqp.gate_since) {
          seq_clear(&seqp);                                /* the next stage is held: this one is over */
        }
      }
      if(seqp.go && seqp.timer_kind) {                     /* the game timer (gametimer.h), once found and running */
        int64_t tms = 0;
        int tr = gt_poll(&gtm, now, &tms);
        if(tr == GT_R_END) seq_clear(&seqp);
        else if(tr == GT_R_SONG) {
          seqp.src = SEQ_SRC_TIMER;
          seqp.frames_ok = gtm.moves_1s > 0 && gtm.moves_1s <= 90;   /* a frame timer: each change spans frames */
          seqp.frame = gtm.moves;
          sw = seq_step_song(&seqp, tms - seqp.timer_lead_ms, SEQ_SRC_TIMER);
        }
      }
      if(seqp.go && seqp.src == SEQ_SRC_GATE) {
        seqp.frames_ok = 0;
        sw = seq_step_song(&seqp, now - seqp.t0_ms - seqp.gate_lead_ms, SEQ_SRC_GATE);
      }
    }
    if(seqp.n == 0) { sc_disarm(&stepc); gt_disarm(&gtm); }
    if(sw != 0xFFFFFFFFu)
      for(int k = 0; k < 4; k++) bytes_t[k] &= (unsigned char)(sw >> (8 * k));
  }
  unsigned long time = GetCurrentTime();
  
  handle_socket();

#define MAX_PROCS 128
  int expired[MAX_PROCS];
  int count = 0;
  
  // Explore all the commands for now
  for(int i = 0; i < scomms; i++) {
    if(time >= comms[i].time) {
      bytes_t[0] &= comms[i].p1;
      bytes_t[2] &= comms[i].p2;
      bytes_t[1] &= comms[i].s1;
      bytes_t[3] &= comms[i].s2;
      // Mark as expired only if the hold is not vigent
      if(comms[i].isHold) {
        if(time <= comms[i].timeEnd) {
          continue;
        }
      }
      expired[count] = i;
      count++;
      if(count >= MAX_PROCS) break; // Process no more
    }
  }
  // Erase all the commands expired
  if(count > 0) {
    int ie = 0;
    int dest = 0;
    //PRINTF("Count = %d\n", count);
    for(int i = 0; i < scomms; i++) {
      if(expired[ie] != i)
      {
        if(dest != i) { // A little performance
          memcpy(&comms[dest], &comms[i], sizeof(struct command_spec));
          //PRINTF("Source: %d, Destination: %d\n", i, dest);
        }
        dest++;
      }
      else { 
        ie++;
      }
    }
    scomms -= count;
  }
}

double fBPM = 120.0; // Assumed from the beginning
unsigned long tlastchange = 0;
char L1P = 0 ;
char L2P = 0 ;
char L3P = 0 ;
char L4P = 0 ;
char L5P = 0 ;
#define SAMPLES 5
char sensed = 0;
unsigned long tlast[SAMPLES] = {0, 0, 0, 0, 0};
#define TOLERANCE 0.05 // From 0 to 1 (0 to 100%)
void KeyHandler_Twitch_UpdateLights(unsigned char* bytes) {
  
  // Subprogram to detect the BPM and the delay of a song
  
  // Extract the light status
  char L1 = (bytes[2] & 0x80) ? 1:0 ;
  char L2 = (bytes[3] & 0x01) ? 1:0 ;
  char L3 = (bytes[3] & 0x04) ? 1:0 ;
  char L4 = (bytes[3] & 0x02) ? 1:0 ;
  char L5 = (bytes[1] & 0x04) ? 1:0 ;
  
  // Lights rise?
  char L1R = (!L1P && L1) ;
  char L2R = (!L2P && L2) ;
  char L3R = (!L3P && L3) ;
  char L4R = (!L4P && L4) ;
  char L5R = (!L5P && L5) ;
  
  if(L1R || L2R || L3R || L4R || L5R) {
    // Any light just rised. 
    // This is going to be a beat marker
    unsigned long t = GetCurrentTime();
    
    // This is the first time sensed?
    for(int i = SAMPLES-2; i >= 0; i--)
      tlast[i+1] = tlast[i];
    tlast[0] = t;
    if(sensed < SAMPLES) {
      sensed++;
      L1P = L1 ;  L2P = L2 ;  L3P = L3 ;  L4P = L4 ;  L5P = L5 ;
      return;
    }
    
    // Sense the BPM here and see if matches (or a power-of-two equivalent)
    double decBPM = 0.0;
    int count = 0;
    for(int i = 0; i < (SAMPLES-1); i++) {
      // 1/us (1000000 us / 1 s) (60 s / 1 m) = 1/m (or BPM) 
      double dBPM = 60000000.0/(double)(tlast[i] - tlast[i+1]);
      if(dBPM > 0.0) {
        double exp = round(log(fBPM/dBPM)/log(2.0));
        double cBPM = dBPM*pow(2.0, exp); // Co-related BPM
        decBPM += cBPM;
        count++;
      }
    }
    decBPM /= (double)count; 
    
    // We need to avoid that BPM is negative or zero
    if(decBPM > 0.0) {
      // The objective is to get a correlation between the current BPM
      
      // Get the log2 of the detected BPM divided by the current BPM, also round it
      double exp = round(log(fBPM/decBPM)/log(2.0));
      
      // So, lets see if there is a correlation
      double cBPM = decBPM*pow(2.0, exp); // Co-related BPM
      double diff = abs(cBPM - fBPM) / fBPM;
      if(diff > TOLERANCE) {
        // The tolerance test didnt pass. 
        // That means that there is a change of BPM.
        // Careful, this does not detect slow parts obviusly
        while(cBPM > 400.0) // I mean, there is no such song at 400 BPM or more
          cBPM /= 2.0;
        while(cBPM < 80.0) // The slowest BPM in PIU is 80
          cBPM *= 2.0;
        PRINTF("BPM change: %g -> %g (%g), exp=%g, diff=%g\n", fBPM, cBPM, decBPM, exp, diff);
        unsigned long bef = tlastchange;
        double bBPM = fBPM;
        fBPM = cBPM;
        tlastchange = t;
        OnUpdateBPM(bef, bBPM);
      }
    }
  }
  
  
  L1P = L1 ;  L2P = L2 ;  L3P = L3 ;  L4P = L4 ;  L5P = L5 ;
}

unsigned char bytes_f_prev[16] = { // As LX
    0xFF, 0xFF, 0xFF, 0xFF, // Sensor status 1P
    0xFF, 0xFF, 0xFF, 0xFF, // Sensor status 2P
    0xFF, 0xFF, // Coins, service
    0xFF, 0xFF, // Frontal buttons in LX mode
    0xFF, 0xFF, 0xFF, 0xFF}; // Probably unused
unsigned char bytes_l_prev[16] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

void HandleRequest(int req) {
  char msg[256] = "";
  if(req == STATE_REQUEST_LIGHTS) {
    int p1[5] = {
      (bytes_l[0] & 0x4) ? 1:0, 
      (bytes_l[0] & 0x8) ? 1:0, 
      (bytes_l[0] & 0x10) ? 1:0, 
      (bytes_l[0] & 0x20) ? 1:0, 
      (bytes_l[0] & 0x40) ? 1:0};
    int p2[5] = {
      (bytes_l[2] & 0x4) ? 1:0, 
      (bytes_l[2] & 0x8) ? 1:0, 
      (bytes_l[2] & 0x10) ? 1:0, 
      (bytes_l[2] & 0x20) ? 1:0, 
      (bytes_l[2] & 0x40) ? 1:0};

    // L2(clone): bytes_l[3] & 0x04
    // L1:        bytes_l[2] & 0x80
    // Neon:      bytes_l[1] & 0x04
    // L1(clone): bytes_l[3] & 0x01
    // L2:        bytes_l[3] & 0x02

    int l2c  = (bytes_l[3] & 0x04) ? 1:0 ;
    int l1   = (bytes_l[2] & 0x80) ? 1:0 ;
    int neon = (bytes_l[1] & 0x04) ? 1:0 ;
    int l1c  = (bytes_l[3] & 0x01) ? 1:0 ;
    int l2   = (bytes_l[3] & 0x02) ? 1:0 ;

    snprintf(msg, sizeof(msg), "%d%d%d%d%d %d%d%d%d%d %d%d%d%d%d\n", 
      p1[0], p1[1], p1[2], p1[3], p1[4], 
      p2[0], p2[1], p2[2], p2[3], p2[4], 
      l2c, l1, neon, l1c, l2);

    twitch_send(msg);
    //PRINTF("Sent the light status\n");
  }
  if(req == STATE_REQUEST_LIGHTS_RAW) {
    snprintf(msg, sizeof(msg), "%.2x%.2x%.2x%.2x\n", 
      bytes_l[3], bytes_l[2], bytes_l[1], bytes_l[0]);

    twitch_send(msg);
    //PRINTF("Sent the light raw status\n");
  }
  if(req == STATE_REQUEST_STEP) {
    unsigned char p1r = bytes_f[0] & bytes_f[1] & bytes_f[2] & bytes_f[3];
    unsigned char p2r = bytes_f[4] & bytes_f[5] & bytes_f[6] & bytes_f[7];
    int p1[5] = {
      (p1r & 0x1) ? 1:0, 
      (p1r & 0x2) ? 1:0, 
      (p1r & 0x4) ? 1:0, 
      (p1r & 0x8) ? 1:0, 
      (p1r & 0x10) ? 1:0};
    int p2[5] = {
      (p2r & 0x1) ? 1:0, 
      (p2r & 0x2) ? 1:0, 
      (p2r & 0x4) ? 1:0, 
      (p2r & 0x8) ? 1:0, 
      (p2r & 0x10) ? 1:0};

    /* Third group, in this order (the order is the wire format and stays):
     * TEST, coin 1, SERVICE, clear, coin 2. 0x02 is TEST and 0x40 SERVICE
     * (piuio_input.h, mk5emu); the names here used to be the other way
     * round (IMPER-115). Always the buttons themselves, also for a game
     * that reads them swapped (_PIUIOEMU_SWAP_TEST_SERVICE). */
    int test = (bytes_f[8] & 0x02) ? 1:0;
    int coin1 = (bytes_f[8] & 0x04) ? 1:0;
    int service = (bytes_f[8] & 0x40) ? 1:0;
    int clear = (bytes_f[8] & 0x80) ? 1:0;
    int coin2 = (bytes_f[9] & 0x04) ? 1:0;

    snprintf(msg, sizeof(msg), "%d%d%d%d%d %d%d%d%d%d %d%d%d%d%d\n", 
      p1[0], p1[1], p1[2], p1[3], p1[4], 
      p2[0], p2[1], p2[2], p2[3], p2[4], 
      test, coin1, service, clear, coin2);

    twitch_send(msg);
    //PRINTF("Sent the step status\n");
  }
  if(req == STATE_REQUEST_STEP_RAW) {
    snprintf(msg, sizeof(msg), "%.2x%.2x%.2x%.2x %.2x%.2x%.2x%.2x %.2x%.2x%.2x%.2x\n", 
      bytes_f[3], bytes_f[2], bytes_f[1], bytes_f[0],
      bytes_f[7], bytes_f[6], bytes_f[5], bytes_f[4],
      bytes_f[11], bytes_f[10], bytes_f[9], bytes_f[8]);

    twitch_send(msg);
    //PRINTF("Sent the step raw status\n");
  }
  if(req == STATE_REQUEST_LIGHTS_RECURRENT) {
    poll_change_lights = 1;
    twitch_send("ok\n");
  }
  if(req == STATE_REQUEST_LIGHTS_RECURRENT_OFF) {
    poll_change_lights = 0;
    twitch_send("off\n");
  }
  if(req == STATE_REQUEST_STEP_RECURRENT) {
    poll_change_steps = 1;
    twitch_send("ok\n");
  }
  if(req == STATE_REQUEST_STEP_RECURRENT_OFF) {
    poll_change_steps = 0;
    twitch_send("off\n");
  }
  if(req == STATE_AUTOPLAY_ON) {
    auto_1 = 0;
    auto_2 = 0;
    twitch_send("ok\n");
  }
  if(req == STATE_AUTOPLAY_OFF) {
    auto_1 = -1;
    auto_2 = -1;
    twitch_send("off\n");
  }
  /* `a <available> <on>`: does this game have an autoplay the shim can
   * switch (autoplay.c found its flag), and is it on now. */
  if(req == STATE_GET_AUTOPLAY) {
    snprintf(msg, sizeof(msg), "a %d %d\n", auto_available ? 1 : 0,
      (auto_1 != -1 || auto_2 != -1) ? 1 : 0);
    twitch_send(msg);
  }
  if(req == STATE_GET_GAME_NAME) {
    snprintf(msg, sizeof(msg), "%s,%s\n", 
      game_name, game_ver);

    twitch_send(msg);
    //PRINTF("Sent the step raw status\n");
  }

  unsigned char bytes_l_next[16];  
  memcpy(bytes_l_next, bytes_l, sizeof(bytes_l));
  bytes_l_next[0] &= 0xFC;
  bytes_l_next[2] &= 0xFC;
  if(poll_change_lights && memcmp(bytes_l_prev, bytes_l_next, sizeof(bytes_l)) != 0) {
    snprintf(msg, sizeof(msg), "l %.2x%.2x%.2x%.2x\n", 
      bytes_l_next[3], bytes_l_next[2], bytes_l_next[1], bytes_l_next[0]);

    twitch_send(msg);
  }

  if(poll_change_steps && memcmp(bytes_f_prev, bytes_f, sizeof(bytes_f)) != 0) {
    snprintf(msg, sizeof(msg), "s %.2x%.2x%.2x%.2x %.2x%.2x%.2x%.2x %.2x%.2x%.2x%.2x\n", 
      bytes_f[3], bytes_f[2], bytes_f[1], bytes_f[0],
      bytes_f[7], bytes_f[6], bytes_f[5], bytes_f[4],
      bytes_f[11], bytes_f[10], bytes_f[9], bytes_f[8]);

    twitch_send(msg);
  }
  memcpy(bytes_f_prev, bytes_f, sizeof(bytes_f));
  memcpy(bytes_l_prev, bytes_l_next, sizeof(bytes_l));
}
