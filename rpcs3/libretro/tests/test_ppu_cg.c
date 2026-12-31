/* PPU code through the core's own code generator (rpcs3/Emu/Cell/ppu_cg.c):
 * small pieces of it, and what is in the registers and in memory after. C89,
 * and the processor's own code to get there. */

#include <stddef.h>

#include "test_common.h"
#include "../../Emu/Cell/ppu_cg.h"

#if (defined(__x86_64__) || defined(__aarch64__)) && !defined(_WIN32)
#include <sys/mman.h>
#ifdef __aarch64__
#include "a64_call.h"
#define compile(f, has, code, room) cg_a64_compile(f, code, room)
#else
#define compile(f, has, code, room) cg_x64_compile(f, has, code, room)
#endif

enum { CTX_STATE = 20, CTX_GPR = 32, CTX_SIZE = 2048 };

/* From the first GPR on */
enum { AT_FPR = 256, AT_VR = 512, AT_CR = 1024, AT_LR = 1088, AT_CTR = 1096, AT_CIA = 1108, AT_CA = 1114, AT_JM = 1136 };

#define ROOM 0x40000

static uint8_t *code;
static struct cg_function f;
static struct cg_object   obj;
static uint32_t           called;
static uint64_t           segment;      /* r12 as that was */
static uint32_t           mmio_asked;
static uint32_t           unused_at;
static int                mmio_is;

static union { uint64_t align[CTX_SIZE / 8]; uint8_t at[CTX_SIZE]; } ctx;
static uint8_t memory[4096];
/* What is called at an address, by 4 of them: more than the addresses used here */
static uint64_t exec_table[0x4000];

static int may_be_mmio(void *user, uint32_t addr)
{
   (void)user;
   mmio_asked = addr;
   return mmio_is;
}

static int mmio_offset(void *user, uint32_t offset, int write)
{
   (void)user;
   (void)write;
   return offset == 0x4014;
}

static size_t syscall_name(void *user, uint32_t number, char *name, size_t room)
{
   (void)user;
   (void)room;
   memcpy(name, "sys_", 4);
   name[4] = (char)('0' + number % 10);
   return 5;
}

static void put64(uint8_t *to, uint64_t v)
{
   memcpy(to, &v, 8);
}

static uint64_t gpr(uint32_t n)
{
   uint64_t v;
   memcpy(&v, ctx.at + CTX_GPR + n * 8, 8);
   return v;
}

static void set_gpr(uint32_t n, uint64_t v)
{
   put64(ctx.at + CTX_GPR + n * 8, v);
}

static void set_fpr(uint32_t n, double v)
{
   memcpy(ctx.at + CTX_GPR + AT_FPR + n * 8, &v, 8);
}

static double fpr(uint32_t n)
{
   double v;
   memcpy(&v, ctx.at + CTX_GPR + AT_FPR + n * 8, 8);
   return v;
}

/* word 0 is the first one the PPU sees, which is the last here */
static void set_vr(uint32_t n, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   uint32_t words[4];
   words[3] = a;
   words[2] = b;
   words[1] = c;
   words[0] = d;
   memcpy(ctx.at + CTX_GPR + AT_VR + n * 16, words, 16);
}

static int is_vr(uint32_t n, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   uint32_t words[4];
   memcpy(words, ctx.at + CTX_GPR + AT_VR + n * 16, 16);
   return words[3] == a && words[2] == b && words[1] == c && words[0] == d;
}

/* lt, gt, eq, so of a field, as one number */
static uint32_t field(uint32_t n)
{
   const uint8_t *cr = ctx.at + CTX_GPR + AT_CR + n * 4;
   return (uint32_t)(cr[0] << 3 | cr[1] << 2 | cr[2] << 1 | cr[3]);
}

static uint32_t mem32(uint32_t at)
{
   return (uint32_t)memory[at] << 24 | (uint32_t)memory[at + 1] << 16 | (uint32_t)memory[at + 2] << 8 | memory[at + 3];
}

#ifdef __x86_64__
/* mov rax, &segment; mov [rax], r12; mov rax, &called; mov dword [rax], id;
 * mov eax, id; ret */
static void stub(uint8_t *to, uint32_t id)
{
   uint32_t *const where = &called;
   uint64_t *const other = &segment;

   to[0] = 0x48;
   to[1] = 0xB8;
   memcpy(to + 2, &other, 8);
   to[10] = 0x4C;
   to[11] = 0x89;
   to[12] = 0x20;
   to   += 13;
   to[0] = 0x48;
   to[1] = 0xB8;
   memcpy(to + 2, &where, 8);
   to[10] = 0xC7;
   to[11] = 0x00;
   memcpy(to + 12, &id, 4);
   to[16] = 0xB8;
   memcpy(to + 17, &id, 4);
   to[21] = 0xC3;
}

