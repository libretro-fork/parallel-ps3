/* A reference SPU for the tests: runs SPU code as it is, one instruction
 * at a time, so that code written for the host in place of an SPU program
 * can be compared with the program itself. Not part of the core, and not
 * fast. Single precision as the core's interpreter does it (the host's
 * arithmetic, the estimate instructions from the same tables); double
 * precision and the interrupt instructions are not there and stop it.
 * C89. */

#ifndef RPCS3_LIBRETRO_TESTS_SPU_REF_H
#define RPCS3_LIBRETRO_TESTS_SPU_REF_H

#include <stddef.h>
#include <stdint.h>

#define SPU_REF_LS_SIZE 0x40000

/* A register: four words, the first the preferred one, as the SPU has
 * them (big-endian word and byte order) */
typedef struct spu_ref_reg
{
   uint32_t w[4];
} spu_ref_reg_t;

struct spu_ref;

/* A channel read: the value in *@value, 0 to stop the run (a channel the
 * test does not have) */
typedef int (*spu_ref_rdch_t)(struct spu_ref *spu, unsigned channel, uint32_t *value);
/* A channel write: 0 to stop the run */
typedef int (*spu_ref_wrch_t)(struct spu_ref *spu, unsigned channel, uint32_t value);

typedef struct spu_ref
{
   spu_ref_reg_t  gpr[128];
   uint32_t       pc;
   uint64_t       steps;        /* instructions run so far */
   uint32_t       stop_code;    /* of the STOP that ended the run */
   spu_ref_rdch_t rdch;
   spu_ref_wrch_t wrch;
   void          *user;
   int            exact;         /* single precision is as an SPU has it, not as the core's
                                  * usual setting: for a host that rounds towards 0 */
   uint8_t        ls[SPU_REF_LS_SIZE];
} spu_ref_t;

/* A number of an SPU's as a double, and back */
double   spu_ref_wide(uint32_t v);
uint32_t spu_ref_narrow(double from);

enum
{
   SPU_REF_RETURNED = 0, /* reached @until */
   SPU_REF_STOP,         /* a STOP instruction: its code in stop_code */
   SPU_REF_HALT,         /* a halt instruction's condition was met */
   SPU_REF_CHANNEL,      /* a channel callback said to stop */
   SPU_REF_BAD,          /* an instruction this does not have: at pc */
   SPU_REF_STEPS         /* @max_steps were run */
};

/* Runs from spu->pc until the pc is @until (give a return address that is
 * in no code, e.g. 0x3fffc, and put it in the link register), a stop or
 * @max_steps instructions. One of the above. */
int spu_ref_run(spu_ref_t *spu, uint32_t until, uint64_t max_steps);

/* The estimate instructions' tables: of the fraction */
extern const uint32_t spu_ref_frest_fraction_lut[32];
extern const uint32_t spu_ref_frsqest_fraction_lut[64];

/* A word of local storage */
uint32_t spu_ref_ls32(const spu_ref_t *spu, uint32_t addr);
void spu_ref_set_ls32(spu_ref_t *spu, uint32_t addr, uint32_t value);

#endif
