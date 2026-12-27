#define _GNU_SOURCE
#define _USE_GNU
#include "autoplay.h"
#include "piuio_emu.h"
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <signal.h>
#include <string.h>
#include <inttypes.h>

#include <sys/mman.h>
#include "../../../../elfloader/sigscan.h"
#define UNPROTECT(addr,len) (mprotect((void*)(addr-(addr%len)),len,PROT_READ|PROT_WRITE|PROT_EXEC))

// NOTE: For the name, search for "ANDAMIRO CO"

// For the demo vars, use the following: (POST-NXA)
/* For the demo vars, use the following:
    - Search for the "DEMO" parsing. There shall be a strcasecmp with it, and sets certain global in 1
    - The global is the "m_bDemo" variable, which is global and shows the "DEMO MODE"
    - Also sets two variables in 0. Those ones are the judgament that will be chosen
    - Now, as for the actual auto-play, the program sets the judgament into the autoplay at some point
      and puts that variable
    - Then just use the other one, which is usually at +4
 */

/* Code for the demo looks like this "decompliled, in ghidra"
  glPopMatrix();
  glMatrixMode(0x1701);
  glLoadIdentity();
  glOrtho(0,(double)(DAT_08b9b4a8 + -0x80000000) + 2147483648.0,0,
          (double)(DAT_08b9b4ac + -0x80000000) + 2147483648.0,0xc07f400000000000,0x407f400000000000)
  ;
  glMatrixMode(0x1700);
  glLoadIdentity();
  if ((DAT_0e35ce04 & 1) != 0) {
    glPushMatrix();
    glColor4f(0x3f800000,0x3f800000,0x3f800000,0x3f800000);
    FUN_08071730();
    glPopMatrix();
  }
  if ((DAT_0e35ce04 & 2) != 0) {
    glPushMatrix();
    glColor4f(0x3f800000,0x3f800000,0x3f800000,0x3f800000);
    FUN_08071730();
    glPopMatrix();
  }
  uVar9 = 0;
  uVar19 = 0;
  if (DAT_0ab15779 != '\x01') {
    uVar9 = 99;
    if (DAT_0e35ce08 + 1U < 100) {
      uVar9 = DAT_0e35ce08 + 1U;
    }
    uVar19 = uVar9 % 10;
    uVar9 = (uVar9 / 10) % 10;
  }
  uVar8 = (uint)DAT_0e35ce14;
  iVar17 = *(int *)(param_1 + 8 + (uVar19 + 0x2c + uVar8 * 10) * 4);
  iVar22 = *(int *)(param_1 + 0x1dc);
  if (iVar17 != 0) {
    **(int **)(iVar22 + 0x20) = iVar17;
  }
  iVar17 = *(int *)(param_1 + 8 + (uVar9 + 0x2c + uVar8 * 10) * 4);
  if (iVar17 != 0) {
    **(int **)(iVar22 + 0x1c) = iVar17;
  }
  iVar17 = *(int *)(param_1 + 0xb0 + uVar8 * 4);
  if (iVar17 != 0) {
    **(int **)(iVar22 + 0x18) = iVar17;
  }
  cVar6 = DAT_08b99980;
  iVar17 = FUN_0806a570();
  if (-1 < iVar17) {
    FUN_0806b8e0();
    cVar6 = DAT_08b99980;
  }
  uVar9 = 0;
  if (cVar6 != '\0') {
    uVar9 = DAT_0e35ce04 - 1;
  }
  if ((&DAT_0ab7e698)[uVar9 * 0x848c] == -1) {
    if (((&DAT_0ab7e694)[uVar9 * 0x848c] != -1) && ((DAT_0e35ce04 >> (uVar9 & 0x1f) & 1) != 0)) { 
      FUN_08063f40();
    }
  }   
  else if ((DAT_0e35ce04 >> (uVar9 & 0x1f) & 1) != 0) {
    FUN_08063f40();
  }
  uVar9 = 1;
  if (DAT_08b99980 != '\0') {
    uVar9 = DAT_0e35ce04 - 1;
  }
  if ((((&DAT_0ab7e698)[uVar9 * 0x848c] != -1) || ((&DAT_0ab7e694)[uVar9 * 0x848c] != -1)) &&
     ((DAT_0e35ce04 >> (uVar9 & 0x1f) & 1) != 0)) {
    FUN_08063f40();
  }

  See line 80. DAT_0ab7e694 is the judgament, but DAT_0ab7e698 is the real one

 */
// Anything pre-NXA is not needed. Those are just version 1 and the address just works
// You need to put 1 

// As for NX, it needs a VERSION2
// The demo variable is encapsulated in the PLAY object treated as a 
/*
(gdb) print *((char**)(*(int*)($esp+4) + 0x14018 + 16*0x18))
$46 = 0x80fa849 "PLAY"

 So, once you find the Begin() AKA function that host the -demo parsing, you will notice also the vtable


                             PTR_FUN_0810f728                                XREF[5]:     FUN_080686c0:080686d3(*), 
                                                                                          FUN_08068bb0:08068bc3(*), 
                                                                                          FUN_080690a0:080690b0(*), 
                                                                                          FUN_08069410:08069420(*), 
                                                                                          FUN_08069780:08069790(*)  
        0810f728 10 94 06 08     addr       FUN_08069410
        0810f72c 80 97 06 08     addr       FUN_08069780
        0810f730 00 aa 06 08     addr       CPlayEngine::Begin()
        0810f734 e0 be 06 08     addr       FUN_0806bee0
        0810f738 80 c6 06 08     addr       FUN_0806c680
        0810f73c b0 df 06 08     addr       FUN_0806dfb0
        0810f740 80 e3 06 08     addr       FUN_0806e380
        0810f744 f8              ??         F8h
        0810f745 fe              ??         FEh
        0810f746 ff              ??         FFh
        0810f747 ff              ??         FFh
        0810f748 00              ??         00h                                              ?  ->  0810f800
        0810f749 f8              ??         F8h
        0810f74a 10              ??         10h
        0810f74b 08              ??         08h
                             PTR_LAB_0810f74c                                XREF[10]:    FUN_080686c0:080686d9(*), 
                                                                                          FUN_080686c0:080686e4(*), 
                                                                                          FUN_08068bb0:08068bc9(*), 
                                                                                          FUN_08068bb0:08068bd4(*), 
                                                                                          FUN_080690a0:080690a1(*), 
                                                                                          FUN_080690a0:080690bc(*), 
                                                                                          FUN_08069410:08069411(*), 
                                                                                          FUN_08069410:0806942c(*), 
                                                                                          FUN_08069780:08069781(*), 
                                                                                          FUN_08069780:0806979c(*)  
        0810f74c 00 0b 07 08     addr       LAB_08070b00
        0810f750 10 0b 07 08     addr       LAB_08070b10
        0810f754 20 0b 07 08     addr       LAB_08070b20
        0810f758 30 0b 07 08     addr       LAB_08070b30
        0810f75c 40 0b 07 08     addr       LAB_08070b40
        0810f760 50 0b 07 08     addr       LAB_08070b50
        0810f764 60 0b 07 08     addr       LAB_08070b60

Any of those will work to get the "proc_to_manager_offset"

As for the proc_manager and GetProc, just search for "PLAY" and you will notice the function with the object call
As is an C++ functuion, the first argument is the proc_manager, the second is the "PLAY", and the function is actually the GetPRoc

 */