/* Keeps what a C function has to and goes where rsi is with the arguments
 * at rdi in the registers they are in */
static const uint8_t enter_code[] =
{
   0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x08,
   0x48, 0x89, 0xF0,
   0x4C, 0x8B, 0x2F,             /* r13: exec */
   0x48, 0x8B, 0x6F, 0x08,       /* rbp: ppu_thread */
   0x4C, 0x8B, 0x67, 0x10,       /* r12: the segment */
   0x48, 0x8B, 0x5F, 0x18,       /* rbx: memory */
   0x4C, 0x8B, 0x77, 0x20,       /* r14, rsi, rdi: r0 to r2 */
   0x48, 0x8B, 0x77, 0x28,
   0x48, 0x8B, 0x7F, 0x30,
   0xFF, 0xD0,
   0x48, 0x83, 0xC4, 0x08, 0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5D, 0x5B, 0xC3
};
#else
/* ldr x16, &segment; str x21, [x16]; ldr x16, &called; ldr w0, id; str w0,
 * [x16]; ret */
static void stub(uint8_t *to, uint32_t id)
{
   static const uint32_t words[] = { 0x580000D0u, 0xF9000215u, 0x580000D0u, 0x180000E0u, 0xB9000200u, 0xD65F03C0u };
   uint32_t *const where = &called;
   uint64_t *const other = &segment;

   memcpy(to, words, sizeof(words));
   memcpy(to + 24, &other, 8);
   memcpy(to + 32, &where, 8);
   memcpy(to + 40, &id, 4);
}
#endif

static struct ppu_cg_input input;

static void rel_is_unused(void *user, uint32_t at, uint32_t type)
{
   (void)user;
   unused_at = type == 4 ? at : 0;
}

static const char *last_called(void)
{
   return called < obj.symbols_size ? obj.obj_names + obj.obj_symbols[called].sym_name : "";
}

static int translate(const uint32_t *words, uint32_t count)
{
   static uint8_t bytes[1024];
   uint32_t i;

   for (i = 0; i < count; i++)
   {
      bytes[i * 4]     = (uint8_t)(words[i] >> 24);
      bytes[i * 4 + 1] = (uint8_t)(words[i] >> 16);
      bytes[i * 4 + 2] = (uint8_t)(words[i] >> 8);
      bytes[i * 4 + 3] = (uint8_t)words[i];
   }
   input.code      = bytes;
   input.code_size = count * 4;
   return ppu_cg_translate(&f, &obj, &input);
}

/* 0: not one it does */
static int run(const uint32_t *words, uint32_t count)
{
   uint64_t args[7];
#ifdef __x86_64__
   void (*enter)(const uint64_t *args, const uint8_t *to);
#endif
   uint8_t *const to = code + 0x20000;
   size_t size;
   uint32_t i;

   cg_object_reset(&obj);
   if (!translate(words, count))
      return 0;
   TEST_CHECK(cg_optimize(&f));
   size = compile(&f, input.has, to, ROOM - 0x20000);
   TEST_CHECK(size && size <= ROOM - 0x20000);
   if (!size)
      return 0;
   for (i = 0; i < f.relocs_size; i++)
   {
      uint8_t *const at = code + 0x1000 + f.relocs[i].reloc_symbol * 64;
#ifdef __x86_64__
      const int32_t by  = (int32_t)(at - (to + f.relocs[i].reloc_at + 4));
      memcpy(to + f.relocs[i].reloc_at, &by, 4);
#else
      branch_to(to + f.relocs[i].reloc_at, at);
#endif
      stub(at, f.relocs[i].reloc_symbol);
   }
   args[0] = (uint64_t)(size_t)exec_table;
   args[1] = (uint64_t)(size_t)ctx.at;
   args[2] = input.relocatable ? 0x40000 : 0;
   args[3] = (uint64_t)(size_t)memory;
   args[4] = gpr(0);
   args[5] = gpr(1);
   args[6] = gpr(2);
   called  = CG_NO;
#ifdef __x86_64__
   memcpy(code, enter_code, sizeof(enter_code));
   memcpy(&enter, &code, sizeof(enter));
   enter(args, to);
#else
   __builtin___clear_cache((char*)code, (char*)code + ROOM);
   gate_a64(to, args);
#endif
   return 1;
}

