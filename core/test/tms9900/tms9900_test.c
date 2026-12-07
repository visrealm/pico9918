/**
 * \file
 * \brief pico9918-core - the TMS9900 cores' unit tests: ARM assembly against portable C
 *
 * Copyright (c) 2026 Troy Schrapel
 *
 * This code is licensed under the MIT license
 *
 * https://github.com/visrealm/pico9918-core
 *
 * Runs tests sequentially against the ARM assembly core (run9900) then
 * the portable C core (run9900_c), printing PASS/FAIL for each.
 * Each test prints its name BEFORE running so a hang is immediately
 * identifiable from the output.
 *
 * Memory layout (the registers are a separate file, outside it):
 *   0x0100 - test program
 *   0x0200 - scratch / indirect target area
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#ifdef PICO_BUILD
#include "pico/stdlib.h"
#endif
#include "tms9900.h"

/* A host has no assembly core to compare against, so both passes run the portable
   one and every check stands against the value the case states. Which is the point
   of running here at all: on a board these cases are a cross-check, and off it they
   are the only per-instruction test the portable core gets. */
#ifdef PICO_BUILD
extern uint16_t run9900(uint8_t* memory, uint16_t pc, uint8_t* regs, uint8_t* regx38);
#endif


/* -------------------------------------------------------------------------
 * Memory layout constants
 * ---------------------------------------------------------------------- */
#define MEM_SIZE  0x10000u
#define PROG      0x0100u
#define SCRATCH   0x0200u

static _Alignas(4) uint8_t mem[MEM_SIZE];
static _Alignas(4) uint8_t regs[32];

static int total  = 0;
static int passed = 0;
static int failed = 0;

/* Off-target the two passes over a case are the SAME core, so counting both doubles
   the headline for no extra coverage. These count one pass, and are what gets
   reported there. On a board both passes are independent and all four agree. */
static int indepTotal  = 0;
static int indepPassed = 0;
static int indepFailed = 0;
static int indepPass   = 1;

/* -------------------------------------------------------------------------
 * Memory helpers (big-endian word access)
 * ---------------------------------------------------------------------- */
static inline void w16(uint32_t addr, uint16_t v)
{
  mem[addr]     = (uint8_t)(v >> 8);
  mem[addr + 1] = (uint8_t)(v & 0xFF);
}

static inline uint16_t r16(uint32_t addr)
{
  return (uint16_t)((mem[addr] << 8) | mem[addr + 1]);
}

static inline uint16_t reg16(int r)
{
  return (uint16_t)((regs[r * 2] << 8) | regs[r * 2 + 1]);
}

/* -------------------------------------------------------------------------
 * Test runner
 *
 * Call run_asm() or run_c() after setting up mem[], then use CHECK_* macros.
 * ---------------------------------------------------------------------- */

/* Reset mem and set registers from array (pass NULL for all-zero) */
static void setup(const uint16_t* init)
{
  memset(mem, 0, sizeof(mem));
  memset(regs, 0, sizeof(regs));
  if (init) {
    for (int i = 0; i < 16; i++) {
      regs[i * 2]     = (uint8_t)(init[i] >> 8);
      regs[i * 2 + 1] = (uint8_t)init[i];
    }
  }
}

/* Place program at PROG */
static void load_prog(const uint8_t* prog, uint16_t len)
{
  memcpy(mem + PROG, prog, len);
}


static void run_c(void);

static void run_asm(void)
{
#ifdef PICO_BUILD
  mem[0x6038] = 1;
  run9900(mem, PROG, regs, &mem[0x6038]);
#else
  run_c();
  /* That was the C core, and every case runs run_c() as its second pass, so the
     checks about to be made are a repeat of it. Set AFTER the call - run_c() has
     just marked itself countable. */
  indepPass = 0;
#endif
}

/* Which map the next run_c() gets. Only test_decode touches it: everything else asserts
   what both cores do, which is the flat one an assembly core has no choice about. */
static bool f18aMemory = false;

#if PICO9918_V9938_BASE
/* The board's state slot behind GPU page >60, or NULL for a map with no slots moved */
static uint8_t* statePage = NULL;
#endif

static void run_c(void)
{
  Tms9900Cpu cpu;
  mem[0x6038] = 1;
  tms9900_init(&cpu, mem, regs, &mem[0x6038], PROG);
  cpu.f18aMemory = f18aMemory;
#if PICO9918_V9938_BASE
  static const uint16_t base[16] = {0, 0, 0, 0, 0x4000, 0x5000, 0x6000, 0x7000,
                                    0x8000, 0, 0xB00E, 0xB002, 0, 0, 0, 0};
  static const uint16_t mask[16] = {0x3FFF, 0x3FFF, 0x3FFF, 0x3FFF, 0x07FF, 0x007F, 0x003F, 0x0001,
                                    0x000F, 0, 0, 0, 0, 0, 0, 0};
  Tms9900Page pages[16];
  for (int i = 0; i < 16; ++i)
  {
    pages[i].base = f18aMemory ? mem + base[i] : mem;
    pages[i].mask = f18aMemory ? mask[i] : 0xFFFF;
  }
  cpu.pages = pages;

  static uintptr_t delta[0x10000 / TMS9900_PAGE_BYTES];
  for (uint32_t i = 0; i < 0x10000 / TMS9900_PAGE_BYTES; ++i) delta[i] = (uintptr_t)mem;
  if (statePage) delta[0x6000 / TMS9900_PAGE_BYTES] = (uintptr_t)statePage - 0x6000;
  cpu.delta = delta;
#endif
  run9900_c(&cpu);
  indepPass = 1;
}

/* Print a test result */
static void check(const char* label, int ok, const char* detail)
{
  total++;
  if (indepPass) indepTotal++;
  if (ok) {
    passed++;
    if (indepPass) indepPassed++;
    printf("    PASS: %s\n", label);
  } else {
    failed++;
    if (indepPass) indepFailed++;
    printf("    FAIL: %s - %s\n", label, detail);
    printf("          regs:");
    for (int i = 0; i < 8; i++) printf(" R%d=%04X", i, reg16(i));
    printf("\n");
  }
}

/* Helpers so we don't need snprintf everywhere */
static char _det[128];

#define CHECK_REG(lbl, reg, expected) do { \
  uint16_t _v = reg16(reg); \
  if (_v == (expected)) { check(lbl, 1, ""); } \
  else { snprintf(_det,sizeof(_det),"R%d=%04X expected %04X",reg,_v,(uint16_t)(expected)); check(lbl,0,_det); } \
} while(0)

#define CHECK_MEM16(lbl, addr, expected) do { \
  uint16_t _v = r16(addr); \
  if (_v == (expected)) { check(lbl, 1, ""); } \
  else { snprintf(_det,sizeof(_det),"[%04X]=%04X expected %04X",(uint16_t)(addr),_v,(uint16_t)(expected)); check(lbl,0,_det); } \
} while(0)