// For anything before PREX1, needs version 5
// First, locate the demo state var, which should be the same as the
// game state var. Locate anything that &0x10 is different than zero
// and the "else" condition should call two functions
// The first one is the random judgament

typedef void* (*procmanager_GetProc)(void* obj, const char* name);

struct autoplay_construct all_contstructs[] = {
    // PIU 1st, Schaff Compilation new version
    {
        .version = 0,
        .cmp_name = "IT UP",
        .cmp_ver = "VER 0.53.1999.9.31",
        .name = (void*)(0x8134ade + 5),
        .ver = (void*)(0x8134e43),
        .demo_var = (void*)0, // TODO
        .p1_a = (void*)0, // TODO
        .p2_a = (void*)0,
        .const_val = 0x1,
    },
    // PIU 2nd, Schaff Compilation new version
    {
        .version = 0,
        .cmp_name = "IT UP",
        .cmp_ver = "Dec 27 1999",
        .name = (void*)(0x812e6da + 5),
        .ver = (void*)(0x812e7e8),
        .demo_var = (void*)0, // TODO
        .p1_a = (void*)0, // TODO
        .p2_a = (void*)0,
        .const_val = 0x1,
    },
    // PIU OBG, Schaff Compilation new version
    {
        .version = 0, //5,
        .cmp_name = "it up 3rd (v%d.%02d)",
        .cmp_ver = "May 07 2000",
        .name = (void*)(0x80ffc06 + 5),
        .ver = (void*)(0x80ffc22),
        .demo_var = (void*) 0, //0x81081ca, // orig: data_108bac // TODO: Does not work
        .p1_a = (void*)0, //0x844e22a, // orig: data_44ec0c
        .p2_a = (void*)0, //0x844e22a,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90\x90\x90\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x8051678, (void*)0x80518cc},
        .sjumps = (int[]){2, 6},
        .njumps = 2,
        .rand_judgament = (void*)0, // Just a regular rand
    },
    // PIU OBG SE, Schaff Compilation new version
    {
        .version = 0,//5,
        .cmp_name = "IT UP (R4/v%d.%02d)",
        .cmp_ver = "Aug 27 2000",
        .name = (void*)(0x8118e0f + 5),
        .ver = (void*)(0x8118e2b),
        .demo_var = (void*)0, //0x81234df, // orig: data_12ad28 // TODO: Does not work
        .p1_a = (void*)0, //0x8459ab3, // orig: data_4612fc
        .p2_a = (void*)0, //0x8459ab3,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x80519c1, (void*)0x8051c24},
        .sjumps = (int[]){2, 2},
        .njumps = 2,
        .rand_judgament = (void*)0, // Just a regular rand
    },
    // PIU The collection, Schaff Compilation new version
    {
        .version = 0, //5,
        .cmp_name = "IT UP (R%d/v%d.%02d)",
        .cmp_ver = "Nov 14 2000",
        .name = (void*)(0x8119f16 + 5),
        .ver = (void*)(0x8119f32),
        .demo_var = (void*)0, //0x8124d4e, // orig: data_12b6a4 // TODO: Does not work
        .p1_a = (void*)0, //0x86df096, // orig: data_6e59ec
        .p2_a = (void*)0,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x80519c0, (void*)0x8051c1c},
        .sjumps = (int[]){2, 2},
        .njumps = 2,
        .rand_judgament = (void*)0, // Just a regular rand
    },
    // PIU Perfect collection, Schaff Compilation new version
    {
        .version = 0, //5,
        .cmp_name = "IT UP (R%d/v%d.%02d)",
        .cmp_ver = "Dec 18 2000",
        .name = (void*)(0x8115ec1 + 5),
        .ver = (void*)(0x8115edb),
        .demo_var = (void*)0, //0x81206d2, // orig: data_12b028 // TODO: Does not work
        .p1_a = (void*)0, //0x86d6fc2, // orig: data_6e1918
        .p2_a = (void*)0, //0x86d6fc2,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x8051469, (void*)0x8051692},
        .sjumps = (int[]){2, 2},
        .njumps = 2,
        .rand_judgament = (void*)0x8050e9d, // func_23e2a
    },
    // PIU Extra, Schaff Compilation new version
    {
        .version = 0, //5,
        .cmp_name = "IT UP (R4/v%d.%02d)",
        .cmp_ver = "Mar 08 2001",
        .name = (void*)(0x8124cae + 5),
        .ver = (void*)(0x8124cc7),
        .demo_var = (void*)0, //0x81c4096, // orig: data_1cfb08 // TODO: Does not work
        .p1_a = (void*)0, //0x82fbe96, // orig: data_307908
        .p2_a = (void*)0, //0x82fbe96,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90\x90\x90\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x805565a, (void*)0x8055bf1},
        .sjumps = (int[]){2, 6},
        .njumps = 2,
        .rand_judgament = (void*)0, // Does not exist.
    },
    // PIU Premiere 1, Schaff Compilation new version
    {
        .version =0, // 5,
        .cmp_name = "IT UP (R%d/v%d.%02d)",
        .cmp_ver = "Feb 22 2001",
        .name = (void*)(0x8116eae + 5),
        .ver = (void*)(0x8116ec8),
        .demo_var = (void*)0, //0x814e65a, // orig: data_157fb0 // TODO: Does not work
        .p1_a = (void*)0, //0x887d60a, // orig: data_886f60
        .p2_a = (void*)0, //0x887d60a,
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x805170c, (void*)0x805192e},
        .sjumps = (int[]){2, 2},
        .njumps = 2,
        .rand_judgament = (void*)0x8051139, // func_240e0
    },
    // PIU Prex 1, Schaff Compilation new version
    {
        .version = 0, //5,
        .cmp_name = "IT UP (REV2 / %d)",
        .cmp_ver = "",
        .name = (void*)(0x811e4f7 + 5),
        .ver = (void*)(0x811e4f7 + 5), // TODO: The version is still not patched
        .demo_var = (void*)0, //0x81293ce, // orig: data_12bd20
        .p1_a = (void*)0, //0x89c6cd2, // orig: data_9c9624 // NOTE: Does not work
        .p2_a = (void*)0, //0x89c6cd2, // orig: data_9c9624
        .const_val = 0x1,
        .rjumps = (const char*[]){
            "\x90\x90", 
            "\x90\x90"}, // NOPs only
        .jumps = (void*[]){(void*)0x805568d, (void*)0x8055b16},
        .sjumps = (int[]){2, 2},
        .njumps = 2,
        .rand_judgament = (void*)0x80543cf, // func_27368
    },
    // PIU Rebirth, Schaff Compilation new version
    {
        .version = 4,
        .cmp_name = "IT UP (REBIRTH / %d)",
        .cmp_ver = "",
        .name = (void*)(0x8122437 + 5),
        .ver = (void*)(0x8122451),
        .demo_var = (void*)0x813257a, // orig: data_140ecc
        .p1_a = (void*)0x8a59366, // orig: data_a67cb8
        .p2_a = (void*)0x8a59366,
        .const_val = 0x1,
    },
    // PIU Premiere 2, Schaff Compilation new version
    {
        .version = 4,
        .cmp_name = "IT UP (PREMIERE 2/%d)",
        .cmp_ver = "CO.,LTD.",
        .name = (void*)(0x8122527 + 5),
        .ver = (void*)(0x8122542 + 20),
        .demo_var = (void*)0x813267a, // orig: data_140fcc
        .p1_a = (void*)0x8a596e6, // orig: data_a68038
        .p2_a = (void*)0x8a596e6,
        .const_val = 0x1,
    },
    // PIU Prex 2, Schaff Compilation new version
    {
        .version = 4,
        .cmp_name = "IT UP (PREX 2/%d)",
        .cmp_ver = "CO.,LTD.",
        .name = (void*)(0x81271a7 + 5),
        .ver = (void*)(0x81271be + 20),
        .demo_var = (void*)0x8137876, // orig: data_1411c4
        .p1_a = (void*)0x8a4e9e6, // orig: data_a58334
        .p2_a = (void*)0x8a4e9e6,
        .const_val = 0x1,
    },
    // PIU Premiere 3, Schaff Compilation new version
    {
        .version = 4,
        .cmp_name = "IT UP (PREMIERE 3/%d)",
        .cmp_ver = "CO.,LTD.",
        .name = (void*)(0x8128c63 + 5),
        .ver = (void*)(0x8128c7e + 20),
        .demo_var = (void*)0x813895d, // Actually not used, originally  data_14152c
        .p1_a = (void*)0x8a54246, // 1 and 2 are the same, originally data_a5c3f4
        .p2_a = (void*)0x8a54246,
        .const_val = 0x1,
    },
    // PIU Prex 3, Schaff Compilation new version
    {
        .version = 4,
        .cmp_name = "IT UP (PREX 3 / %d)",
        .cmp_ver = "CO.,LTD.",
        .name = (void*)(0x812825e + 5),
        .ver = (void*)(0x8128277 + 20),
        .demo_var = (void*)0x813895d, // Actually not used, originally  data_1416bc
        .p1_a = (void*)0x8a53829, // 1 and 2 are the same, originally data_a5c588
        .p2_a = (void*)0x8a53829,
        .const_val = 0x1,
    },
    // PIU Exceed 1, Mini
    {
        .version = 3,
        .cmp_name = "IT UP - THE EXCEED",
        .cmp_ver = "(BUILD:%d)",
        .name = (void*)(0x806fd9e + 5),
        .ver = (void*)0x8077aa8,
        .demo_var = (void*)0x80a8d74, // Actually, not used
        .p1_a = (void*)0x3c91d, // 1 and 2 are the same
        .p2_a = (void*)0x3c91d,
        .proc_manager = (void*)0x80a8dd0,
        .procmanager_GetProc = (void*)0x805e7c4,
        .proc_to_manager_offset = (void*)0xfffcf008, // Got it from the virtual table
        .const_val = 1,
    },
    // PIU Exceed 2, Dec  7 2004
    /*   
  if ((*(char *)(param_1 + 0x4abf1) != '\0') || ((m_bDemo & 0x1000000) != 0)) {
    FUN_0805fbfe(param_1,0);
    FUN_0805fbfe();
  }
    */
    {
        .version = 3,
        .cmp_name = "IT UP - THE EXCEED 2",
        .cmp_ver = "Dec  7 2004",
        .name = (void*)(0x8079ada + 5),
        .ver = (void*)0x807d258,
        .demo_var = (void*)0x80becd4, // Actually, not used
        .p1_a = (void*)0x4abf1, // 1 and 2 are the same
        .p2_a = (void*)0x4abf1,
        .proc_manager = (void*)0x80bed54,
        .procmanager_GetProc = (void*)0x8061c62,
        .proc_to_manager_offset = (void*)0xfffcf008, // Got it from the virtual table
        .const_val = 1,
    },
    // PIU Exceed 2, Aug 18 2005
    /*      
  if ((*(char *)(param_1 + 0x4abf1) != '\0') || ((m_bDemo & 0x1000000) != 0)) {
    FUN_0805ebee(param_1,0);
    FUN_0805ebee();
  }
    */
    {
        .version = 3,
        .cmp_name = "IT UP - THE EXCEED 2",
        .cmp_ver = "Aug 18 2005",
        .name = (void*)(0x80781ba + 5),
        .ver = (void*)0x807b721,
        .demo_var = (void*)0x80bae14, // Actually, not used
        .p1_a = (void*)0x4abf1, // 1 and 2 are the same
        .p2_a = (void*)0x4abf1,
        .proc_manager = (void*)0x80bae90,
        .procmanager_GetProc = (void*)0x8060bde,
        .proc_to_manager_offset = (void*)0xfffcf008, // Got it from the virtual table
        .const_val = 1,
    },
    // PIU ZERO v03
    /*
         
  iVar5 = FUN_08059000(DAT_0811702c);
    if ((iVar5 != 0) || (34999 < *(uint *)(param_1 + 0xdce0))) {
      bVar11 = true;
    }
    iVar5 = *(int *)(param_1 + 0xdcd0);
  }
  if ((*(char *)(param_1 + 0xdd7d) != '\0') || ((*(byte *)(iVar5 + 7) & 1) != 0)) {
    if ((*(uint *)(iVar5 + 4) & 0x540) == 0) {
      FUN_0808d4e0(param_1,0,0);
      uVar3 = 0;
      bVar12 = true;
    }
     */
    {
        .version = 3,
        .cmp_name = "IT UP: ZERO",
        .cmp_ver = "(BUILD:1.03)",
        .name = (void*)(0x80ff766 + 5),
        .ver = (void*)0x80ff777,
        .demo_var = (void*)0xdcd0, // Actually, not used
        // 0x9dc8a60 +
        .p1_a = (void*)0xdd7d, // 1 and 2 are the same
        .p2_a = (void*)0xdd7d,
        .proc_manager = (void*)0x8117018,
        .procmanager_GetProc = (void*)0x8057880,
        .proc_to_manager_offset = (void*)0xfffffeec, // Got it from the virtual table
        .const_val = 1,
    },
    // PIU NX v08
    {
        .version = 2,
        .cmp_name = "IT UP: NX",
        .cmp_ver = "(BUILD:1.08)",
        .name = (void*)(0x80fa83a + 5),
        .ver = (void*)0x81140e6,
        .demo_var = (void*)0x81f8901,
        // 0xabd54e0 +
        .p1_a = (void*)0x10480, // 1 and 2 are the same
        .p2_a = (void*)0x10480,
        .proc_manager = (void*)0x814bca0,
        .procmanager_GetProc = (void*)0x805ed50,
        .proc_to_manager_offset = (void*)0xfffffef8, // Got it from the virtual table
        .const_val = 1,
    },
    // PIU NX2 v54
    {
        .version = 1,
        .cmp_name = "IT UP: NX2",
        .cmp_ver = "(BUILD:1.54%s)",
        .name = (void*)(0x80f1a62 + 5),
        .ver = (void*)0x80fa05c,
        .demo_var = (void*)0x81c5d81,
        .p1_a = (void*)0x9e34b6c,
        .p2_a = (void*)0x9e372a0,
        .const_val = 1,
    },
    // PIU NX2 v60
    {
        .version = 1,
        .cmp_name = "IT UP: NX2",
        .cmp_ver = "(BUILD:1.60%s)",
        .name = (void*)(0x80f19c2 + 5),
        .ver = (void*)0x80f9ffc,
        .demo_var = (void*)0x81c60c1,
        .p1_a = (void*)0x9e3a18c,
        .p2_a = (void*)0x9e3c8c0,
        .const_val = 1,
    },
    // PIU NX2 CN
    {
        .version = 1,
        .cmp_name = "IT UP: NXC",
        .cmp_ver = "(BUILD:1.56%s)",
        .name = (void*)(0x80f9bdc + 5),
        .ver = (void*)0x80f9bec,
        .demo_var = (void*)0x81c5f41,
        .p1_a = (void*)0x9e34d2c,
        .p2_a = (void*)0x9e37460,
        // like NX2 1.54/1.60: autoplay ON writes 1 to the flag. Without it the flag got 0
        // (auto_val) and NX2 CN crashed at 0x080c333b on the next stage (2026-11-27 credit run)
        .const_val = 1,
    },
    // PIU NXA v10
    /*
    iVar19 = (&DAT_09e96580)[iVar18 * 0xd44];
    if (iVar19 == -1) {
      if (*(int *)(&DAT_09e9657c + iVar20) != -1) {
        iVar19 = 0;
        if (DAT_0a84f494 != 0) {
          iVar19 = local_24;
        }
    */
    {
        .version = 0,
        .cmp_name = "IT UP: NXA",
        .cmp_ver = "(BUILD:1.10%s)",
        .name = (void*)(0x8113aca + 5),
        .ver = (void*)0x811caca,
        .demo_var = (void*)0x81edd01,
        .p1_a = (void*)0x9e96580,
        .p2_a = (void*)0x9e99a90,
    },
    // PIU NXA CN
    {
        .version = 0,
        .cmp_name = "IT UP: NXAC",
        .cmp_ver = "(BUILD:1.13%s)",
        .name = (void*)(0x8120b8a + 5),
        .ver = (void*)0x8120b9b,
        .demo_var = (void*)0x81f1e81,
        .p1_a = (void*)0x9e9a6fc,
        .p2_a = (void*)0x9e9dc0c,
    },
    // PIU Fiesta v20
    /*
        iVar9 = iVar19 * 0x211f4;
        iVar22 = (&DAT_0a91de5c)[iVar19 * 0x847d];
        if (iVar22 == -1) {
        if ((&DAT_0a91de58)[iVar19 * 0x847d] != -1) {
            iVar22 = 0;
    */
    {
        .version = 0,
        .cmp_name = "IT UP: FIESTA",
        .cmp_ver = "1.20",
        .name = (void*)(0x812c501 + 5),
        .ver = (void*)0x812ca00,
        .demo_var = (void*)0x81e9280,
        .p1_a = (void*)0xa91de5c,
        .p2_a = (void*)0xa93f050,
    },
    // PIU Fiesta EX v51
    /*
        iVar9 = iVar19 * 0x211f8;
        iVar22 = (&DAT_0a92a1e0)[iVar19 * 0x847e];
        if (iVar22 == -1) {
        if ((&DAT_0a92a1dc)[iVar19 * 0x847e] != -1) {
            iVar22 = 0;
    */
    {
        .version = 0,
        .cmp_name = "IT UP: FIESTA EX",
        .cmp_ver = "1.51",
        .name = (void*)(0x81378a4 + 5),
        .ver = (void*)0x8137e60,
        .demo_var = (void*)0x81f4920,
        .p1_a = (void*)0xa92a1e0,
        .p2_a = (void*)0xa94b3d8,
    },
    // PIU Fiesta 2 v60
    /*
        if ((((&DAT_09440050)[uVar17 * 0x847a] != -1) ||
            (*(int *)(&DAT_0944004c + uVar17 * 0x211e8) != -1)) &&
            ((DAT_09d83764 >> (uVar17 & 0x1f) & 1) != 0)) {
            FUN_080a6de0();
        }
    */
    {
        .version = 0,
        .cmp_name = "IT UP: FIESTA 2(%s)",
        .cmp_ver = "V1.60",
        .name = (void*)(0x81a6bb0 + 5),
        .ver = (void*)0x81a6ce4,
        .demo_var = (void*)0x9d83760,
        .p1_a = (void*)0x9440050,
        .p2_a = (void*)0x9461238,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: FIESTA 2(%s)",
        .cmp_ver = "V1.61",
        .name = (void*)(0x81a7a94 + 5),
        .ver = (void*)0x81a7bdc,
        .demo_var = (void*)0x9d846e0,
        .p1_a = (void*)0x9440fd0,
        .p2_a = (void*)0x94621b8,
    },
    // PIU PRIME JE v17
    // Now, this one was fucked up by snax, we use a slightly different string
    {
        .version = 0,
        .cmp_name = "IT UP: PRIME JP",
        .cmp_ver = "V1.17.0",
        .name = (void*)(0x81b39ea + 5), // 81b39ea
        .ver = (void*)0x81b3c04,
        .demo_var = (void*)0xe35e4c0,
        .p1_a = (void*)0xab7fb58,
        .p2_a = (void*)0xaba0d88,
    },
    // PIU PRIME v21 Autoplay variables
    {
        .version = 0,
        .cmp_name = "IT UP: PRIME",
        .cmp_ver = "V1.21.0",
        .name = (void*)(0x81b4355 + 5),
        .ver = (void*)0x81b6b84,
        .demo_var = (void*)0xE35CDE0,
        .p1_a = (void*)0xAB7E678,
        .p2_a = (void*)0xAB9F8A8,
    },
    // PIU PRIME v22 Autoplay variables
    {
        .version = 0,
        .cmp_name = "IT UP: PRIME",
        .cmp_ver = "V1.22.0",
        .name = (void*)(0x81b42d5 + 5),
        .ver = (void*)0x81b6b04,
        .demo_var = (void*)0xe35ce00,
        .p1_a = (void*)0xab7e698,
        .p2_a = (void*)0xab9f8c8,
    },
    // PIU PRIME2 v05_0 (the full-network build; see prime2_fix/NETWORK_FIX.md)
    /*
        Same autoplay construct as v2.05.1, re-derived for the 2.05.0 build.
        The PLAY struct lives at a different .bss address here, so the judgment
        slot had to be found fresh (objdump on both ELFs, not a fixed delta).
        2.05.0 judgment-apply snippet (= 2.05.1 FUN_080f2540 site), at 0x80d4218:

            if ((&DAT_0e32a704)[p * 0x849f] == -1) {
              if ((*(int *)(&DAT_0e32a700 + p * 0x2127c) != -1) &&
                  ((DAT_0e1fbd08 >> (p & 0x1f) & 1) != 0)) FUN_080ab4d0();
            } else if ((DAT_0e1fbd08 >> (p & 0x1f) & 1) != 0) FUN_080ab4d0();

        Verified in objdump: judgment slot +4 read at 0x80d19ca/0x80d1a05,
        reset `movl $0x0,0xe32a700` at 0x80dbb62 (P2 `...,0xe34b97c` at 0x80dbb8d),
        mask DAT_0e1fbd08 (= demo_var+4, as 2.05.1 0xaaf0b84/88), judge fn
        0x80ab4d0 called 3x. p2_a = p1_a + 0x2127c = 0xe32a704 + 0x2127c.
    */
    {
        .version = 0,
        .cmp_name = "IT UP: PRIME2",
        .cmp_ver = "v2.05.0",
        .name = (void*)(0x818d0db + 5),
        .ver = (void*)0x818d178,
        .demo_var = (void*)0xe1fbd04,
        .p1_a = (void*)0x0e32a704,
        .p2_a = (void*)0x0e34b980,
    },
    // PIU PRIME2 v05_1
    /*
        if ((((&DAT_0ac1f5c4)[uVar12 * 0x849f] != -1) ||
            (*(int *)(&DAT_0ac1f5c0 + uVar12 * 0x2127c) != -1)) &&
        ((DAT_0aaf0b88 >> (uVar12 & 0x1f) & 1) != 0)) {
        FUN_080f2540();
        }
    */
    {
        .version = 0,
        .cmp_name = "IT UP: PRIME2",
        .cmp_ver = "v2.05.1",
        .name = (void*)(0x8189583 + 5),
        .ver = (void*)0x8189618,
        .demo_var = (void*)0xaaf0b84,
        .p1_a = (void*)0x0ac1f5c4,
        .p2_a = (void*)0x0ac40840,
    },
    // PIU XX v08_3
    /*
        if ((((&DAT_08c2676c)[uVar10 * 0x8479] != -1) ||
            (*(int *)(&DAT_08c26768 + uVar10 * 0x211e4) != -1)) &&
        ((DAT_0a0634e8 >> (uVar10 & 0x1f) & 1) != 0)) {
        FUN_080a1de0();
        }
    */
    {
        .version = 0,
        .cmp_name = "IT UP: XX",
        .cmp_ver = "v2.08.2",
        .name = (void*)(0x81b89d2 + 5),
        .ver = (void*)0x81b8c44,
        .demo_var = (void*)0xa0854e4,
        .p1_a = (void*)0x08c2862c,
        .p2_a = (void*)0x08c49810,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: XX",
        .cmp_ver = "v2.08.3",
        .name = (void*)(0x81b81a2 + 5),
        .ver = (void*)0x81b8404,
        .demo_var = (void*)0xa0634e4,
        .p1_a = (void*)0x08c2676c,
        .p2_a = (void*)0x08c47950,
    },
    // PIU Phoenix 2.07 .. 2.11 (only for identification)
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.07.0",
        .name = (void*)(0x81d0a8c + 5),
        .ver = (void*)0x81c60f8,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.08.0",
        .name = (void*)(0x81d0c4c + 5),
        .ver = (void*)0x81c6238,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.09.0",
        .name = (void*)(0x81d0cec + 5),
        .ver = (void*)0x81c625c,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.09.1",
        .name = (void*)(0x81d0cac + 5),
        .ver = (void*)0x81c621c,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.10.0",
        .name = (void*)(0x81d0d4c + 5),
        .ver = (void*)0x81c625c,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.11.0",
        .name = (void*)(0x81d0ccc + 5),
        .ver = (void*)0x81c619c,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
    // PIU Phoenix v2.12.0 / v2.13.0 Autoplay variables (same construct as XX)
    /*
        No "DEMO" strcasecmp any more (the attract list is a table), but the
        DEMO set-up is the same three stores as xx 0x80fba26, found by the
        pair of `movl $0x0` one player stride (0x211f0, xx 0x211e4) apart:

            2.12 0x80dca10: movb $0x1,0x979e7a4      (demo_var, m_bDemo)
                            movl $0x0,0x96baa14      (P1 slot, base+0x20c54)
                            movl $0x0,0x96dbc04      (P2 slot, +0x211f0)
            2.13 0x80dbd1a: movb $0x1,0x979d784 / 0x96b99f4 / 0x96dabe4

        Judgment apply, per player p (2.12 0x80e1c0e, 2.13 0x80e0f1e), base
        0x9699dc0 (2.13 0x9698da0), mask demo_var+4 as in xx:

            if (slot[p].+0x20c58 == -1) {
              if (slot[p].+0x20c54 != -1 && (mask >> p & 1)) judge(p, 0);
            } else if (mask >> p & 1) judge(p, slot[p].+0x20c58);

        so p1_a = base + 0x20c58 (the "real one", +4 of what DEMO sets) and
        p2_a = p1_a + 0x211f0. .demo_set pins those stores: a build whose
        strings match but whose layout differs is never poked.
    */
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.12.0",
        .name = (void*)(0x81d0ccc + 5),
        .ver = (void*)0x81c619c,
        .demo_var = (void*)0x979e7a4,
        .p1_a = (void*)0x96baa18,
        .p2_a = (void*)0x96dbc08,
        .demo_set = (void*)0x80dca10,
    },
    {
        .version = 0,
        .cmp_name = "IT UP: PHOENIX",
        .cmp_ver = "v2.13.0",
        .name = (void*)(0x81cfdcc + 5),
        .ver = (void*)0x81c52dc,
        .demo_var = (void*)0x979d784,
        .p1_a = (void*)0x96b99f8,
        .p2_a = (void*)0x96dabe8,
        .demo_set = (void*)0x80dbd1a,
    },
    // PIU PRO 2 r14 (StepMania 4 engine): version 6 as Infinity, the controller PlayerState::m_PlayerController
    // (+0x640, 1 = autoplay) of GAMESTATE (*0x0865c7c0)->m_pPlayerState[pn] (+0x324 + 4*pn). Found by static analysis
    // 2026-12-18: DebugLineAutoplay::DoAndLog (0x8063160) reads and writes [ps+0x640] and the pref global 0x856548c
    // (GamePreferences::m_AutoPlay), the stage load copies the pref over it, hence the rewrite on every poll.
    {
        .version = 6,
        .cmp_name = "It Up Pro 2",
        .cmp_ver = "It Up Pro 2 1",
        .name = (void*)(0x84e3faf + 5),
        .ver = (void*)(0x84f3ce4 + 5),
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
        .sm_gs = 0x865c7c0, .sm_ps = 0x324, .sm_ctl = 0x640,
    },
    // Pump Jump 1.0 (StepMania 4 engine): as PRO 2, GAMESTATE *0x0868afac, m_pPlayerState +0x318, controller +0x60c
    // (DebugLineAutoplay::DoAndLog 0x8063330, pref global 0x8593c0c).
    {
        .version = 6,
        .cmp_name = "It Up Jump",
        .cmp_ver = "It Up Jump 1.0",
        .name = (void*)(0x8512f05 + 5),
        .ver = (void*)(0x8522134 + 5),
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
        .sm_gs = 0x868afac, .sm_ps = 0x318, .sm_ctl = 0x60c,
    },
    // PIU Infinity 1.10.0 (StepMania 5 engine): version 6, the per-player controller
    // PlayerState::m_PlayerController (+0x8c4, 1 = autoplay) of
    // GAMESTATE (*0x086f59b0)->m_pPlayerState[pn] (+0x36c + 4*pn), heap objects: chased
    // on every poll (update_autoplay). Found with REA/objdump 2026-11-27 (DebugLineAutoplay
    // at 0x80bda13 writes the same field); Player reads it every frame, a stage load copies
    // GamePreferences::m_AutoPlay (0x085f2d5c) over it, hence the rewrite on every poll.
    {
        .version = 6,
        .cmp_name = "It Up Infinity 1.10.0",
        .cmp_ver = "1.10.0",
        .name = (void*)(0x859abff + 5),
        .ver = (void*)0x859ac13,
        .demo_var = (void*)0,
        .p1_a = (void*)0,
        .p2_a = (void*)0,
    },
};