static void clean(void)
{
   uint32_t mask = 0x7F800000u;

   memset(&ctx, 0, sizeof(ctx));
   memset(memory, 0, sizeof(memory));
   memcpy(ctx.at + CTX_GPR + AT_JM, &mask, 4);
}

#define RUN(words) run(words, sizeof(words) / sizeof((words)[0]))

/* Bits first to last, counted from the highest one, and around */
static uint64_t ones(unsigned int first, unsigned int last)
{
   uint64_t mask = 0;
   unsigned int i;
   for (i = first; ; i = (i + 1) & 63)
   {
      mask |= (uint64_t)1 << (63 - i);
      if (i == last)
         return mask;
   }
}

static uint64_t turned(uint64_t a, unsigned int n)
{
   return n ? a << n | a >> (64 - n) : a;
}

/* Every rotate there is, by some amounts and with some masks, r3 from r4 (and
 * what r3 was) and by r5 */
static void rotates(void)
{
   uint32_t seed = 1, n, bad = 0;

   for (n = 0; n < 6000 && bad < 5; n++)
   {
      const uint32_t which = n % 9;
      uint32_t word, sh, mb, me;
      uint64_t a, old, by, twice, mask, want;

      seed  = seed * 1664525u + 1013904223u;
      sh    = seed >> 26;
      mb    = seed >> 20 & 63;
      me    = seed >> 14 & 31;
      a     = ((uint64_t)(seed * 2654435761u) << 32 | seed * 40503u) ^ (uint64_t)n << 20;
      old   = ~a * 3;
      by    = seed >> 3;
      twice = (a & 0xFFFFFFFFu) | a << 32;
      if (which < 3)
      {
         /* rlwinm, rlwimi, rlwnm */
         sh  &= 31;
         mb  &= 31;
         word = (which == 0 ? 21u : which == 1 ? 20u : 23u) << 26 | 4u << 21 | 3u << 16 | (which == 2 ? 5u : sh) << 11 | mb << 6 | me << 1;
         mask = ones(mb + 32, me + 32);
         want = turned(twice, which == 2 ? (unsigned int)by & 31 : sh);
      }
      else
      {
         /* rldicl, rldicr, rldic, rldimi, rldcl, rldcr */
         word = 30u << 26 | 4u << 21 | 3u << 16 | (mb & 31) << 6 | (mb >> 5) << 5
            | (which < 7 ? (sh & 31) << 11 | (which - 3) << 2 | (sh >> 5) << 1 : 5u << 11 | (which + 1) << 1);
         mask = which == 3 || which == 7 ? ones(mb, 63) : which == 4 || which == 8 ? ones(0, mb) : ones(mb, 63 - sh);
         want = turned(a, which < 7 ? sh : (unsigned int)by & 63);
      }
      want &= mask;
      if (which == 1 || which == 6)
         want |= old & ~mask;
      clean();
      set_gpr(3, old);
      set_gpr(4, a);
      set_gpr(5, by);
      if (!run(&word, 1) || gpr(3) != want)
      {
         printf("%08x of %08x%08x by %x: %08x%08x, not %08x%08x\n", (unsigned)word, (unsigned)(a >> 32), (unsigned)a, (unsigned)by,
               (unsigned)(gpr(3) >> 32), (unsigned)gpr(3), (unsigned)(want >> 32), (unsigned)want);
         bad++;
      }
   }
   TEST_CHECK(!bad);
}

