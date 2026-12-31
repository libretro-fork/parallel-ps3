/* For the tests of code made for ARM64: a way into a function of the other
 * convention with 7 arguments, all of which are read, and what is put where
 * something else is called. C89 but for the processor's own code. */

#ifndef A64_CALL_H
#define A64_CALL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

uint64_t gate_a64(const void *function, const uint64_t *args);
__asm__ (
   ".text\n.globl gate_a64\n.type gate_a64, %function\ngate_a64:\n"
   "stp x29, x30, [sp, #-160]!\n stp x19, x20, [sp, #16]\n stp x21, x22, [sp, #32]\n stp x23, x24, [sp, #48]\n"
   "stp x25, x26, [sp, #64]\n stp x27, x28, [sp, #80]\n stp d8, d9, [sp, #96]\n stp d10, d11, [sp, #112]\n"
   "stp d12, d13, [sp, #128]\n stp d14, d15, [sp, #144]\n"
   "mov x16, x0\n ldp x19, x20, [x1]\n ldp x21, x22, [x1, #16]\n ldp x23, x24, [x1, #32]\n ldr x25, [x1, #48]\n blr x16\n"
   "ldp x19, x20, [sp, #16]\n ldp x21, x22, [sp, #32]\n ldp x23, x24, [sp, #48]\n ldp x25, x26, [sp, #64]\n"
   "ldp x27, x28, [sp, #80]\n ldp d8, d9, [sp, #96]\n ldp d10, d11, [sp, #112]\n ldp d12, d13, [sp, #128]\n"
   "ldp d14, d15, [sp, #144]\n ldp x29, x30, [sp], #160\n ret\n");

/* On to an address: ldr x16, 8 bytes on; br x16 */
static size_t onward(uint8_t *code, uint64_t to)
{
   static const uint32_t words[] = { 0x58000050u, 0xD61F0200u };
   memcpy(code, words, 8);
   memcpy(code + 8, &to, 8);
   return 16;
}

/* Where a branch is that is for somebody to say where it goes */
static void branch_to(uint8_t *at, const uint8_t *to)
{
   uint32_t word;
   memcpy(&word, at, 4);
   word |= (uint32_t)((to - at) >> 2) & 0x3FFFFFFu;
   memcpy(at, &word, 4);
}

#endif