int size_all_constructs = sizeof(all_contstructs) / sizeof(struct autoplay_construct);

// Extracted from https://stackoverflow.com/questions/1576300/checking-if-a-pointer-is-allocated-memory-or-not

//sigjmp_buf jump;
char always_valid[1] = {0x0};
volatile int signald = 0;

#define UNUSED(x) (void)(x)
void segv (int sig, siginfo_t *si, void* ctx);
void segv (int sig, siginfo_t *si, void* ctx)
{
    ucontext_t* context = ctx;
    UNUSED(sig);
    UNUSED(si);
    //siglongjmp (jump, 1); 
    // Restore it to something valid so it can pass
    signald = 1;
#if defined(i386) || defined(__i386__) || defined(__i386) || defined(_M_IX86)
    context->uc_mcontext.gregs[REG_EAX] = (int)always_valid;
#else
    #error "Incompatible architecture for this implementation"
#endif
}

static int memcheck (void *x) 
{
    volatile int illegal = 0;
    struct sigaction old_action, new_action;

    // Set up the new signal handler
    new_action.sa_sigaction = segv;
    sigemptyset(&new_action.sa_mask); // No additional signals blocked during handler execution
    new_action.sa_flags = SA_SIGINFO;         // No special flags

    // Save the current handler and set the new one
    if (sigaction(SIGSEGV, &new_action, &old_action) == -1) {
        return -1;
    }

    signald = 0;
    //volatile char c;
    //c = *(char *) (to_check);
    asm volatile ("movl %0, %%eax; mov (%%eax), %%al;":
        :"r"(x)         /* input */
        :"%eax"         /* clobbered register */
    );

    if(signald)
        illegal = 1;

    if (sigaction(SIGSEGV, &old_action, NULL) == -1) {
        return -1;
    }

    return (illegal);
}