static void whole_numbers(void)
{
   /* addi r3, r4, -8; mulli r5, r3, -3; subf r6, r5, r4; neg r7, r6 */
   static const uint32_t sums[] = { 0x3864FFF8, 0x1CA3FFFD, 0x7CC52050, 0x7CE600D0 };
   /* rlwinm r3, r4, 8, 16, 23; rlwimi r5, r4, 4, 0, 27; rlwinm r6, r4, 4, 28, 3;
    * rldicl r7, r4, 40, 24; rldimi r8, r4, 32, 0 */
   static const uint32_t turns[] = { 0x5483442E, 0x50852036, 0x54862706, 0x78874602, 0x7888000E };
   /* addc r3, r4, r5; adde r6, r7, r8; subfic r9, r4, 0; addze r10, r9 */
   static const uint32_t carries[] = { 0x7C642814, 0x7CC74114, 0x21240000, 0x7D490194 };
   /* cmpwi cr1, r4, -5; cmpldi cr2, r4, 5; cror 0, 6, 10; mfcr r3 */
   static const uint32_t compares[] = { 0x2C84FFFB, 0x29240005, 0x4C065382, 0x7C600026 };
   /* mtcrf 0x81, r4; mfocrf r3, 0x01; mfocrf r5, 0x80 */
   static const uint32_t fields[] = { 0x7C881120, 0x7C701026, 0x7CB80026 };
   /* divw r3, r4, r5; divwu r6, r4, r5; divd r7, r4, r8; mulhw r9, r4, r5; mulhdu r10, r4, r4 */
   static const uint32_t divides[] = { 0x7C642BD6, 0x7CC42B96, 0x7CE443D2, 0x7D242896, 0x7D442012 };
   /* srawi r3, r4, 4; sraw r5, r4, r6; sld r7, r4, r8; srad r9, r4, r8; cntlzw r10, r4 */
   static const uint32_t shifts[] = { 0x7C832670, 0x7C853630, 0x7C874036, 0x7C894634, 0x7C8A0034 };

   clean();
   set_gpr(4, 100);
   TEST_CHECK(RUN(sums));
   TEST_CHECK(gpr(3) == 92 && gpr(5) == (uint64_t)-276 && gpr(6) == 376 && gpr(7) == (uint64_t)-376);
   TEST_CHECK(!strcmp(last_called(), "__0x1010"));

   clean();
   set_gpr(4, 0x123456789ABCDEF0u);
   set_gpr(5, 0xAAAAAAAABBBBBBBBu);
   set_gpr(8, 0x55555555u);
   TEST_CHECK(RUN(turns));
   TEST_CHECK(gpr(3) == 0xF000);
   TEST_CHECK(gpr(5) == 0xAAAAAAAAABCDEF0Bu);
   TEST_CHECK(gpr(6) == (0xABCDEF09ABCDEF09u & 0xFFFFFFFFF000000Fu));
   TEST_CHECK(gpr(7) == (0xBCDEF0123456789Au & 0xFFFFFFFFFFu));
   TEST_CHECK(gpr(8) == 0x9ABCDEF055555555u);

   clean();
   set_gpr(4, ~(uint64_t)0);
   set_gpr(5, 2);
   set_gpr(7, 10);
   set_gpr(8, 20);
   TEST_CHECK(RUN(carries));
   TEST_CHECK(gpr(3) == 1 && gpr(6) == 31 && gpr(9) == 1 && gpr(10) == 1 && !ctx.at[CTX_GPR + AT_CA]);

   clean();
   set_gpr(4, (uint64_t)-7);
   TEST_CHECK(RUN(compares));
   /* (cr1: less; cr2: with no sign it is greater; bit 6 or bit 10: neither) */
   TEST_CHECK(field(1) == 8 && field(2) == 4 && !field(0) && gpr(3) == 0x08400000u);
   set_gpr(4, 5);
   TEST_CHECK(RUN(compares));
   TEST_CHECK(field(1) == 4 && field(2) == 2 && field(0) == 8 && gpr(3) == 0x84200000u);

   clean();
   set_gpr(4, 0xC0000005u);
   TEST_CHECK(RUN(fields));
   TEST_CHECK(field(0) == 12 && field(7) == 5 && gpr(3) == 5 && gpr(5) == 0xC0000000u);

   clean();
   set_gpr(4, 0x80000000u);
   set_gpr(5, 0xFFFFFFFFu);
   TEST_CHECK(RUN(divides));
   /* (what cannot be is 0) */
   TEST_CHECK(gpr(3) == 0 && gpr(6) == 0 && gpr(7) == 0 && gpr(9) == 0 && gpr(10) == 0);
   set_gpr(4, 100);
   set_gpr(5, 7);
   set_gpr(8, (uint64_t)-9);
   TEST_CHECK(RUN(divides));
   TEST_CHECK(gpr(3) == 14 && gpr(6) == 14 && gpr(7) == (uint64_t)-11);

   clean();
   set_gpr(4, 0xFFFFFF81u);
   set_gpr(6, 40);
   set_gpr(8, 64);
   TEST_CHECK(RUN(shifts));
   TEST_CHECK(gpr(3) == (uint64_t)-8 && gpr(5) == ~(uint64_t)0 && gpr(7) == 0 && gpr(9) == 0 && gpr(10) == 0);
}