#define CHECK_MEM8(lbl, addr, expected) do { \
  uint8_t _v = mem[addr]; \
  if (_v == (expected)) { check(lbl, 1, ""); } \
  else { snprintf(_det,sizeof(_det),"[%04X]=%02X expected %02X",(uint16_t)(addr),_v,(uint8_t)(expected)); check(lbl,0,_det); } \
} while(0)

/* -------------------------------------------------------------------------
 * Instruction encoders
 * ---------------------------------------------------------------------- */
#define MAX_PROG 128u

static inline void emit(uint8_t* b, uint16_t* o, uint16_t w)
{
  b[(*o)++] = (uint8_t)(w >> 8);
  b[(*o)++] = (uint8_t)(w & 0xFF);
}

#define IDLE 0x0340u

static inline void li     (uint8_t* b, uint16_t* o, uint8_t rd, uint16_t imm) { emit(b,o,(uint16_t)(0x0200u|rd)); emit(b,o,imm); }
static inline void ai     (uint8_t* b, uint16_t* o, uint8_t rd, uint16_t imm) { emit(b,o,(uint16_t)(0x0220u|rd)); emit(b,o,imm); }
static inline void andi_op(uint8_t* b, uint16_t* o, uint8_t rd, uint16_t imm) { emit(b,o,(uint16_t)(0x0240u|rd)); emit(b,o,imm); }
static inline void ori_op (uint8_t* b, uint16_t* o, uint8_t rd, uint16_t imm) { emit(b,o,(uint16_t)(0x0260u|rd)); emit(b,o,imm); }
static inline void ci     (uint8_t* b, uint16_t* o, uint8_t rd, uint16_t imm) { emit(b,o,(uint16_t)(0x0280u|rd)); emit(b,o,imm); }
static inline void stwp   (uint8_t* b, uint16_t* o, uint8_t rd)               { emit(b,o,(uint16_t)(0x02A0u|rd)); }
static inline void stst   (uint8_t* b, uint16_t* o, uint8_t rd)               { emit(b,o,(uint16_t)(0x02C0u|rd)); }
static inline void lwpi   (uint8_t* b, uint16_t* o, uint16_t wp)              { emit(b,o,0x02E0u); emit(b,o,wp); }
static inline void limi   (uint8_t* b, uint16_t* o, uint16_t mask)            { emit(b,o,0x0300u); emit(b,o,mask); }
static inline void rtwp   (uint8_t* b, uint16_t* o)                           { emit(b,o,0x0380u); }

static inline void blwp   (uint8_t* b, uint16_t* o, uint16_t addr) { emit(b,o,(uint16_t)(0x0400u|(2u<<4)|0)); emit(b,o,addr); }
static inline void b_ind  (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0440u|(1u<<4)|rd)); }
static inline void b_abs  (uint8_t* b, uint16_t* o, uint16_t addr) { emit(b,o,(uint16_t)(0x0440u|(2u<<4)|0)); emit(b,o,addr); }
/* X takes the operand's VALUE as the instruction, so Ts=00 executes what Rd holds */
static inline void x_reg  (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0480u|rd)); }
static inline void clr    (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x04C0u|rd)); }
static inline void neg    (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0500u|rd)); }
static inline void inv    (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0540u|rd)); }
static inline void inc    (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0580u|rd)); }
static inline void inct   (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x05C0u|rd)); }
static inline void dec    (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0600u|rd)); }
static inline void dect   (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0640u|rd)); }
static inline void bl_abs (uint8_t* b, uint16_t* o, uint16_t addr) { emit(b,o,(uint16_t)(0x0680u|(2u<<4)|0)); emit(b,o,addr); }
static inline void swpb   (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x06C0u|rd)); }
static inline void seto   (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0700u|rd)); }
static inline void abs_r  (uint8_t* b, uint16_t* o, uint8_t rd)    { emit(b,o,(uint16_t)(0x0740u|rd)); }
static inline void rt     (uint8_t* b, uint16_t* o)                { emit(b,o,(uint16_t)(0x0440u|(1u<<4)|11u)); }

/* Shift format: 0000 1ooo CCCC WWWW  (C=count in bits 7-4, W=register in bits 3-0) */
static inline void sra    (uint8_t* b, uint16_t* o, uint8_t rd, uint8_t c) { emit(b,o,(uint16_t)(0x0800u|((uint16_t)(c&0xF)<<4)|(rd&0xF))); }
static inline void srl    (uint8_t* b, uint16_t* o, uint8_t rd, uint8_t c) { emit(b,o,(uint16_t)(0x0900u|((uint16_t)(c&0xF)<<4)|(rd&0xF))); }
static inline void sla    (uint8_t* b, uint16_t* o, uint8_t rd, uint8_t c) { emit(b,o,(uint16_t)(0x0A00u|((uint16_t)(c&0xF)<<4)|(rd&0xF))); }
static inline void src_op (uint8_t* b, uint16_t* o, uint8_t rd, uint8_t c) { emit(b,o,(uint16_t)(0x0B00u|((uint16_t)(c&0xF)<<4)|(rd&0xF))); }

/* Jump format: 0001 CCCC DDDDDDDD. The condition nibble is emitted from the index both
   cores dispatch on - handle_branch_group in gpu/tms9900.c, JMPTBL in thumb9900_*.S,
   which agree row for row - rather than written out per instruction: three of the
   hand-written constants here were wrong, and because those three encoders were never
   called, nothing said so. 0x1A00 is JL not JLT, 0x1C00 is JOP not JOC, and 0x1D00 is
   SBO - a no-op, so a test written with it would have proved nothing at all. */
static inline void jcc(uint8_t* b, uint16_t* o, uint8_t cond, int8_t off)
{
  emit(b, o, (uint16_t)(0x1000u | ((uint16_t)(cond & 0xF) << 8) | (uint8_t)off));
}

static inline void jmp    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x0,off); }
static inline void jlt    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x1,off); }
static inline void jle    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x2,off); }
static inline void jeq    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x3,off); }
static inline void jhe    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x4,off); }
static inline void jgt    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x5,off); }
static inline void jne    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x6,off); }
static inline void jnc    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x7,off); }
static inline void joc    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x8,off); }
static inline void jno    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0x9,off); }
static inline void jl     (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0xA,off); }
static inline void jh     (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0xB,off); }
static inline void jop    (uint8_t* b, uint16_t* o, int8_t off) { jcc(b,o,0xC,off); }

static inline void coc    (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x2000u|((uint16_t)rd<<6)|rs)); }
static inline void czc    (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x2400u|((uint16_t)rd<<6)|rs)); }
static inline void xor_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x2800u|((uint16_t)rd<<6)|rs)); }
static inline void pix    (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x2C00u|((uint16_t)rd<<6)|rs)); }
static inline void mpy    (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x3800u|((uint16_t)rd<<6)|rs)); }
static inline void div_op (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x3C00u|((uint16_t)rd<<6)|rs)); }

/* Format 1. The byte forms sit 0x1000 above their word form and address the operand's
   EVEN byte, which for a register operand is its high byte. */