unsigned int* player1_auto = NULL;
unsigned int* player2_auto = NULL;
const char* game_name = "NONE";
const char* game_ver = "NONE";

int auto_1 = -1;
int auto_2 = -1;

int auto_available = 0;
int auto_version = 0;
struct autoplay_construct* auto_chosen = NULL;
int auto_val = 0;

int auto_patched = 0;
static int auto_was_on = 0;  // update_autoplay: the shim forced the flag last poll

// One write of the autoplay variable of versions 0 .. 3.  In version 3 (Zero,
// Exceed, Exceed 2) the demo flag is ONE byte at an odd offset of the play
// engine and the three bytes after it are other variables: a 4-byte write
// clears them too (Zero: the Mission Station flag at +0xdd80, so no mission
// result and no mileage).
static void auto_store(unsigned int* p, unsigned int v) {
    if(auto_version == 3) *(volatile unsigned char*)p = (unsigned char)v;
    else *p = v;
}

// Infinity 1.10.0 (version 6): see the table entry
#define INF_GAMESTATE 0x086f59b0u
#define INF_PLAYERSTATE 0x36cu
#define INF_CONTROLLER 0x8c4u
char** auto_orig_jumps;

static void try_get_version_3(struct autoplay_construct* con) {

    procmanager_GetProc func = con->procmanager_GetProc;
    void* proc_manager = (void*)(*(int*)con->proc_manager);
    void* prept = (void*)func(proc_manager, "PLAY");
    if(memcheck(prept) != 0) return;
    void* pt = (void*)((int)prept + (int)con->proc_to_manager_offset);

    if(memcheck(pt) != 0) return;
    /*void* pt2 = (void*)(*(int*)((int)pt + (int)con->p1_a));
    if(memcheck(pt2) != 0) return;
    player1_auto = (void*)((int)pt2 + 4);
    player2_auto = (void*)((int)pt2 + 4);*/
    player1_auto = (void*)((char*)pt + (int)con->p1_a);
    player2_auto = (void*)((char*)pt + (int)con->p2_a);

    PRINTF("Function returned (v3): %p\n", pt);
    PRINTF("p1: %p, p2: %p\n", player1_auto, player2_auto);
    return;
}