static void loads_and_stores(void)
{
   /* li r4, 256; stwu r5, 16(r4); lhz r6, 2(r4); lha r7, 0(r4); lbzx r8, r4, r9; stdx r5, r4, r10; lwbrx r11, 0, r4 */
   static const uint32_t words[] = { 0x38800100, 0x94A40010, 0xA0C40002, 0xA8E40000, 0x7D0448AE, 0x7CA4512A, 0x7D60242C };
   /* lmw r30, -8(r4); stmw r30, -16(r4) */
   static const uint32_t many[] = { 0xBBC4FFF8, 0xBFC4FFF0 };
   /* lwz r3, 0(r4) */
   static const uint32_t one[] = { 0x80640000 };
   /* addi r3, r3, 0; ld r5, 0(r4) */
   static const uint32_t moved[] = { 0x38630000, 0xE8A40000 };
   struct ppu_cg_reloc relocs[2];

   clean();
   set_gpr(5, 0x1122334489ABCDEFu);
   set_gpr(9, 3);
   set_gpr(10, 32);
   TEST_CHECK(RUN(words));
   TEST_CHECK(gpr(4) == 272 && mem32(272) == 0x89ABCDEFu && gpr(6) == 0xCDEF && gpr(7) == 0xFFFFFFFFFFFF89ABu);
   TEST_CHECK(gpr(8) == 0xEF && mem32(304) == 0x11223344u && mem32(308) == 0x89ABCDEFu && gpr(11) == 0xEFCDAB89u);

   /* In front of the address, not 4 GiB after that */
   clean();
   set_gpr(4, 512);
   memory[507] = 5;
   memory[511] = 9;
   TEST_CHECK(RUN(many));
   TEST_CHECK(gpr(30) == 5 && gpr(31) == 9 && mem32(496) == 5 && mem32(500) == 9);

   /* One that can be of a device is asked for, and who has the thread stop is */
   clean();
   set_gpr(4, 64);
   mmio_is = 1;
   TEST_CHECK(RUN(one));
   mmio_is = 0;
   TEST_CHECK(mmio_asked == 0x1000);
   /* (what the stub gives is its number, and is turned around) */
   TEST_CHECK((gpr(3) & 0xFFFFFF) == 0 && !memcmp(ctx.at + CTX_GPR + AT_CIA, "\0\x10\0\0", 4));

   /* Filled in when the module is loaded: read from the instruction itself */
   clean();
   relocs[0].rel_at    = 0;
   relocs[0].rel_type  = 4;
   relocs[1].rel_at    = 4;
   relocs[1].rel_type  = 57;
   input.relocs        = relocs;
   input.relocs_count  = 2;
   input.addr          = 0x100;
   memory[0x102]       = 0xFF;
   memory[0x103]       = 0xFE;
   memory[0x107]       = 0x13;
   memory[0x20 + 0x17] = 77;
   set_gpr(3, 10);
   set_gpr(4, 0x20);
   TEST_CHECK(RUN(moved));
   TEST_CHECK(gpr(3) == 8 && gpr(5) == 77);
   /* one of a kind it does not know: what is there stays, and it is said */
   relocs[1].rel_type = 4;
   input.rel_unused   = rel_is_unused;
   TEST_CHECK(RUN(moved) && unused_at == 4 && !gpr(5));
   input.rel_unused   = NULL;
   input.relocs_count = 0;
   input.addr         = 0x1000;
}

