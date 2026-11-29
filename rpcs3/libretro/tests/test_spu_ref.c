/* The tests' reference SPU (spu_ref.c) against results worked out by
 * hand: constants, word, halfword and byte arithmetic, the shifts and
 * rotates of a whole register, shuffles and the masks made for them,
 * single precision and its conversions, local storage, calls and returns,
 * channels, and the ways a run ends. C89. */

#include "test_common.h"
#include "spu_ref.h"

#include <stdlib.h>
#include <string.h>

static spu_ref_t *s;
static uint32_t s_at;

static void emit(uint32_t word)
{
   spu_ref_set_ls32(s, s_at, word);
   s_at += 4;
}

/* The instruction formats, by the width of the opcode */
static uint32_t rr(unsigned op11, unsigned rt, unsigned ra, unsigned rb) { return ((uint32_t)op11 << 21) | (rb << 14) | (ra << 7) | rt; }
static uint32_t ri7(unsigned op11, unsigned rt, unsigned ra, int i7) { return ((uint32_t)op11 << 21) | (((uint32_t)i7 & 0x7f) << 14) | (ra << 7) | rt; }
static uint32_t ri8(unsigned op10, unsigned rt, unsigned ra, unsigned i8) { return ((uint32_t)op10 << 22) | ((i8 & 0xff) << 14) | (ra << 7) | rt; }
static uint32_t ri10(unsigned op8, unsigned rt, unsigned ra, int i10) { return ((uint32_t)op8 << 24) | (((uint32_t)i10 & 0x3ff) << 14) | (ra << 7) | rt; }
static uint32_t ri16(unsigned op9, unsigned rt, int i16) { return ((uint32_t)op9 << 23) | (((uint32_t)i16 & 0xffff) << 7) | rt; }
static uint32_t rrr(unsigned op4, unsigned rt, unsigned ra, unsigned rb, unsigned rc) { return ((uint32_t)op4 << 28) | (rt << 21) | (rb << 14) | (ra << 7) | rc; }

static void set(unsigned r, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   s->gpr[r].w[0] = a;
   s->gpr[r].w[1] = b;
   s->gpr[r].w[2] = c;
   s->gpr[r].w[3] = d;
}

static int is(unsigned r, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   return s->gpr[r].w[0] == a && s->gpr[r].w[1] == b && s->gpr[r].w[2] == c && s->gpr[r].w[3] == d;
}

static uint32_t bits_of(float f)
{
   uint32_t u;
   memcpy(&u, &f, 4);
   return u;
}

/* Runs what was emitted from 0x1000 and ends it with a stop */
static int run(void)
{
   emit(0x00000123); /* stop 0x123 */
   s->pc = 0x1000;
   s_at  = 0x1000;
   return spu_ref_run(s, 0x3fffc, 10000);
}

static uint32_t s_ch_in, s_ch_out, s_ch_no;

static int rdch(spu_ref_t *spu, unsigned ch, uint32_t *value)
{
   (void)spu;
   s_ch_no = ch;
   *value  = s_ch_in;
   return ch != 5;
}

static int wrch(spu_ref_t *spu, unsigned ch, uint32_t value)
{
   (void)spu;
   s_ch_no  = ch;
   s_ch_out = value;
   return 1;
}