/* The game executable, parsed once.  The name/version addresses in the table
 * are per build; when they do not fit, the same strings are searched for in
 * the loaded image instead. */
static struct sigscan_image autoplay_image;
static int autoplay_image_tried = 0;
static int autoplay_image_ok = 0;

static struct sigscan_image* autoplay_get_image(void) {
    if(!autoplay_image_tried) {
        /* Only the game process has an executable at the ET_EXEC link
         * address; do not fault if libusb was loaded somewhere else. */
        autoplay_image_ok = memcheck((void*)(uintptr_t)SIGSCAN_MAIN_BASE) == 0 &&
                            sigscan_init_main(&autoplay_image);
        autoplay_image_tried = 1;
    }
    return autoplay_image_ok ? &autoplay_image : NULL;
}

/* Does the running game carry this construct's name (and version, when the
 * construct requires one)?  On a hit the table entry is re-pointed at the
 * strings found in the image. */
static int autoplay_match_in_image(struct sigscan_image* img, struct autoplay_construct* con) {
    const unsigned char* name;
    const unsigned char* ver = NULL;

    if(img == NULL || con->cmp_name == NULL) return 0;
    name = sigscan_find_cstr(img, con->cmp_name);
    if(name == NULL) return 0;
    if(con->cmp_ver != NULL && con->cmp_ver[0] != '\0') {
        ver = sigscan_find_str(img, con->cmp_ver);
        if(ver == NULL) return 0;
    }
    con->name = (char*)name;
    if(ver != NULL) con->ver = (char*)ver;
    return 1;
}