static void branches(void)
{
   /* cmpwi r3, 1; bne +0x20 */
   static const uint32_t either[] = { 0x2C030001, 0x40820020 };
   /* li r4, 5; li r5, 6; bl +0x100 */
   static const uint32_t always[] = { 0x38800005, 0x38A00006, 0x48000101 };
   static const uint32_t absolute[] = { 0x4800110A };
   /* bdnz -0x10 */
   static const uint32_t counted[] = { 0x4200FFF0 };
   static const uint32_t returns[] = { 0x4E800020 };
   /* mtlr r4; mtctr r5; bctrl */
   static const uint32_t calls[] = { 0x7C8803A6, 0x7CA903A6, 0x4E800421 };
   /* li r11, 7; sc */
   static const uint32_t asks[] = { 0x39600007, 0x44000002 };
   static const uint32_t none[] = { 0 };
   uint64_t v;

   clean();
   TEST_CHECK(RUN(either));
   TEST_CHECK(!strcmp(last_called(), "__0x1024"));
   set_gpr(3, 1);
   TEST_CHECK(RUN(either));
   TEST_CHECK(!strcmp(last_called(), "__0x1008"));

   TEST_CHECK(RUN(always));
   memcpy(&v, ctx.at + CTX_GPR + AT_LR, 8);
   TEST_CHECK(!strcmp(last_called(), "__0x1108") && gpr(4) == 5 && gpr(5) == 6 && v == 0x100C);

   put64(ctx.at + CTX_GPR + AT_CTR, 2);
   TEST_CHECK(RUN(counted));
   TEST_CHECK(!strcmp(last_called(), "__0xff0"));
   TEST_CHECK(RUN(counted));
   TEST_CHECK(!strcmp(last_called(), "__0x1004"));

   /* To an address: what is in the table for it */
   stub(code + 0x10000, 1234);
   v = (uint64_t)(size_t)(code + 0x10000);
   put64((uint8_t*)exec_table + 0x2000 * 2, v);
   ((uint8_t*)exec_table)[sizeof(exec_table) / 2 + 0x2000 / 2] = 3;
   put64(ctx.at + CTX_GPR + AT_LR, 0x2000);
   TEST_CHECK(RUN(returns) && called == 1234 && segment == 3 << 13);
   put64(ctx.at + CTX_GPR + AT_LR, 0);
   set_gpr(4, 0x3000);
   set_gpr(5, 0x2000);
   TEST_CHECK(RUN(calls) && called == 1234);
   memcpy(&v, ctx.at + CTX_GPR + AT_LR, 8);
   TEST_CHECK(v == 0x100C);

   TEST_CHECK(RUN(asks) && !strcmp(last_called(), "sys_7"));
   TEST_CHECK(RUN(none) && !strcmp(last_called(), "__error"));

   /* A thread that is to stop does none of it, and says that it waits */
   clean();
   ctx.at[CTX_STATE] = 0x40;
   TEST_CHECK(RUN(always));
   TEST_CHECK(!strcmp(last_called(), "__check") && ctx.at[CTX_STATE] == 0x44 && !gpr(4));

   /* Where it is comes from its segment */
   clean();
   input.relocatable = 1;
   input.seg_base    = 0x40000;
   input.seg_first   = 0x40000;
   input.seg_last    = 0x7FFFF;
   TEST_CHECK(RUN(always));
   memcpy(&v, ctx.at + CTX_GPR + AT_LR, 8);
   TEST_CHECK(!strcmp(last_called(), "__0x1108") && v == 0x4100C);
   /* (one that is not from where it is stays as it is written) */
   TEST_CHECK(RUN(absolute));
   TEST_CHECK(!strcmp(last_called(), "__0x1108"));
   input.relocatable = 0;
   input.seg_base    = 0;
   input.seg_first   = 0;
   input.seg_last    = 0x1FFF;
}

static void floats(void)
{
   /* fmadd f3, f1, f2, f4; fsubs f5, f1, f2; fneg f6, f1; fabs f7, f6; fsel f8, f6, f1, f2;
    * fctiwz f9, f10; fcfid f11, f12; fcmpu cr3, f1, f2; frsp f13, f10 */
   static const uint32_t words[] =
   {
      0xFC6120BA, 0xECA11028, 0xFCC00850, 0xFCE03210, 0xFD06106E, 0xFD20501E,
      0xFD60669C, 0xFD811000, 0xFDA05018
   };
   uint64_t bits;

   clean();
   set_fpr(1, 1.5);
   set_fpr(2, 4.0);
   set_fpr(4, 0.25);
   set_fpr(10, 1e30);
   put64(ctx.at + CTX_GPR + AT_FPR + 12 * 8, (uint64_t)-5);
   TEST_CHECK(RUN(words));
   memcpy(&bits, ctx.at + CTX_GPR + AT_FPR + 9 * 8, 8);
   TEST_CHECK(fpr(3) == 6.25 && fpr(5) == -2.5 && fpr(6) == -1.5 && fpr(7) == 1.5 && fpr(8) == 4.0);
   TEST_CHECK(bits == 0x7FFFFFFF && fpr(11) == -5.0 && field(3) == 8 && fpr(13) == (double)(float)1e30);
}