int main(void)
{
   s = (spu_ref_t*)calloc(1, sizeof(*s));
   if (!s)
      return 1;
   s_at = 0x1000;

   /* Constants */
   emit(ri16(0x081, 3, -5));          /* il r3,-5 */
   emit(ri16(0x082, 4, 0x1234));      /* ilhu r4,0x1234 */
   emit(ri16(0x0c1, 4, 0xabcd));      /* iohl r4,0xabcd */
   emit(ri16(0x083, 5, 0x00ff));      /* ilh r5,0xff */
   emit((0x21u << 25) | (0x2abcdu << 7) | 6); /* ila r6,0x2abcd */
   emit(ri16(0x065, 7, 0x8001));      /* fsmbi r7,0x8001 */
   TEST_CHECK(run() == SPU_REF_STOP && s->stop_code == 0x123);
   TEST_CHECK(is(3, 0xfffffffb, 0xfffffffb, 0xfffffffb, 0xfffffffb));
   TEST_CHECK(is(4, 0x1234abcd, 0x1234abcd, 0x1234abcd, 0x1234abcd));
   TEST_CHECK(is(5, 0x00ff00ff, 0x00ff00ff, 0x00ff00ff, 0x00ff00ff));
   TEST_CHECK(is(6, 0x2abcd, 0x2abcd, 0x2abcd, 0x2abcd));
   TEST_CHECK(is(7, 0xff000000, 0, 0, 0x000000ff));

   /* Words */
   set(1, 5, 0xffffffff, 0x80000000, 7);
   set(2, 3, 1, 0x80000000, 9);
   emit(rr(0x0c0, 10, 1, 2));         /* a */
   emit(rr(0x040, 11, 1, 2));         /* sf: rb - ra */
   emit(rr(0x0c2, 12, 1, 2));         /* cg */
   emit(rr(0x042, 13, 1, 2));         /* bg */
   emit(rr(0x240, 14, 1, 2));         /* cgt */
   emit(rr(0x2c0, 15, 1, 2));         /* clgt */
   emit(ri10(0x1c, 16, 1, -1));       /* ai r16,r1,-1 */
   emit(ri10(0x0c, 17, 1, 10));       /* sfi r17,r1,10 */
   emit(ri7(0x07b, 18, 1, 4));        /* shli r18,r1,4 */
   emit(ri7(0x079, 19, 1, -4));       /* rotmi: right by 4 */
   emit(ri7(0x07a, 20, 1, -4));       /* rotmai */
   emit(ri7(0x078, 21, 1, 8));        /* roti */
   emit(rr(0x2a5, 22, 1, 0));         /* clz */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 8, 0, 0, 16));
   TEST_CHECK(is(11, 0xfffffffe, 2, 0, 2));
   TEST_CHECK(is(12, 0, 1, 1, 0));
   TEST_CHECK(is(13, 0, 0, 1, 1));
   TEST_CHECK(is(14, 0xffffffff, 0, 0, 0));
   TEST_CHECK(is(15, 0xffffffff, 0xffffffff, 0, 0));
   TEST_CHECK(is(16, 4, 0xfffffffe, 0x7fffffff, 6));
   TEST_CHECK(is(17, 5, 11, 0x8000000a, 3));
   TEST_CHECK(is(18, 0x50, 0xfffffff0, 0, 0x70));
   TEST_CHECK(is(19, 0, 0x0fffffff, 0x08000000, 0));
   TEST_CHECK(is(20, 0, 0xffffffff, 0xf8000000, 0));
   TEST_CHECK(is(21, 0x500, 0xffffffff, 0x00000080, 0x700));
   TEST_CHECK(is(22, 29, 0, 0, 29));

   /* Multiplies: the low halves, signed and not */
   set(1, 0x0001fffe, 0x00007fff, 0x12340003, 0);
   set(2, 0x00000003, 0x00007fff, 0x00050004, 0);
   emit(rr(0x3c4, 10, 1, 2));         /* mpy */
   emit(rr(0x3cc, 11, 1, 2));         /* mpyu */
   emit(rr(0x3c5, 12, 1, 2));         /* mpyh */
   emit(rr(0x3c6, 13, 1, 2));         /* mpyhh */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0xfffffffa, 0x3fff0001, 12, 0));
   TEST_CHECK(is(11, 0x0002fffa, 0x3fff0001, 12, 0));
   TEST_CHECK(is(12, 0x00030000, 0, 0x48d00000, 0));
   TEST_CHECK(is(13, 0, 0, 0x00005b04, 0));

   /* Halfwords and bytes */
   set(1, 0x7fff8000, 0x00ff0100, 0x80017f02, 0);
   set(2, 0x00010001, 0x00010001, 0x02020303, 0);
   emit(rr(0x0c8, 10, 1, 2));         /* ah */
   emit(rr(0x2b6, 11, 1, 0));         /* xsbh */
   emit(rr(0x2ae, 12, 1, 0));         /* xshw */
   emit(rr(0x3d0, 13, 1, 2));         /* ceqb */
   emit(rr(0x0d3, 14, 1, 2));         /* avgb */
   emit(rr(0x2b4, 15, 1, 0));         /* cntb */
   emit(ri10(0x16, 16, 1, 0x0f));     /* andbi */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0x80008001, 0x01000101, 0x82038205, 0));
   TEST_CHECK(is(11, 0xffff0000, 0xffff0000, 0x00010002, 0));
   TEST_CHECK(is(12, 0xffff8000, 0x00000100, 0x00007f02, 0));
   TEST_CHECK(is(13, 0, 0xff000000, 0, 0xffffffff));
   TEST_CHECK(is(14, 0x40804001, 0x00800101, 0x41024103, 0));
   TEST_CHECK(is(15, 0x07080100, 0x00080100, 0x01010701, 0));
   TEST_CHECK(is(16, 0x0f0f0000, 0x000f0100, 0x00010f02, 0));

   /* The whole register: shifts and rotates by bytes and bits */
   set(1, 0x00010203, 0x04050607, 0x08090a0b, 0x0c0d0e0f);
   set(2, 3, 0, 0, 0);
   emit(ri7(0x1ff, 10, 1, 4));        /* shlqbyi 4 */
   emit(ri7(0x1fc, 11, 1, 8));        /* rotqbyi 8 */
   emit(ri7(0x1fd, 12, 1, -4));       /* rotqmbyi: right by 4 */
   emit(rr(0x1dc, 13, 1, 2));         /* rotqby by r2 = 3 */
   emit(ri7(0x1fb, 14, 1, 4));        /* shlqbii 4 */
   emit(ri7(0x1f9, 15, 1, -4));       /* rotqmbii: right by 4 bits */
   emit(ri7(0x1f8, 16, 1, 4));        /* rotqbii 4 */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0x04050607, 0x08090a0b, 0x0c0d0e0f, 0));
   TEST_CHECK(is(11, 0x08090a0b, 0x0c0d0e0f, 0x00010203, 0x04050607));
   TEST_CHECK(is(12, 0, 0x00010203, 0x04050607, 0x08090a0b));
   TEST_CHECK(is(13, 0x03040506, 0x0708090a, 0x0b0c0d0e, 0x0f000102));
   TEST_CHECK(is(14, 0x00102030, 0x40506070, 0x8090a0b0, 0xc0d0e0f0));
   TEST_CHECK(is(15, 0x00001020, 0x30405060, 0x708090a0, 0xb0c0d0e0));
   TEST_CHECK(is(16, 0x00102030, 0x40506070, 0x8090a0b0, 0xc0d0e0f0));

   /* A shuffle, the masks made for inserts, a select, the gathers */
   set(1, 0x00010203, 0x04050607, 0x08090a0b, 0x0c0d0e0f);
   set(2, 0xa0a1a2a3, 0xa4a5a6a7, 0xa8a9aaab, 0xacadaeaf);
   set(3, 0x001f8010, 0xc0e00f11, 0x03030303, 0x1c1d1e1f);
   set(4, 4, 0, 0, 0);
   set(5, 0xffff0000, 0, 0xffffffff, 0x0000ffff);
   set(6, 1, 0, 3, 0x80000001);
   emit(rrr(0xb, 10, 1, 2, 3));       /* shufb r10,r1,r2,r3 */
   emit(ri7(0x1f6, 11, 4, 0));        /* cwd r11,0(r4) */
   emit(ri7(0x1f4, 12, 4, 3));        /* cbd r12,3(r4) */
   emit(ri7(0x1f5, 13, 4, 2));        /* chd r13,2(r4) */
   emit(ri7(0x1f7, 14, 4, 4));        /* cdd r14,4(r4) */
   emit(rrr(0x8, 15, 1, 2, 5));       /* selb r15,r1,r2,r5 */
   emit(rr(0x1b0, 16, 6, 0));         /* gb */
   emit(rr(0x1b4, 17, 6, 0));         /* fsm from r6's 1 */
   emit(rr(0x1f0, 18, 6, 0));         /* orx */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0x00af00a0, 0xff800fa1, 0x03030303, 0xacadaeaf));
   TEST_CHECK(is(11, 0x10111213, 0x00010203, 0x18191a1b, 0x1c1d1e1f));
   TEST_CHECK(is(12, 0x10111213, 0x14151603, 0x18191a1b, 0x1c1d1e1f));
   TEST_CHECK(is(13, 0x10111213, 0x14150203, 0x18191a1b, 0x1c1d1e1f));
   TEST_CHECK(is(14, 0x10111213, 0x14151617, 0x00010203, 0x04050607));
   TEST_CHECK(is(15, 0xa0a10203, 0x04050607, 0xa8a9aaab, 0x0c0daeaf));
   TEST_CHECK(is(16, 0xb, 0, 0, 0));
   TEST_CHECK(is(17, 0, 0, 0, 0xffffffff));
   TEST_CHECK(is(18, 0x80000003, 0, 0, 0));

   /* Single precision and its conversions */
   set(1, bits_of(1.5f), bits_of(-2.0f), bits_of(0.1f), bits_of(100.0f));
   set(2, bits_of(2.0f), bits_of(0.25f), bits_of(10.0f), bits_of(-1.0f));
   set(3, bits_of(1.0f), bits_of(1.0f), bits_of(1.0f), bits_of(1.0f));
   set(4, 3, 0xffffffff, 0x80000000, 256);
   emit(rr(0x2c4, 10, 1, 2));         /* fa */
   emit(rr(0x2c5, 11, 1, 2));         /* fs */
   emit(rr(0x2c6, 12, 1, 2));         /* fm */
   emit(rrr(0xe, 13, 1, 2, 3));       /* fma: r1*r2+r3 */
   emit(rrr(0xd, 14, 1, 2, 3));       /* fnms: r3-r1*r2 */
   emit(rrr(0xf, 15, 1, 2, 3));       /* fms: r1*r2-r3 */
   emit(rr(0x2c2, 16, 1, 2));         /* fcgt */
   emit(ri8(0x1da, 17, 4, 155));      /* csflt, scale 0 */
   emit(ri8(0x1db, 18, 4, 155 - 8));  /* cuflt, scale 8: over 256 */
   emit(ri8(0x1d8, 19, 1, 173));      /* cflts, scale 0 */
   emit(ri8(0x1d8, 20, 1, 173 - 4));  /* cflts, scale 4: times 16 */
   emit(ri8(0x1d9, 21, 1, 173));      /* cfltu */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, bits_of(3.5f), bits_of(-1.75f), bits_of(10.1f), bits_of(99.0f)));
   TEST_CHECK(is(11, bits_of(-0.5f), bits_of(-2.25f), bits_of(0.1f - 10.0f), bits_of(101.0f)));
   TEST_CHECK(is(12, bits_of(3.0f), bits_of(-0.5f), bits_of(0.1f * 10.0f), bits_of(-100.0f)));
   TEST_CHECK(s->gpr[13].w[0] == bits_of(4.0f) && s->gpr[13].w[1] == bits_of(0.5f) && s->gpr[13].w[3] == bits_of(-99.0f));
   TEST_CHECK(s->gpr[14].w[0] == bits_of(-2.0f) && s->gpr[14].w[1] == bits_of(1.5f) && s->gpr[14].w[3] == bits_of(101.0f));
   TEST_CHECK(s->gpr[15].w[0] == bits_of(2.0f) && s->gpr[15].w[1] == bits_of(-1.5f) && s->gpr[15].w[3] == bits_of(-101.0f));
   TEST_CHECK(is(16, 0, 0, 0, 0xffffffff));
   TEST_CHECK(is(17, bits_of(3.0f), bits_of(-1.0f), bits_of(-2147483648.0f), bits_of(256.0f)));
   TEST_CHECK(s->gpr[18].w[0] == bits_of(3.0f / 256.0f) && s->gpr[18].w[1] == bits_of(16777216.0f) && s->gpr[18].w[3] == bits_of(1.0f));
   TEST_CHECK(is(19, 1, 0xfffffffe, 0, 100));
   TEST_CHECK(is(20, 24, 0xffffffe0, 1, 1600));
   TEST_CHECK(is(21, 1, 0, 0, 100));

   /* Local storage: a register stored and loaded, by a displacement, by
    * two registers and relative to the instruction */
   set(1, 0x2000, 0, 0, 0);
   set(2, 0x30, 0, 0, 0);
   set(3, 0xdeadbeef, 1, 2, 3);
   emit(ri10(0x24, 3, 1, 1));         /* stqd r3,16(r1) */
   emit(ri10(0x34, 10, 1, 1));        /* lqd r10,16(r1) */
   emit(rr(0x144, 3, 1, 2));          /* stqx r3,r1,r2 */
   emit(rr(0x1c4, 11, 1, 2));         /* lqx r11,r1,r2 */
   emit(ri16(0x047, 3, 0x100));       /* stqr r3,+0x400 */
   emit(ri16(0x067, 12, 0x0ff));      /* lqr r12,+0x3fc: the same place */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0xdeadbeef, 1, 2, 3) && is(11, 0xdeadbeef, 1, 2, 3) && is(12, 0xdeadbeef, 1, 2, 3));
   TEST_CHECK(spu_ref_ls32(s, 0x2010) == 0xdeadbeef && spu_ref_ls32(s, 0x203c) == 3);
   TEST_CHECK(spu_ref_ls32(s, 0x1410) == 0xdeadbeef);

   /* A call and its return, a branch taken and one not, and the run
    * ending where it is told to */
   set(9, 0, 0, 0, 0);
   emit(ri16(0x066, 0, 4));           /* brsl r0,+16 */
   emit(ri16(0x081, 9, 77));          /* il r9,77: after the return */
   emit(ri16(0x040, 9, 2));           /* brz r9,+8: not taken */
   emit(0x00000123);                  /* stop */
   emit(ri16(0x081, 8, 5));           /* the routine: il r8,5 */
   emit(ri16(0x042, 8, 2));           /* brnz r8,+8: taken */
   emit(0x00000fff);                  /* stop 0xfff: skipped */
   emit(rr(0x1a8, 0, 0, 0));          /* bi r0 */
   TEST_CHECK(run() == SPU_REF_STOP && s->stop_code == 0x123);
   TEST_CHECK(s->gpr[9].w[0] == 77 && s->gpr[8].w[0] == 5 && s->gpr[0].w[0] == 0x1004);
   set(0, 0x3fffc, 0, 0, 0);
   emit(rr(0x1a8, 0, 0, 0));          /* bi r0 */
   TEST_CHECK(run() == SPU_REF_RETURNED && s->pc == 0x3fffc);

   /* Channels, a halt, an instruction it does not have, the step limit */
   s->rdch = rdch;
   s->wrch = wrch;
   s_ch_in = 0xcafe;
   set(1, 0x1234, 9, 9, 9);
   emit(rr(0x00d, 10, 3, 0));         /* rdch r10,ch3 */
   emit(rr(0x10d, 1, 21, 0));         /* wrch ch21,r1 */
   TEST_CHECK(run() == SPU_REF_STOP);
   TEST_CHECK(is(10, 0xcafe, 0, 0, 0) && s_ch_out == 0x1234 && s_ch_no == 21);
   emit(rr(0x00d, 10, 5, 0));         /* rdch ch5: refused */
   TEST_CHECK(run() == SPU_REF_CHANNEL && s->pc == 0x1000);
   set(1, 7, 0, 0, 0);
   emit(ri10(0x7f, 0, 1, 7));         /* heqi r1,7 */
   TEST_CHECK(run() == SPU_REF_HALT);
   emit(rr(0x2cc, 10, 1, 2));         /* dfa: double precision */
   TEST_CHECK(run() == SPU_REF_BAD && s->pc == 0x1000);
   emit(ri16(0x064, 0, 0));           /* br +0 */
   s->pc = 0x1000;
   s_at  = 0x1000;
   TEST_CHECK(spu_ref_run(s, 0x3fffc, 500) == SPU_REF_STEPS);

   free(s);
   if (test_failures)
      return 1;
   printf("test_spu_ref: ok\n");
   return 0;
}