static void put_u32(unsigned char* p, uintptr_t v) {
    p[0] = v & 0xff; p[1] = (v >> 8) & 0xff; p[2] = (v >> 16) & 0xff; p[3] = (v >> 24) & 0xff;
}

void API_EXPORTED autoplay_demo_set_bytes(const struct autoplay_construct* con, unsigned char out[27]) {
    memset(out, 0, 27);
    out[0] = 0xc6; out[1] = 0x05; put_u32(out + 2, (uintptr_t)con->demo_var); out[6] = 0x01;
    out[7] = 0xc7; out[8] = 0x05; put_u32(out + 9, (uintptr_t)con->p1_a - 4);
    out[17] = 0xc7; out[18] = 0x05; put_u32(out + 19, (uintptr_t)con->p2_a - 4);
}

/* A construct with .demo_set: the game's DEMO set-up must store to exactly
 * the variables the construct names (see autoplay.h). */
static int autoplay_code_ok(struct autoplay_construct* con) {
    unsigned char want[27];
    if(con->demo_set == NULL) return 1;
    if(memcheck(con->demo_set) != 0 || memcheck(con->demo_set + sizeof(want) - 1) != 0) return 0;
    autoplay_demo_set_bytes(con, want);
    return memcmp(con->demo_set, want, sizeof(want)) == 0;
}