static void vectors(void)
{
   /* vadduwm v3, v1, v2; vperm v4, v1, v2, v5; vsldoi v6, v1, v2, 5; vspltw v7, v1, 1; vmrghw v8, v1, v2;
    * vspltisw v9, -1; vslw v9, v9, v9; vsel v10, v1, v2, v11; vcmpequw. v12, v1, v1 */
   static const uint32_t words[] =
   {
      0x10611080, 0x1081116B, 0x10C1116C, 0x10E10A8C, 0x1101108C, 0x113F038C, 0x11294984, 0x114112EA, 0x11810C86
   };
   /* vaddfp v3, v1, v2; vmaddfp v4, v1, v2, v5; vmaxfp v6, v1, v2 */
   static const uint32_t reals[] = { 0x1061100A, 0x108128AE, 0x10C1140A };
   /* lvx v3, 0, r4; stvx v3, 0, r5; lvsl v6, 0, r6 */
   static const uint32_t moves[] = { 0x7C6020CE, 0x7C6029CE, 0x7CC0300C };
   /* vspltisb v3, 3; vperm v4, v1, v2, v3 */
   static const uint32_t known[] = { 0x1063030C, 0x108110EB };
   uint32_t i;

   clean();
   set_vr(1, 0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F);
   set_vr(2, 0x10111213, 0x14151617, 0x18191A1B, 0x1C1D1E1F);
   set_vr(5, 0x1F001E01, 0x1D021C03, 0x10101010, 0xE0E1FFFE);
   set_vr(11, 0xFFFF0000, 0x0F0F0F0F, 0, 0xFFFFFFFF);
   TEST_CHECK(RUN(words));
   TEST_CHECK(is_vr(3, 0x10121416, 0x181A1C1E, 0x20222426, 0x282A2C2E));
   TEST_CHECK(is_vr(4, 0x1F001E01, 0x1D021C03, 0x10101010, 0x00011F1E));
   TEST_CHECK(is_vr(6, 0x05060708, 0x090A0B0C, 0x0D0E0F10, 0x11121314));
   TEST_CHECK(is_vr(7, 0x04050607, 0x04050607, 0x04050607, 0x04050607));
   TEST_CHECK(is_vr(8, 0x00010203, 0x10111213, 0x04050607, 0x14151617));
   TEST_CHECK(is_vr(9, 0x80000000, 0x80000000, 0x80000000, 0x80000000));
   TEST_CHECK(is_vr(10, 0x10110203, 0x04050607, 0x08090A0B, 0x1C1D1E1F));
   TEST_CHECK(is_vr(12, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF) && field(6) == 8);

   TEST_CHECK(RUN(known));
   TEST_CHECK(is_vr(4, 0x03030303, 0x03030303, 0x03030303, 0x03030303));

   clean();
   set_vr(1, 0x3F800000, 0xC0000000, 0x7FC01234, 0x00000001);
   set_vr(2, 0x40000000, 0x40000000, 0x3F800000, 0);
   set_vr(5, 0x3F800000, 0x3F800000, 0x3F800000, 0x3F800000);
   TEST_CHECK(RUN(reals));
   TEST_CHECK(is_vr(3, 0x40400000, 0, 0x7FC00000, 0));
   TEST_CHECK(is_vr(4, 0x40400000, 0xC0400000, 0x7FC00000, 0x3F800000));
   TEST_CHECK(is_vr(6, 0x40000000, 0x40000000, 0x7FC00000, 0));

   clean();
   for (i = 0; i < 16; i++)
      memory[256 + i] = (uint8_t)i;
   set_gpr(4, 256 + 7);
   set_gpr(5, 512);
   set_gpr(6, 3);
   TEST_CHECK(RUN(moves));
   TEST_CHECK(is_vr(3, 0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F) && !memcmp(memory + 512, memory + 256, 16));
   TEST_CHECK(is_vr(6, 0x03040506, 0x0708090A, 0x0B0C0D0E, 0x0F101112));
}

static uint8_t after_byte(uint32_t at)
{
   return (uint8_t)(0xA0 + at);
}

/* Parts of vectors and strings to memory: these bytes and no others */
static void seldom_stores(void)
{
   /* stvebx, stvehx, stvewx v1, 0, r4 */
   static const uint32_t parts[3][1] = { { 0x7C20210E }, { 0x7C20214E }, { 0x7C20218E } };
   /* stvlx, stvrx v1, 0, r4 */
   static const uint32_t left[] = { 0x7C20250E }, right[] = { 0x7C20254E };
   /* lswi r5, r4, 11; stswi r5, r8, 11 */
   static const uint32_t strings[] = { 0x7CA45CAA, 0x7CA85DAA };
   /* mtvscr v1; mfvscr v2 */
   static const uint32_t status[] = { 0x10000E44, 0x10400604 };
   uint32_t at, i, k;

   for (at = 0; at < 16; at++)
      for (k = 0; k < 5; k++)
      {
         const uint32_t size = 1u << k, from = k < 3 ? at & ~(size - 1) : k == 3 ? at : 0;
         const uint32_t end = k < 3 ? from + size : k == 3 ? 16 : at;
         clean();
         for (i = 0; i < 48; i++)
            memory[256 + i] = after_byte(i);
         set_vr(1, 0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F);
         set_gpr(4, 256 + 16 + at);
         TEST_CHECK(k < 3 ? RUN(parts[k]) : k == 3 ? RUN(left) : RUN(right));
         for (i = 0; i < 48; i++)
         {
            /* (which byte of the vector: the one there, from its start on, or the last ones) */
            const uint32_t n = i - 16;
            const uint32_t is = k < 3 ? n : k == 3 ? n - at : n + 16 - at;
            TEST_CHECK(memory[256 + i] == (i >= 16 && n >= from && n < end ? is : after_byte(i)));
         }
      }

   clean();
   for (i = 0; i < 48; i++)
      memory[256 + i] = after_byte(i);
   set_gpr(4, 256);
   set_gpr(8, 512);
   TEST_CHECK(RUN(strings));
   TEST_CHECK(gpr(5) == 0xA0A1A2A3u && gpr(6) == 0xA4A5A6A7u && gpr(7) == 0xA8A9AA00u);
   TEST_CHECK(!memcmp(memory + 512, memory + 256, 11) && !memory[523]);

   clean();
   set_vr(1, 5, 6, 7, 0x00010001);
   input.flags |= PPU_CG_SAT;
   TEST_CHECK(RUN(status) && is_vr(2, 0, 0, 0, 0x00010001));
   input.flags &= ~PPU_CG_SAT;
   set_vr(1, 0, 0, 0, 1);
   TEST_CHECK(RUN(status) && is_vr(2, 0, 0, 0, 0));
}