static inline void szc_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x4000u|((uint16_t)rd<<6)|rs)); }
static inline void szcb_rr(uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x5000u|((uint16_t)rd<<6)|rs)); }
static inline void sub_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x6000u|((uint16_t)rd<<6)|rs)); }
static inline void sb_rr  (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x7000u|((uint16_t)rd<<6)|rs)); }
static inline void cb_rr  (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0x9000u|((uint16_t)rd<<6)|rs)); }
static inline void add_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xA000u|((uint16_t)rd<<6)|rs)); }
static inline void ab_rr  (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xB000u|((uint16_t)rd<<6)|rs)); }
static inline void mov_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xC000u|((uint16_t)rd<<6)|rs)); }
static inline void mov_ir (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xC000u|((uint16_t)rd<<6)|(1u<<4)|rs)); }
static inline void mov_ri (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xC000u|((uint16_t)(0x10u|rd)<<6)|rs)); }
static inline void mov_ar (uint8_t* b, uint16_t* o, uint16_t addr, uint8_t rd) { emit(b,o,(uint16_t)(0xC000u|((uint16_t)rd<<6)|(2u<<4)|0)); emit(b,o,addr); }
static inline void movb_rr(uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xD000u|((uint16_t)rd<<6)|rs)); }
static inline void soc_rr (uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xE000u|((uint16_t)rd<<6)|rs)); }
static inline void socb_rr(uint8_t* b, uint16_t* o, uint8_t rs, uint8_t rd) { emit(b,o,(uint16_t)(0xF000u|((uint16_t)rd<<6)|rs)); }

/* -------------------------------------------------------------------------
 * Test groups - each test prints its name, runs ASM then C, reports PASS/FAIL
 * ---------------------------------------------------------------------- */