void check_autoplay(void) {
    // A source port (mk3_linux_ports/mk5) carries the MK3 executable's strings but reports
    // its own flag with report_autoplay(): never poke the table's MK3 addresses into it.
    if(getenv("_PIU_SOURCE_PORT") != NULL) return;
    struct sigscan_image* img = autoplay_get_image();
    for(int i = 0; i < size_all_constructs; i++) {
        struct autoplay_construct* con = &all_contstructs[i];
        int matched = memcheck(con->name) == 0 && memcheck(con->ver) == 0 &&
            strcmp(con->name, con->cmp_name) == 0 &&
            memcmp(con->ver, con->cmp_ver, strlen(con->cmp_ver)) == 0;
        int exact = matched;
        if(!matched)
            matched = autoplay_match_in_image(img, con);
        // Versions 2 and 3 call the game's ProcManager::GetProc at the table's address.  That
        // address belongs to the build whose strings sit at the table's addresses; a build
        // found only by searching the image is another build, and calling into the middle of
        // one of its functions crashes it (Exceed Ver.040408 carries "PUMP IT UP - THE EXCEED"
        // and "(BUILD:%d)", so it matched the Exceed Mini entry and died at 0x805e7c4).
        if(matched && (!autoplay_code_ok(con) ||
                       (!exact && (con->version == 2 || con->version == 3)))) {
            // identified, but this is not the layout the table knows: name
            // and version only, nothing to poke (auto_available stays 0)
            static struct autoplay_construct id_only;
            PRINTF("%s (%s): strings match, code does not; no autoplay\n", con->cmp_name, con->cmp_ver);
            id_only = *con;
            id_only.demo_var = NULL;
            id_only.p1_a = id_only.p2_a = NULL;
            id_only.procmanager_GetProc = NULL;
            con = &id_only;
        }
        if(matched) {
            report_autoplay(con);
            if(auto_available) break;
        }
    }
    if(!auto_available) {
        PRINTF("No autoplay support\n");
    }
}

void API_EXPORTED report_autoplay(struct autoplay_construct* con) {
    int skip_mem = 0;
    PRINTF("Detected for %s (%s)\n", con->cmp_name, con->cmp_ver);
    if(con->version == 2) {
        procmanager_GetProc func = con->procmanager_GetProc;
        if(func != NULL) {   // NULL: id-only match (check_autoplay), nothing to call
            void* pt = (void*)((int)func(con->proc_manager, "PLAY") + (int)con->proc_to_manager_offset);
            PRINTF("Function returned: %p\n", pt);
            player1_auto = (void*)((char*)pt + (int)con->p1_a);
            player2_auto = (void*)((char*)pt + (int)con->p2_a);
        }
    }
    else if(con->version == 3){
        if(con->procmanager_GetProc != NULL) {
            try_get_version_3(con);
            skip_mem = 1;
        }
    }
    else if(con->version == 6) {
        // Infinity: the GAMESTATE pointer (.bss, always mapped) stands in for the flags
        player1_auto = player2_auto = (unsigned int*)(con->sm_gs ? con->sm_gs : INF_GAMESTATE);
        skip_mem = 1;
    }
    else {
        player1_auto = con->p1_a;
        player2_auto = con->p2_a;
    }
    // Removing that ugly stuff about the NTDEC
    // Good watermark if people ever copy our stuff
#if 0
    con->name -= 5;
    UNPROTECT((int)con->name, 4096);
    memcpy(con->name, "PUMP", 4); // Replace HACK/FUCK for PUMP
    if(con->version == 4) {
        if(strlen(con->cmp_ver) != 0) {
            con->ver -= 20;
            UNPROTECT((int)con->ver, 4096);
            memcpy(con->ver+10, "ANDAMIRO CO. ", 8+5); // Replace NTDEC/FMG for ANDAMIRO
        }
    }
#endif
    if(con->version == 0) {
        UNPROTECT((int)con->ver, 4096);
        strcpy(con->ver, con->cmp_ver);
    }
    if(con->version == 5) {
        // Alloc and backup the jumps
        int njumps = con->njumps;
        auto_orig_jumps = malloc(njumps*sizeof(void*));
        for(int k = 0; k < njumps; k++) {
            int sjump = con->sjumps[k];
            void* jump = con->jumps[k];
            auto_orig_jumps[k] = malloc(sjump);
            memcpy(auto_orig_jumps[k], jump, sjump);
            UNPROTECT((int)jump, 4096);
        }
    }

    PRINTF("p1: %p, p2: %p\n", player1_auto, player2_auto);
    auto_version = con->version;
    game_name = con->name;
    game_ver = con->ver;
    auto_val = con->const_val;
    auto_chosen = con;
    // no flag in the table (Infinity, an id-only match): nothing to probe; memcheck's
    // deliberate SIGSEGV on NULL stops a debugger for nothing
    if((player1_auto == NULL || player2_auto == NULL) && !skip_mem)
        return;
    if(!(memcheck(player1_auto) == 0 && memcheck(player2_auto) == 0) && !skip_mem)
        return;
    auto_available = 1;
}