/* What is not known is said, whatever comes with it */
static void refused(void)
{
   static const uint32_t unknown[] = { 0x38600001, 0x58000000, 0x38600002 }; /* opcode 22 */
   static const uint32_t with_oe[] = { 0x7C642C12 };   /* mulhdu has none */
   uint32_t words[64], i, n, seed = 1;

   cg_object_reset(&obj);
   set_gpr(3, 5);
   TEST_CHECK(RUN(unknown) && !strcmp(last_called(), "__error") && gpr(3) == 1);
   TEST_CHECK(RUN(with_oe) && !strcmp(last_called(), "__error"));
   input.code_size = 0;
   TEST_CHECK(!ppu_cg_translate(&f, &obj, &input));

   /* Anything at all is good */
   for (n = 0; n < 20000; n++)
   {
      for (i = 0; i < 6; i++)
      {
         seed     = seed * 1103515245u + 12345u;
         words[i] = seed >> 16 | (seed * 69069u & 0xFFFF0000u);
      }
      if (!(n % 256))
         cg_object_reset(&obj);
      TEST_CHECK(translate(words, 1 + n % 6) && cg_check(&f));
   }
}

static void resolver(void)
{
   static const uint32_t addrs[] = { 0x1000, 0x1ABC, 0x20 };

   cg_object_reset(&obj);
   TEST_CHECK(ppu_cg_resolver(&f, &obj, &input, addrs, 3) && cg_optimize(&f));
   TEST_CHECK(compile(&f, input.has, code, ROOM) > 0 && f.relocs_size == 3);
   TEST_CHECK(!strcmp(obj.obj_names + obj.obj_symbols[1].sym_name, "__0x1abc"));
   TEST_CHECK(ppu_cg_resolver(&f, &obj, &input, addrs, 0) && cg_check(&f));
}

int main(void)
{
   uint32_t levels[2], count = 0, i;

   code = (uint8_t*)mmap(NULL, ROOM, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   if (code == (uint8_t*)MAP_FAILED)
   {
      printf("SKIP: test_ppu_cg\n");
      return 0;
   }
   cg_init(&f);
   cg_object_init(&obj);
   input.addr            = 0x1000;
   input.seg_first       = 0;
   input.seg_last        = 0x1FFF;
   input.ctx_state       = CTX_STATE;
   input.ctx_gpr         = CTX_GPR;
   input.state_wait      = 4;
   input.state_leave     = 0x30;
   input.exec_seg_offset = sizeof(exec_table) / 2;
   input.may_be_mmio     = may_be_mmio;
   input.mmio_offset     = mmio_offset;
   input.syscall_name    = syscall_name;

#ifdef __x86_64__
   if (__builtin_cpu_supports("sse4.1"))
      levels[count++] = CG_HAS_SSE41;
   if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2"))
      levels[count++] = CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_FMA | CG_HAS_BMI2;
#else
   levels[count++] = CG_HAS_SSE41;
   levels[count++] = CG_ARM64;
#endif
   for (i = 0; i < count; i++)
   {
      input.has   = levels[i];
      input.flags = PPU_CG_FIX_VNAN | (i ? PPU_CG_FMA | PPU_CG_EXACT_DFMA : 0);
      whole_numbers();
      rotates();
      loads_and_stores();
      branches();
      floats();
      vectors();
      seldom_stores();
      refused();
      resolver();
   }
   cg_object_free(&obj);
   cg_free(&f);
   munmap(code, ROOM);
   if (test_failures)
      return 1;
   printf("PASS: test_ppu_cg\n");
   return 0;
}
#else
int main(void)
{
   printf("SKIP: test_ppu_cg\n");
   return 0;
}
#endif