static void test_data_transfer(void)
{
  printf("\n=== Data Transfer ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* LI R0, 0x1234 */
  printf("  LI R0,0x1234\n");
  n=0; li(p,&n,0,0x1234); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("LI R0,0x1234 [ASM]", 0, 0x1234);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("LI R0,0x1234 [C]",   0, 0x1234);

  /* MOV R0, R1 */
  printf("  MOV R0,R1\n");
  n=0; li(p,&n,0,0xABCD); mov_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("MOV R0->R1", 1, 0xABCD);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("MOV R0->R1", 1, 0xABCD);

  /* MOV indirect: *R0 -> R1 (R0 points to SCRATCH, SCRATCH holds 0xBEEF) */
  printf("  MOV *R0,R1\n");
  n=0; mov_ir(p,&n,0,1); emit(p,&n,IDLE);
  { uint16_t regs[16]={0}; regs[0]=SCRATCH;
    setup(regs); w16(SCRATCH,0xBEEF); load_prog(p,n);
    run_asm(); CHECK_REG("MOV *R0->R1", 1, 0xBEEF);
    setup(regs); w16(SCRATCH,0xBEEF); load_prog(p,n);
    run_c();   CHECK_REG("MOV *R0->R1", 1, 0xBEEF); }

  /* MOV R0, *R1 (store to address in R1) */
  printf("  MOV R0,*R1\n");
  n=0; mov_ri(p,&n,0,1); emit(p,&n,IDLE);
  { uint16_t regs[16]={0}; regs[0]=0x1234; regs[1]=SCRATCH;
    setup(regs); load_prog(p,n); run_asm(); CHECK_MEM16("MOV R0->*R1", SCRATCH, 0x1234);
    setup(regs); load_prog(p,n); run_c();   CHECK_MEM16("MOV R0->*R1", SCRATCH, 0x1234); }

  /* MOV @addr, R1 (absolute load) */
  printf("  MOV @addr,R1\n");
  n=0; mov_ar(p,&n,SCRATCH,1); emit(p,&n,IDLE);
  setup(NULL); w16(SCRATCH,0xCAFE); load_prog(p,n);
  run_asm(); CHECK_REG("MOV @abs->R1", 1, 0xCAFE);
  setup(NULL); w16(SCRATCH,0xCAFE); load_prog(p,n);
  run_c();   CHECK_REG("MOV @abs->R1", 1, 0xCAFE);

  /* MOV *R0+, R2 (auto-increment) */
  printf("  MOV *R0+,R2\n");
  n=0; emit(p,&n,(uint16_t)(0xC000u|((uint16_t)2<<6)|(3u<<4)|0)); emit(p,&n,IDLE); /* src=mode3/R0 */
  { uint16_t regs[16]={0}; regs[0]=SCRATCH;
    setup(regs); w16(SCRATCH,0x5A5A); load_prog(p,n);
    run_asm(); CHECK_REG("autoinc R0", 0, SCRATCH+2); CHECK_REG("autoinc R2", 2, 0x5A5A);
    setup(regs); w16(SCRATCH,0x5A5A); load_prog(p,n);
    run_c();   CHECK_REG("autoinc R0", 0, SCRATCH+2); CHECK_REG("autoinc R2", 2, 0x5A5A); }

  /* MOVB Rs, Rd - high byte of source copied to high byte of dest */
  printf("  MOVB R0,R1\n");
  n=0; li(p,&n,0,0x5500); movb_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("MOVB R0->R1", 1, 0x5500);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("MOVB R0->R1", 1, 0x5500);
}

static void test_arithmetic(void)
{
  printf("\n=== Arithmetic ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* A: basic add */
  printf("  A R0,R1 (3+4=7)\n");
  n=0; li(p,&n,0,3); li(p,&n,1,4); add_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("A 3+4=7", 1, 7);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("A 3+4=7", 1, 7);

  /* A: carry (0xFFFF + 1 = 0, carry set) */
  printf("  A carry (0xFFFF+1)\n");
  n=0; li(p,&n,0,0xFFFF); li(p,&n,1,1); add_rr(p,&n,0,1); stst(p,&n,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("ADD carry result", 1, 0);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("ADD carry result", 1, 0);
  /* carry bit = 0x10 (C flag) in stst word */
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X C-bit missing",st);
    check("ADD carry flag [ASM]", (st&0x1000)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X C-bit missing",st);
    check("ADD carry flag [C]",   (st&0x1000)!=0, _det); }

  /* S: subtract */
  printf("  S R0,R1 (5-3=2)\n");
  n=0; li(p,&n,0,3); li(p,&n,1,5); sub_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("S 5-3=2", 1, 2);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("S 5-3=2", 1, 2);

  /* NEG */
  printf("  NEG R0 (1->0xFFFF)\n");
  n=0; li(p,&n,0,1); neg(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("NEG 1", 0, 0xFFFF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("NEG 1", 0, 0xFFFF);

  /* ABS positive */
  printf("  ABS R0 (0x0005)\n");
  n=0; li(p,&n,0,5); abs_r(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("ABS pos", 0, 5);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("ABS pos", 0, 5);

  /* ABS negative */
  printf("  ABS R0 (0xFFFB->5)\n");
  n=0; li(p,&n,0,0xFFFB); abs_r(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("ABS neg", 0, 5);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("ABS neg", 0, 5);

  /* INC */
  printf("  INC R0 (4->5)\n");
  n=0; li(p,&n,0,4); inc(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("INC", 0, 5);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("INC", 0, 5);

  /* INCT */
  printf("  INCT R0 (4->6)\n");
  n=0; li(p,&n,0,4); inct(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("INCT", 0, 6);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("INCT", 0, 6);

  /* DEC */
  printf("  DEC R0 (5->4)\n");
  n=0; li(p,&n,0,5); dec(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("DEC", 0, 4);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("DEC", 0, 4);

  /* DECT */
  printf("  DECT R0 (6->4)\n");
  n=0; li(p,&n,0,6); dect(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("DECT", 0, 4);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("DECT", 0, 4);

  /* AI */
  printf("  AI R0,0x10 (5+16=21)\n");
  n=0; li(p,&n,0,5); ai(p,&n,0,0x10); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("AI", 0, 21);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("AI", 0, 21);

  /* MPY */
  printf("  MPY R1,R0 (3*4=12)\n");
  n=0; li(p,&n,0,3); li(p,&n,1,4); mpy(p,&n,1,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("MPY hi", 0, 0); CHECK_REG("MPY lo", 1, 12);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("MPY hi", 0, 0); CHECK_REG("MPY lo", 1, 12);

  /* DIV: 12/4=3 rem 0 */
  printf("  DIV R2,R0 (12/4=3)\n");
  n=0; li(p,&n,0,0); li(p,&n,1,12); li(p,&n,2,4); div_op(p,&n,2,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("DIV quot", 0, 3); CHECK_REG("DIV rem", 1, 0);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("DIV quot", 0, 3); CHECK_REG("DIV rem", 1, 0);

  /* AB / SB - the byte arithmetic pair, on a register's HIGH byte, with a low half
     that has to survive. No carry out of the byte here: that is a separate rule from
     the word forms and is what the low half proves. */
  printf("  AB R0,R1 (0x01+0x02 in the high byte)\n");
  n=0; li(p,&n,0,0x0100); li(p,&n,1,0x0234); ab_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("AB", 1, 0x0334);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("AB", 1, 0x0334);

  printf("  SB R0,R1 (0x05-0x02 in the high byte)\n");
  n=0; li(p,&n,0,0x0200); li(p,&n,1,0x0534); sb_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SB", 1, 0x0334);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SB", 1, 0x0334);

  /* DIV overflow, both ways in. The dividend is the register PAIR, so the rule is
     "divisor greater than the high word" - and a zero divisor is the degenerate case
     of it. Either way the pair is left alone, which is the part worth pinning: a core
     that computed first and checked after would have written a quotient here. */
  printf("  DIV by zero (overflow, operands unchanged)\n");
  n=0; li(p,&n,0,1); li(p,&n,1,2); li(p,&n,2,0); div_op(p,&n,2,0); stst(p,&n,3); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("DIV/0 hi", 0, 1); CHECK_REG("DIV/0 lo", 1, 2);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("DIV/0 hi", 0, 1); CHECK_REG("DIV/0 lo", 1, 2);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((3));
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("DIV/0 OV [ASM]", (st&0x0800)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((3));
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("DIV/0 OV [C]",   (st&0x0800)!=0, _det); }

  printf("  DIV quotient too wide (overflow)\n");
  n=0; li(p,&n,0,5); li(p,&n,1,0); li(p,&n,2,4); div_op(p,&n,2,0); stst(p,&n,3); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("DIV OV hi", 0, 5); CHECK_REG("DIV OV lo", 1, 0);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("DIV OV hi", 0, 5); CHECK_REG("DIV OV lo", 1, 0);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((3));
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("DIV wide OV [ASM]", (st&0x0800)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((3));
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("DIV wide OV [C]",   (st&0x0800)!=0, _det); }

  /* NEG 0x8000 -> overflow */
  printf("  NEG 0x8000 (overflow)\n");
  n=0; li(p,&n,0,0x8000); neg(p,&n,0); stst(p,&n,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("NEG 0x8000 result", 0, 0x8000);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("NEG 0x8000 result", 0, 0x8000);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("NEG 0x8000 OV [ASM]", (st&0x0800)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("NEG 0x8000 OV [C]",   (st&0x0800)!=0, _det); }
}

static void test_logical(void)
{
  printf("\n=== Logical ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* SZC (AND NOT) */
  printf("  SZC R0,R1\n");
  n=0; li(p,&n,0,0x00FF); li(p,&n,1,0xFFFF); szc_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SZC", 1, 0xFF00);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SZC", 1, 0xFF00);

  /* SOC (OR) */
  printf("  SOC R0,R1\n");
  n=0; li(p,&n,0,0x0F0F); li(p,&n,1,0xF0F0); soc_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SOC", 1, 0xFFFF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SOC", 1, 0xFFFF);

  /* XOR */
  printf("  XOR R0,R1\n");
  n=0; li(p,&n,0,0xAAAA); li(p,&n,1,0xFFFF); xor_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("XOR", 1, 0x5555);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("XOR", 1, 0x5555);

  /* INV */
  printf("  INV R0\n");
  n=0; li(p,&n,0,0xAAAA); inv(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("INV", 0, 0x5555);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("INV", 0, 0x5555);

  /* CLR */
  printf("  CLR R0\n");
  n=0; li(p,&n,0,0x1234); clr(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("CLR", 0, 0);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("CLR", 0, 0);

  /* SETO */
  printf("  SETO R0\n");
  n=0; seto(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SETO", 0, 0xFFFF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SETO", 0, 0xFFFF);

  /* ANDI */
  printf("  ANDI R0,0x0F0F\n");
  n=0; li(p,&n,0,0xFFFF); andi_op(p,&n,0,0x0F0F); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("ANDI", 0, 0x0F0F);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("ANDI", 0, 0x0F0F);

  /* ORI */
  printf("  ORI R0,0xFF00\n");
  n=0; li(p,&n,0,0x00FF); ori_op(p,&n,0,0xFF00); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("ORI", 0, 0xFFFF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("ORI", 0, 0xFFFF);

  /* COC - EQ set if (src & dst)==src */
  printf("  COC R0,R1 (match)\n");
  n=0; li(p,&n,0,0x0F0F); li(p,&n,1,0xFFFF); coc(p,&n,0,1); stst(p,&n,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("COC EQ [ASM]", (st&0x2000)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("COC EQ [C]",   (st&0x2000)!=0, _det); }

  /* CZC - EQ set when every bit the mask sets is zero in the destination. The
     complement of COC above, and the only other instruction in that group. */
  printf("  CZC R0,R1 (all clear)\n");
  n=0; li(p,&n,0,0x00FF); li(p,&n,1,0xFF00); czc(p,&n,0,1); stst(p,&n,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("CZC EQ [ASM]", (st&0x2000)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("CZC EQ [C]",   (st&0x2000)!=0, _det); }

  printf("  CZC R0,R1 (one bit set)\n");
  n=0; li(p,&n,0,0x00FF); li(p,&n,1,0xFF01); czc(p,&n,0,1); stst(p,&n,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit should be clear",st);
    check("CZC not EQ [ASM]", (st&0x2000)==0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit should be clear",st);
    check("CZC not EQ [C]",   (st&0x2000)==0, _det); }

  /* The byte forms of SZC and SOC. A register operand's byte is its HIGH byte, so the
     low half must come through untouched - which is the half a word-wide
     implementation of these would quietly clobber. */
  printf("  SZCB R0,R1\n");
  n=0; li(p,&n,0,0x0F00); li(p,&n,1,0xFF55); szcb_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SZCB", 1, 0xF055);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SZCB", 1, 0xF055);

  printf("  SOCB R0,R1\n");
  n=0; li(p,&n,0,0x0F00); li(p,&n,1,0xF055); socb_rr(p,&n,0,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SOCB", 1, 0xFF55);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SOCB", 1, 0xFF55);

  /* CB (compare byte) - sets EQ when high bytes match */
  printf("  CB R0,R1 (equal)\n");
  n=0; li(p,&n,0,0xAA00); li(p,&n,1,0xAAFF); cb_rr(p,&n,0,1); stst(p,&n,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("CB EQ [ASM]", (st&0x2000)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16((2));
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("CB EQ [C]",   (st&0x2000)!=0, _det); }
}

static void test_shifts(void)
{
  printf("\n=== Shifts ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* SRA 4 */
  printf("  SRA R0,4\n");
  n=0; li(p,&n,0,0x8000); sra(p,&n,0,4); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SRA 4", 0, 0xF800);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SRA 4", 0, 0xF800);

  /* SRL 4 */
  printf("  SRL R0,4\n");
  n=0; li(p,&n,0,0x8000); srl(p,&n,0,4); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SRL 4", 0, 0x0800);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SRL 4", 0, 0x0800);

  /* SLA 4 */
  printf("  SLA R0,4\n");
  n=0; li(p,&n,0,0x0001); sla(p,&n,0,4); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SLA 4", 0, 0x0010);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SLA 4", 0, 0x0010);

  /* SRC 4 */
  printf("  SRC R0,4\n");
  n=0; li(p,&n,0,0x1234); src_op(p,&n,0,4); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SRC 4", 0, 0x4123);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SRC 4", 0, 0x4123);

  /* SRA by R0 (count=0 means use R0 low nibble) */
  printf("  SRA R1,R0 (count from R0)\n");
  n=0; li(p,&n,0,4); li(p,&n,1,0x8000); sra(p,&n,1,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SRA R0-count", 1, 0xF800);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SRA R0-count", 1, 0xF800);

  /* SLA overflow flag */
  printf("  SLA overflow (0x4000<<1)\n");
  n=0; li(p,&n,0,0x4000); sla(p,&n,0,1); stst(p,&n,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("SLA OV [ASM]", (st&0x0800)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X OV-bit missing",st);
    check("SLA OV [C]",   (st&0x0800)!=0, _det); }
}

static void test_branches(void)
{
  printf("\n=== Branches ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* CI + JEQ taken: skip LI R0,0xDEAD, R0 stays 0 */
  printf("  CI/JEQ taken\n");
  n=0;
  li(p,&n,0,5); ci(p,&n,0,5);      /* R0=5; CI R0,5 -> EQ */
  jeq(p,&n,2);                       /* JEQ +2 words -> skip next LI */
  li(p,&n,0,0xDEAD);                /* should be skipped */
  emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("JEQ taken", 0, 5);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("JEQ taken", 0, 5);

  /* CI + JEQ not taken: R0 gets overwritten */
  printf("  CI/JEQ not taken\n");
  n=0;
  li(p,&n,0,5); ci(p,&n,0,6);      /* R0=5; CI R0,6 -> not EQ */
  jeq(p,&n,2);                       /* JEQ not taken */
  li(p,&n,0,0x1111);                /* R0 = 0x1111 */
  emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("JEQ not taken", 0, 0x1111);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("JEQ not taken", 0, 0x1111);

  /* JNE loop (count down from 3 to 0) */
  printf("  JNE loop (3 iters)\n");
  n=0;
  li(p,&n,0,3);                     /* R0=3 */
  /* loop: DEC R0 (2 bytes), CI R0,0 (4 bytes), JNE -4 (2 bytes) = 8 bytes */
  dec(p,&n,0);                       /* 2 bytes @ +4 */
  ci(p,&n,0,0);                      /* 4 bytes @ +6 */
  jne(p,&n,(int8_t)(-4));            /* PC after=+12, target=+12+(-4*2)=+4 (DEC) */
  emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("JNE loop R0", 0, 0);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("JNE loop R0", 0, 0);

  /* BL / RT */
  printf("  BL/RT\n");
  /* Program: LI R0,0; BL @sub; IDLE
   *   sub: LI R0,0xBEEF; RT */
  uint16_t sub_off = 0;
  n=0;
  li(p,&n,0,0);
  uint16_t bl_off = n; bl_abs(p,&n,0); /* BL @0 - patch below */
  emit(p,&n,IDLE);
  sub_off = n;
  li(p,&n,0,0xBEEF);
  rt(p,&n);
  /* patch BL target: absolute address of sub = PROG + sub_off */
  uint16_t sub_addr = PROG + sub_off;
  p[bl_off+2] = (uint8_t)(sub_addr>>8);
  p[bl_off+3] = (uint8_t)(sub_addr&0xFF);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("BL/RT R0", 0, 0xBEEF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("BL/RT R0", 0, 0xBEEF);

  /* B *Rn - the register holds the target. RT is this instruction with Rn=R11, so a
     core can pass the BL/RT case above and still have the general form wrong. */
  printf("  B *R5\n");
  n=0;
  uint16_t li5_off = n;                /* the immediate is the word after the opcode */
  li(p,&n,5,0);                        /* patched below to the target address */
  b_ind(p,&n,5);
  li(p,&n,0,0xDEAD);                   /* skipped when the branch works */
  emit(p,&n,IDLE);
  uint16_t bind_target = (uint16_t)(PROG + n);
  li(p,&n,0,0xB00B);
  emit(p,&n,IDLE);
  p[li5_off+2] = (uint8_t)(bind_target >> 8);
  p[li5_off+3] = (uint8_t)(bind_target & 0xFF);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("B *R5", 0, 0xB00B);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("B *R5", 0, 0xB00B);

  /* B @addr - same target, symbolic operand, and no link register written */
  printf("  B @addr\n");
  n=0;
  uint16_t babs_off = n;
  b_abs(p,&n,0);                       /* patched below */
  li(p,&n,0,0xDEAD);                   /* skipped */
  emit(p,&n,IDLE);
  uint16_t babs_target = (uint16_t)(PROG + n);
  li(p,&n,0,0xCAFE);
  emit(p,&n,IDLE);
  p[babs_off+2] = (uint8_t)(babs_target >> 8);
  p[babs_off+3] = (uint8_t)(babs_target & 0xFF);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("B @addr", 0, 0xCAFE);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("B @addr", 0, 0xCAFE);
}

/* Every encodable jump condition, taken and not taken. Worth its own group because the
   conditions are the part a hand-written core gets subtly wrong: JLT and JL differ only
   in signedness, JLE and JHE are the two that also fire on EQ, and JOP reads a flag only
   the byte operations write. */
static void test_jumps(void)
{
  printf("\n=== Jump conditions ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* Each case sets the flags, jumps two words over a marker LI, then reads R1: taken
     leaves it at zero, not taken leaves the marker. The jump must be the last thing
     emitted before the check. */
#define CHECK_JUMP(lbl, taken) do { \
  li(p,&n,1,0xDEAD); emit(p,&n,IDLE); \
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG(lbl, 1, (taken) ? 0 : 0xDEAD); \
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG(lbl, 1, (taken) ? 0 : 0xDEAD); \
} while(0)

  printf("  JMP\n");
  n=0; jmp(p,&n,2);                                    CHECK_JUMP("JMP", 1);

  /* CI leaves LGT (unsigned >), AGT (signed >) and EQ. -1 is unsigned-high and
     signed-low at once, which is what separates the two families. */
  printf("  JLT / JGT (signed)\n");
  n=0; li(p,&n,0,0xFFFF); ci(p,&n,0,1); jlt(p,&n,2);   CHECK_JUMP("JLT taken", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,3); jlt(p,&n,2);   CHECK_JUMP("JLT not taken", 0);
  n=0; li(p,&n,0,5);      ci(p,&n,0,3); jgt(p,&n,2);   CHECK_JUMP("JGT taken", 1);
  n=0; li(p,&n,0,0xFFFF); ci(p,&n,0,1); jgt(p,&n,2);   CHECK_JUMP("JGT not taken", 0);

  printf("  JL / JH (unsigned)\n");
  n=0; li(p,&n,0,1);      ci(p,&n,0,5); jl(p,&n,2);    CHECK_JUMP("JL taken", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,1); jl(p,&n,2);    CHECK_JUMP("JL not taken", 0);
  n=0; li(p,&n,0,5);      ci(p,&n,0,1); jh(p,&n,2);    CHECK_JUMP("JH taken", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,5); jh(p,&n,2);    CHECK_JUMP("JH not taken", 0);

  /* The two that also fire on EQ */
  printf("  JLE / JHE\n");
  n=0; li(p,&n,0,1);      ci(p,&n,0,5); jle(p,&n,2);   CHECK_JUMP("JLE on less", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,5); jle(p,&n,2);   CHECK_JUMP("JLE on equal", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,1); jle(p,&n,2);   CHECK_JUMP("JLE not taken", 0);
  n=0; li(p,&n,0,5);      ci(p,&n,0,1); jhe(p,&n,2);   CHECK_JUMP("JHE on greater", 1);
  n=0; li(p,&n,0,5);      ci(p,&n,0,5); jhe(p,&n,2);   CHECK_JUMP("JHE on equal", 1);
  n=0; li(p,&n,0,1);      ci(p,&n,0,5); jhe(p,&n,2);   CHECK_JUMP("JHE not taken", 0);

  printf("  JOC / JNC\n");
  n=0; li(p,&n,0,0xFFFF); ai(p,&n,0,1); joc(p,&n,2);   CHECK_JUMP("JOC taken", 1);
  n=0; li(p,&n,0,0);      ai(p,&n,0,1); joc(p,&n,2);   CHECK_JUMP("JOC not taken", 0);
  n=0; li(p,&n,0,0);      ai(p,&n,0,1); jnc(p,&n,2);   CHECK_JUMP("JNC taken", 1);
  n=0; li(p,&n,0,0xFFFF); ai(p,&n,0,1); jnc(p,&n,2);   CHECK_JUMP("JNC not taken", 0);

  /* 0x7FFF+1 is the signed overflow that is not a carry, so this separates the two */
  printf("  JNO\n");
  n=0; li(p,&n,0,1);      ai(p,&n,0,1); jno(p,&n,2);   CHECK_JUMP("JNO taken", 1);
  n=0; li(p,&n,0,0x7FFF); ai(p,&n,0,1); jno(p,&n,2);   CHECK_JUMP("JNO not taken", 0);

  /* Parity comes from CB's SOURCE byte: 0x01 is one bit, 0x03 is two */
  printf("  JOP\n");
  n=0; li(p,&n,2,0x0100); li(p,&n,3,0); cb_rr(p,&n,2,3); jop(p,&n,2);
                                                        CHECK_JUMP("JOP taken", 1);
  n=0; li(p,&n,2,0x0300); li(p,&n,3,0); cb_rr(p,&n,2,3); jop(p,&n,2);
                                                        CHECK_JUMP("JOP not taken", 0);

#undef CHECK_JUMP
}

static void test_misc(void)
{
  printf("\n=== Misc ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* SWPB */
  printf("  SWPB R0\n");
  n=0; li(p,&n,0,0x1234); swpb(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("SWPB", 0, 0x3412);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("SWPB", 0, 0x3412);

  /* STST */
  printf("  STST R0 (after EQ)\n");
  n=0; li(p,&n,0,5); ci(p,&n,0,5); stst(p,&n,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("STST EQ [ASM]", (st&0x2000)!=0, _det); }
  setup(NULL); load_prog(p,n); run_c();   { uint16_t st=reg16(1);
    snprintf(_det,sizeof(_det),"ST=%04X EQ-bit missing",st);
    check("STST EQ [C]",   (st&0x2000)!=0, _det); }

  printf("  STWP R0 (a NOP)\n");
  n=0; li(p,&n,0,0x5A5A); stwp(p,&n,0); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("STWP", 0, 0x5A5A);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("STWP", 0, 0x5A5A);

  /* X - the operand's VALUE is the instruction. R5 holds INC R0 (0x0580), so a core
     that executed it correctly increments R0 without ever fetching 0x0580 from the
     program stream. */
  printf("  X R5 (executing INC R0)\n");
  n=0; li(p,&n,5,0x0580); li(p,&n,0,5); x_reg(p,&n,5); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("X INC R0", 0, 6);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("X INC R0", 0, 6);

  printf("  LWPI (immediate consumed, registers stay put)\n");
  n=0; lwpi(p,&n,SCRATCH); li(p,&n,0,0x1234); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm();
    CHECK_REG("LWPI then LI", 0, 0x1234); CHECK_MEM16("LWPI no move", SCRATCH, 0);
  setup(NULL); load_prog(p,n); run_c();
    CHECK_REG("LWPI then LI", 0, 0x1234); CHECK_MEM16("LWPI no move", SCRATCH, 0);

  /* LIMI - this core has no interrupt mask, so the only thing it can get wrong is the
     immediate word: consume it and the LI below runs, fetch it as an opcode and the
     program derails. That is exactly the failure worth a test. */
  printf("  LIMI (immediate consumed)\n");
  n=0; limi(p,&n,2); li(p,&n,0,7); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("LIMI then LI", 0, 7);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("LIMI then LI", 0, 7);
}

/* PIX in BL mode, on the three things a byte-per-four-pixels layer decides:
   the row stride, which pixel of the byte, and where the address wraps. A
   width that is not a multiple of four is what separates the stride from the
   pixel count, so every case here uses one. */
static void test_pix(void)
{
  printf("\n=== F18A PIX (BL) ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /* Address only: VR35=10 is a stride of 3 bytes, so (x=5,y=3) is byte 10. */
  printf("  PIX address, VR35=10\n");
  n=0; li(p,&n,1,0x0503); li(p,&n,2,0x4000); pix(p,&n,1,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0x6020]=0; mem[0x6023]=10;
  run_asm(); CHECK_REG("PIX addr", 2, 0x000A);
  setup(NULL); load_prog(p,n); mem[0x6020]=0; mem[0x6023]=10;
  run_c();   CHECK_REG("PIX addr", 2, 0x000A);

  /* VR32=0xFF puts the layer at 0x3FC0, so row 100 leaves 16KB and wraps. */
  printf("  PIX address wraps at 16KB\n");
  n=0; li(p,&n,1,0x0064); li(p,&n,2,0x4000); pix(p,&n,1,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0x6020]=0xFF; mem[0x6023]=4;
  run_asm(); CHECK_REG("PIX wrap", 2, 0x0024);
  setup(NULL); load_prog(p,n); mem[0x6020]=0xFF; mem[0x6023]=4;
  run_c();   CHECK_REG("PIX wrap", 2, 0x0024);

  /* Colour 3 at x=5 is the second pixel of the byte, whatever the stride. */
  printf("  PIX write, colour 3 at x=5\n");
  n=0; li(p,&n,1,0x0503); li(p,&n,2,0x0003); pix(p,&n,1,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0x6020]=0; mem[0x6023]=10;
  run_asm(); CHECK_MEM8("PIX write", 0x000A, 0x30);
  setup(NULL); load_prog(p,n); mem[0x6020]=0; mem[0x6023]=10;
  run_c();   CHECK_MEM8("PIX write", 0x000A, 0x30);
}

static void test_blwp(void)
{
  printf("\n=== BLWP/RTWP ===\n");
  uint8_t p[MAX_PROG*4]; uint16_t n;

  uint16_t vec_off  = 0x10;
  uint16_t sub_off  = 0x40;
  uint16_t sub_addr = PROG + sub_off;

  printf("  BLWP @vec (a NOP, operand consumed)\n");
  memset(p, 0, sizeof(p));
  n = 0;
  blwp(p, &n, PROG + vec_off);
  li(p, &n, 0, 0x1111);
  emit(p, &n, IDLE);
  p[vec_off+2] = (uint8_t)(sub_addr >> 8);
  p[vec_off+3] = (uint8_t)(sub_addr & 0xFF);
  n = sub_off;
  li(p, &n, 3, 0xD0AE);
  emit(p, &n, IDLE);
  setup(NULL); load_prog(p, n); run_asm();
  CHECK_REG("BLWP then LI", 0, 0x1111); CHECK_REG("BLWP no call", 3, 0);
  setup(NULL); load_prog(p, n); run_c();
  CHECK_REG("BLWP then LI", 0, 0x1111); CHECK_REG("BLWP no call", 3, 0);

  printf("  RTWP (PC from R14, ST from R15)\n");
  memset(p, 0, sizeof(p));
  n = 0;
  li(p, &n, 14, sub_addr | 1);
  li(p, &n, 15, 0x2000);
  rtwp(p, &n);
  li(p, &n, 0, 0xDEAD);
  emit(p, &n, IDLE);
  n = sub_off;
  stst(p, &n, 1);
  emit(p, &n, IDLE);
  setup(NULL); load_prog(p, n); run_asm();
  CHECK_REG("RTWP PC", 0, 0); CHECK_REG("RTWP ST", 1, 0x2000);
  setup(NULL); load_prog(p, n); run_c();
  CHECK_REG("RTWP PC", 0, 0); CHECK_REG("RTWP ST", 1, 0x2000);
}

/*
 * The address decode above 16KB, which only the F18A personality has: a PICO9918 backs
 * the whole 64KB with RAM, so the same programs have to reach plain memory there. The
 * flat half runs against both cores, because agreeing with the assembly core is the
 * point of it; the F18A half is the C core's alone, since asking an assembly core for a
 * decode it does not have would be asserting a difference.
 */
static void test_decode_flat(void)
{
  printf("\n=== PICO9918 flat memory ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  printf("  above the F18A's GRAM window is memory\n");
  n=0; li(p,&n,1,0x4800); li(p,&n,2,0xBEEF); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_MEM16(">4800 [ASM]", 0x4800, 0xBEEF);
  setup(NULL); load_prog(p,n); run_c();   CHECK_MEM16(">4800 [C]",   0x4800, 0xBEEF);

  printf("  the palette window does not mirror\n");
  n=0; li(p,&n,1,0x5F82); li(p,&n,2,0x1234); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_asm(); CHECK_MEM16(">5F82 [ASM]", 0x5F82, 0x1234);
  setup(NULL); load_prog(p,n); run_c();   CHECK_MEM16(">5F82 [C]",   0x5F82, 0x1234);

  printf("  the scanline byte is writable, and >C000 up is there at all\n");
  n=0; li(p,&n,1,0x7000); li(p,&n,2,0x0102); mov_ri(p,&n,2,1);
  li(p,&n,3,0xD000); li(p,&n,4,0x0304); mov_ri(p,&n,4,3); mov_ar(p,&n,0xC010,5);
  emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0xC010]=0x77; mem[0xC011]=0x88;
  run_asm(); CHECK_MEM16(">7000 [ASM]", 0x7000, 0x0102);
  CHECK_MEM16(">D000 [ASM]", 0xD000, 0x0304); CHECK_REG(">C010 [ASM]", 5, 0x7788);
  setup(NULL); load_prog(p,n); mem[0xC010]=0x77; mem[0xC011]=0x88;
  run_c();   CHECK_MEM16(">7000 [C]",   0x7000, 0x0102);
  CHECK_MEM16(">D000 [C]",   0xD000, 0x0304); CHECK_REG(">C010 [C]",   5, 0x7788);
}

#if PICO9918_V9938_BASE
static void test_fetch_flat(void)
{
  printf("\n=== V9938 base: fetch is flat, data is paged (C core) ===\n");
  static uint8_t slot[TMS9900_PAGE_BYTES];
  uint8_t p[MAX_PROG]; uint16_t n;

  printf("  code in a state page runs from VRAM, as the Thumb cores fetch it\n");
  setup(NULL);
  n=0; b_abs(p,&n,0x6040); load_prog(p,n);
  n=0; li(p,&n,2,0x1234); mov_ar(p,&n,0x6050,3); emit(p,&n,IDLE); memcpy(mem + 0x6040, p, n);
  memset(slot, 0, sizeof(slot));
  for (int i = 0x40; i < 0x50; i += 2) { slot[i] = IDLE >> 8; slot[i + 1] = IDLE & 0xFF; }
  slot[0x50] = 0xAB; slot[0x51] = 0xCD;
  statePage = slot; run_c(); statePage = NULL;
  CHECK_REG("fetch >6040 from VRAM", 2, 0x1234);
  CHECK_REG("read >6050 from the slot", 3, 0xABCD);
}
#endif

static void test_decode(void)
{
  printf("\n=== F18A address decode (C core) ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;
  f18aMemory = true;

  printf("  GRAM is 2KB, mirrored\n");
  n=0; li(p,&n,1,0x4800); li(p,&n,2,0xBEEF); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_c(); CHECK_MEM16("GRAM >4800", 0x4000, 0xBEEF);

  printf("  palette is 128 bytes, mirrored\n");
  n=0; li(p,&n,1,0x5F82); li(p,&n,2,0x1234); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_c(); CHECK_MEM16("palette >5F82", 0x5002, 0x1234);

  printf("  registers are 64, mirrored\n");
  n=0; li(p,&n,1,0x6F44); li(p,&n,2,0xAA55); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_c(); CHECK_MEM16("register >6F44", 0x6004, 0xAA55);

  printf("  DMA ports are 16, mirrored\n");
  n=0; li(p,&n,1,0x8F14); li(p,&n,2,0x0102); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); run_c(); CHECK_MEM16("DMA >8F14", 0x8004, 0x0102);

  printf("  scanline and blanking are read-only\n");
  n=0; li(p,&n,1,0x7000); clr(p,&n,2); mov_ri(p,&n,2,1); mov_ir(p,&n,1,3); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0x7000]=0x5A; mem[0x7001]=0xA5;
  run_c(); CHECK_MEM16("scanline write dropped", 0x7000, 0x5AA5);
  CHECK_REG("scanline read", 3, 0x5AA5);

  printf("  version reads the byte the host reads from SR14\n");
  n=0; mov_ar(p,&n,0xA246,2); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0xB00E]=0x1A; run_c(); CHECK_REG("version >A246", 2, 0x1A1A);

  printf("  GPU status is the low seven bits of SR2\n");
  n=0; li(p,&n,1,0xB000); li(p,&n,2,0x2A3F); mov_ri(p,&n,2,1); emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0xB002]=0x80; run_c();
  CHECK_MEM8("status >B000 -> SR2", 0xB002, 0xBF);
  CHECK_MEM8("status left SR0 alone", 0xB000, 0x00);

  printf("  nothing is there above >BFFF\n");
  n=0; mov_ar(p,&n,0xC010,2); li(p,&n,1,0xD000); li(p,&n,3,0xFFFF); mov_ri(p,&n,3,1);
  emit(p,&n,IDLE);
  setup(NULL); load_prog(p,n); mem[0xC010]=0x77; mem[0xC011]=0x88;
  run_c(); CHECK_REG("read >C010", 2, 0x0000);
  CHECK_MEM16("write >D000 dropped", 0xD000, 0x0000);

  f18aMemory = false;
}

static void test_stress(void)
{
  printf("\n=== Stress: Fibonacci(10)=55 ===\n");
  uint8_t p[MAX_PROG]; uint16_t n;

  /*
   * R0=10 (counter), R1=0 (a), R2=1 (b)
   * loop: R3=R1; R3+=R2; R1=R2; R2=R3; DEC R0; CI R0,0; JNE loop
   * Each iteration: 4 MOV/DEC * 2 bytes + ADD 2 bytes + CI 4 bytes + JNE 2 bytes = 16 bytes
   * JNE offset = -8 words
   */
  printf("  Fibonacci(10)\n");
  n=0;
  li(p,&n,0,10); li(p,&n,1,0); li(p,&n,2,1);
  /* loop start (12 bytes in) */
  mov_rr(p,&n,1,3);    /* R3=R1    2 bytes */
  add_rr(p,&n,2,3);    /* R3+=R2   2 bytes */
  mov_rr(p,&n,2,1);    /* R1=R2    2 bytes */
  mov_rr(p,&n,3,2);    /* R2=R3    2 bytes */
  dec(p,&n,0);          /* R0--     2 bytes */
  ci(p,&n,0,0);         /* CI R0,0  4 bytes */
  jne(p,&n,(int8_t)(-8)); /* back 8 words=16 bytes to loop start */
  emit(p,&n,IDLE);

  setup(NULL); load_prog(p,n); run_asm(); CHECK_REG("Fib(10) [ASM]", 1, 55);
  setup(NULL); load_prog(p,n); run_c();   CHECK_REG("Fib(10) [C]",   1, 55);
}

/* =========================================================================
 * main
 * ====================================================================== */
int main(void)
{
#ifdef PICO_BUILD
  stdio_init_all();

#if defined(LIB_PICO_STDIO_USB)
  for (int i = 0; i < 100 && !stdio_usb_connected(); i++)
    sleep_ms(100);
#else
  sleep_ms(2000);
#endif
#endif

  printf("\n");
  printf("=========================================\n");
  printf("  TMS9900 Unit Tests                     \n");
#ifdef PICO_BUILD
  printf("  ASM core (%-4s) vs C core              \n", TMS9900_ASM_CORE);
#else
  printf("  portable C core, both passes            \n");
#endif
  printf("=========================================\n");

  test_data_transfer();
  test_arithmetic();
  test_logical();
  test_shifts();
  test_branches();
  test_jumps();
  test_misc();
  test_pix();
  test_blwp();
  test_decode_flat();
#if PICO9918_V9938_BASE
  test_fetch_flat();
#endif
  test_decode();
  test_stress();

  printf("\n=========================================\n");
#ifdef PICO_BUILD
  printf("  Results: %d/%d passed  (%d failed)\n", passed, total, failed);
#else
  printf("  Results: %d/%d passed  (%d failed)\n", indepPassed, indepTotal, indepFailed);
  printf("  One core, so the %d checks run repeat every case that has an assembly half\n", total);
#endif
  printf("=========================================\n");
  if (failed == 0)
    printf("  ALL TESTS PASSED\n");
  else
    printf("  FAILURES DETECTED\n");
  printf("=========================================\n");

#ifdef PICO_BUILD
  /* A board has nowhere to return an exit status to, so the LED carries it. */
  const uint LED = 25;
  gpio_init(LED);
  gpio_set_dir(LED, GPIO_OUT);
  while (1) {
    gpio_put(LED, failed == 0 ? 1 : 0);
    sleep_ms(500);
    gpio_put(LED, 0);
    sleep_ms(500);
  }
#endif
  return failed == 0 ? 0 : 1;
}