/* The engine (StepMania 5) counts nothing for PC_AUTOPLAY: Player returns early
 * from its judgement / life, tap-row score and hold score code outside the demo,
 * so a stage under autoplay ended F with every count zero (IMPER-167).  While
 * the shim's autoplay is on, each of those three "je <return>" branches gets a
 * displacement of 0 (= falls through); off puts it back, so the game's own
 * autoplay behaves as it did.  Only the displacement is written, in one store:
 * the instruction stays valid for the thread that is judging.  The other
 * autoplay checks stay: they mark the stage disqualified (no machine records). */
static const struct inf_branch {
    uintptr_t at;               /* the "cmpl $0x1,0x8c4(%eax)" before the je */
    unsigned char code[13];     /* cmpl (7 bytes) + je */
    unsigned char len;          /* of code */
    unsigned char disp;         /* offset of the je's displacement in code */
    unsigned char disp_len;     /* 1 or 4 */
} inf_branches[] = {
    { 0x083693acu, { 0x83, 0xb8, 0xc4, 0x08, 0, 0, 0x01, 0x0f, 0x84, 0x5f, 0x01, 0, 0 }, 13, 9, 4 },
    { 0x0836eaa1u, { 0x83, 0xb8, 0xc4, 0x08, 0, 0, 0x01, 0x74, 0xcb }, 9, 8, 1 },
    { 0x0836fb6eu, { 0x83, 0xb8, 0xc4, 0x08, 0, 0, 0x01, 0x74, 0xd3 }, 9, 8, 1 },
};
#define INF_NBRANCH ((int)(sizeof(inf_branches) / sizeof(inf_branches[0])))
static int inf_scoring = 0;      /* the branches are patched */
static int inf_scoring_bad = 0;  /* another build, or no write access: never try again */

static void infinity_scoring(int on) {
    if(on == inf_scoring || inf_scoring_bad) return;
    for(int i = 0; i < INF_NBRANCH; i++) {
        const struct inf_branch* b = &inf_branches[i];
        unsigned char want[sizeof(b->code)];
        memcpy(want, b->code, b->len);
        if(inf_scoring) memset(want + b->disp, 0, b->disp_len);
        uintptr_t page = b->at & ~(uintptr_t)0xfff;
        /* all three branches lie inside one page each */
        if(memcheck((void*)b->at) != 0 || memcmp((void*)b->at, want, b->len) != 0 ||
           mprotect((void*)(b->at & ~(uintptr_t)0xfff), 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            PRINTF("Infinity: autoplay will not be scored (code at %p differs)\n", (void*)b->at);
            inf_scoring_bad = 1;
            return;       /* nothing was written: all three are checked before the first store */
        }
    }
    for(int i = 0; i < INF_NBRANCH; i++) {
        const struct inf_branch* b = &inf_branches[i];
        void* d = (void*)(b->at + b->disp);
        if(b->disp_len == 4) {
            uint32_t v = 0;
            if(!on) memcpy(&v, b->code + b->disp, 4);
            *(volatile uint32_t*)d = v;
        }
        else
            *(volatile unsigned char*)d = on ? 0 : b->code[b->disp];
    }
    inf_scoring = on;
}

static void infinity_set(int side, int on) {
    const struct autoplay_construct* con = auto_chosen;
    uintptr_t gsa = con && con->sm_gs ? con->sm_gs : INF_GAMESTATE;
    uintptr_t gs = *(volatile uint32_t*)gsa;
    if(gs == 0) return;                                   // the game state is not made yet
    uintptr_t ps = *(volatile uint32_t*)(gs + (con && con->sm_gs ? con->sm_ps : INF_PLAYERSTATE) + 4u * (unsigned)side);
    if(ps == 0) return;
    volatile int* pc = (volatile int*)(ps + (con && con->sm_gs ? con->sm_ctl : INF_CONTROLLER));
    if(on) { if(*pc != 1) *pc = 1; }
    else if(*pc == 1) *pc = 0;                            // only our own autoplay goes back to human
}

void update_autoplay (void) {
  
    if(!auto_available) return;

    struct autoplay_construct* con = auto_chosen;

    if(auto_version == 6) {
        // rewritten on every poll while on: each stage load copies the preference over it
        if(auto_1 != -1 || auto_2 != -1 || auto_was_on) {
            if(!con->sm_gs) infinity_scoring(auto_1 != -1 || auto_2 != -1);   // Infinity only
            infinity_set(0, auto_1 != -1);
            infinity_set(1, auto_2 != -1);
        }
        auto_was_on = (auto_1 != -1 || auto_2 != -1);
        return;
    }

    if(auto_version == 3) {
        // The object may not be created when libusb was called
        // so we try to retrieve again
        // we cannot do the autoplay until the object is created
        if(player1_auto == NULL) {
            try_get_version_3(con);
            if(player1_auto == NULL) return; // Still not ready
        }

        // And just put the variable like normal
    }

    if(auto_version == 4) {
        // Version 4 only puts the variable as a char
        if(auto_1 != -1) (*(char*)player1_auto) = 0x1;
        else (*(char*)player1_auto) = 0x0;
        return;
    }

    if(auto_version == 5) {
        // Version 5 is for anything below prex1
        // here, the demo is actually tied to the demo variable (or state)
        // the only way is to patch the executable directly
        if(!auto_patched && auto_1 != -1) {
            // Patch the jumps
            int njumps = con->njumps;
            for(int k = 0; k < njumps; k++) {
                int sjump = con->sjumps[k];
                void* jump = con->jumps[k];
                memcpy(jump, con->rjumps, sjump);
            }
            auto_patched = 1;
        }
        else if(!auto_patched && auto_1 == -1) {
            // Reverse the jumps
            int njumps = con->njumps;
            for(int k = 0; k < njumps; k++) {
                int sjump = con->sjumps[k];
                void* jump = con->jumps[k];
                memcpy(jump, auto_orig_jumps, sjump);
            }
            auto_patched = 0;
        }

        return;
    }

    // All other versions...
    // Autoplay just went off: put the flag back once to the value the game
    // has when nobody forces it (version 0: the judgment slot is -1 when no
    // judgment is forced; versions 1-3: a flag, 0). Not on every poll: the
    // game's own demo play uses the same variables.
    if(auto_1 == -1 && auto_2 == -1 && auto_was_on) {
        unsigned int off = auto_version == 0 ? 0xFFFFFFFF : 0;
        auto_store(player1_auto, off);
        auto_store(player2_auto, off);
    }
    auto_was_on = (auto_1 != -1 || auto_2 != -1);

    if(auto_1 != -1)
        auto_store(player1_auto, auto_version == 0 ? auto_1: auto_val);
    else {
        /*(*player1_auto) = auto_version == 0 ? 0xFFFFFFFF : 0*/;
    }

    if(auto_2 != -1)
        auto_store(player2_auto, auto_version == 0 ? auto_2: auto_val);
    else {
        /*(*player2_auto) = auto_version == 0 ? 0xFFFFFFFF : 0*/;
    }
}
