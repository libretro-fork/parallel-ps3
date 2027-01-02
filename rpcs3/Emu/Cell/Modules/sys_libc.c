/* sys_libc: the four of the C library's that the console has in a library of
 * their own. C89. */

#include <string.h>

#include "../hle_module.h"

#define LIBC_AT(n) (call->hle_memory + HLE_ARG32(call, n))

static uint64_t libc_memcpy(const struct hle_caller *call)
{
   memcpy(LIBC_AT(0), LIBC_AT(1), HLE_ARG32(call, 2));
   return HLE_ARG32(call, 0);
}

static uint64_t libc_memset(const struct hle_caller *call)
{
   memset(LIBC_AT(0), (int)HLE_ARG32(call, 1), HLE_ARG32(call, 2));
   return HLE_ARG32(call, 0);
}

static uint64_t libc_memmove(const struct hle_caller *call)
{
   memmove(LIBC_AT(0), LIBC_AT(1), HLE_ARG32(call, 2));
   return HLE_ARG32(call, 0);
}

static uint64_t libc_memcmp(const struct hle_caller *call)
{
   return (uint32_t)memcmp(LIBC_AT(0), LIBC_AT(1), HLE_ARG32(call, 2));
}

static const struct hle_function_info sys_libc_functions[] =
{
   { "memcpy", "dst=*0x%1x, src=*0x%2x, size=0x%3x", libc_memcpy, 0, 0, 0, HLE_LOG_TRACE, 0 },
   { "memset", "dst=*0x%1x, value=0x%2x, size=0x%3x", libc_memset, 0, 0, 0, HLE_LOG_TRACE, 0 },
   { "memmove", "dst=*0x%1x, src=*0x%2x, size=0x%3x", libc_memmove, 0, 0, 0, HLE_LOG_TRACE, 0 },
   { "memcmp", "buf1=*0x%1x, buf2=*0x%2x, size=0x%3x", libc_memcmp, 0, 0, 0, HLE_LOG_TRACE, 0 }
};

HLE_MODULE(sys_libc, sys_libc_functions);
