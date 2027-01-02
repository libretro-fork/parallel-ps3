/* cellPngEnc: pictures into PNG files. None are made; what a game asks for is
 * checked as the console does. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define PNGENC_ERROR_ARG        0x80611291u
#define PNGENC_COLOR_SPACE_LAST 20u      /* ARGB */
#define PNGENC_MOST             1000000u /* wide and high */
#define PNGENC_OVERHEAD         0x1780u

/* All that is kept of an encoder is what its pictures may be: one word,
 * written and read whole. The width and height in 24 bits each (at most
 * PNGENC_MOST), the bits of a channel in the top 16. */
static retro_atomic_64_t s_pngenc_limits;

static void pngenc_reset(void)
{
   retro_atomic_store_release_64(&s_pngenc_limits, 0);
}

/* A CellPngEncConfig: the most wide, high and bits of a channel, whether on
 * the SPUs (a byte), how much memory more, a list and its length */
static int pngenc_config_wrong(const struct hle_caller *call, uint32_t config)
{
   uint32_t wide, high, bits;

   if (!config)
      return 1;
   wide = hle_load32(call, config);
   high = hle_load32(call, config + 4);
   bits = hle_load32(call, config + 8);
   return !wide || wide > PNGENC_MOST || !high || high > PNGENC_MOST || (bits != 8 && bits != 16)
      || (hle_load32(call, config + 16) & 0x80000000u) || hle_load32(call, config + 24);
}

static uint32_t pngenc_memory(const struct hle_caller *call, uint32_t config)
{
   return hle_load32(call, config + 16) + (call->hle_memory[config + 12] ? 0x78200u : 0x47a00u)
      + (hle_load32(call, config + 8) >> 1) * hle_load32(call, config) * 7 + PNGENC_OVERHEAD;
}

static uint64_t cellPngEncQueryAttr(const struct hle_caller *call)
{
   const uint32_t config = HLE_ARG32(call, 0);
   const uint32_t attr   = HLE_ARG32(call, 1);

   if (!attr || pngenc_config_wrong(call, config))
      return HLE_RESULT(PNGENC_ERROR_ARG);
   hle_store32(call, attr, pngenc_memory(call, config));
   call->hle_memory[attr + 4] = 4;          /* commands at once */
   hle_store32(call, attr + 8, 0x270000);   /* the version, upper and lower */
   hle_store32(call, attr + 12, 0);
   return 0;
}

/* What both ways to open one look at; the resource begins with its memory,
 * the size of that and the priority of a PPU thread */
static int pngenc_open_wrong(const struct hle_caller *call)
{
   const uint32_t config   = HLE_ARG32(call, 0);
   const uint32_t resource = HLE_ARG32(call, 1);

   return !HLE_ARG32(call, 2) || pngenc_config_wrong(call, config)
      || !resource || !hle_load32(call, resource) || !hle_load32(call, resource + 4)
      || hle_load32(call, resource + 8) > 0xbff
      || hle_load32(call, resource + 4) < pngenc_memory(call, config);
}

static uint64_t pngenc_open(const struct hle_caller *call)
{
   const uint32_t config = HLE_ARG32(call, 0);

   retro_atomic_store_release_64(&s_pngenc_limits, (int64_t)((uint64_t)hle_load32(call, config)
            | ((uint64_t)hle_load32(call, config + 4) << 24) | ((uint64_t)hle_load32(call, config + 8) << 48)));
   return 0;
}

static uint64_t cellPngEncOpen(const struct hle_caller *call)
{
   /* The priority of the SPU threads is only not to be below 0; that of the
    * PPU thread is held to what theirs could be */
   if (     pngenc_open_wrong(call)
         || (hle_load32(call, HLE_ARG32(call, 1) + 12) & 0x80000000u)
         || hle_load32(call, HLE_ARG32(call, 1) + 8) > 0xff)
      return HLE_RESULT(PNGENC_ERROR_ARG);
   return pngenc_open(call);
}

static uint64_t cellPngEncOpenEx(const struct hle_caller *call)
{
   unsigned i;

   if (pngenc_open_wrong(call))
      return HLE_RESULT(PNGENC_ERROR_ARG);
   /* the priority on each SPU */
   for (i = 0; i < 8; i++)
      if (call->hle_memory[HLE_ARG32(call, 1) + 16 + i] > 15)
         return HLE_RESULT(PNGENC_ERROR_ARG);
   return pngenc_open(call);
}

/* A picture: wide, high, a row's bytes, how its colours are, bits of a
 * channel, whether those are packed (a byte), where it is */
static uint64_t cellPngEncEncodePicture(const struct hle_caller *call)
{
   const uint32_t picture = HLE_ARG32(call, 1);
   const uint64_t limits  = (uint64_t)retro_atomic_load_acquire_64(&s_pngenc_limits);
   uint32_t wide, high, bits;

   if (!HLE_ARG32(call, 0) || !picture)
      return HLE_RESULT(PNGENC_ERROR_ARG);
   wide = hle_load32(call, picture);
   high = hle_load32(call, picture + 4);
   bits = hle_load32(call, picture + 16);
   if (     !wide || !high || (call->hle_memory[picture + 20] && bits >= 8)
         || !hle_load32(call, picture + 24) || hle_load32(call, picture + 12) > PNGENC_COLOR_SPACE_LAST
         || wide > (limits & 0xffffff) || high > ((limits >> 24) & 0xffffff) || bits > (limits >> 48))
      return HLE_RESULT(PNGENC_ERROR_ARG);
   return 0;
}

static uint64_t pngenc_handle(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? 0 : HLE_RESULT(PNGENC_ERROR_ARG);
}

static uint64_t pngenc_handle_and_out(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) && HLE_ARG32(call, 1) ? 0 : HLE_RESULT(PNGENC_ERROR_ARG);
}

static const struct hle_function_info cellPngEnc_functions[] =
{
   HLE_FUNC(cellPngEncQueryAttr, "config=*0x%1x, attr=*0x%2x", HLE_LOG_TODO),
   HLE_FUNC(cellPngEncOpen, "config=*0x%1x, resource=*0x%2x, handle=0x%3x", HLE_LOG_TODO),
   HLE_FUNC(cellPngEncOpenEx, "config=*0x%1x, resourceEx=*0x%2x, handle=0x%3x", HLE_LOG_TODO),
   { "cellPngEncClose", "handle=0x%1x", pngenc_handle, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellPngEncWaitForInput", "handle=0x%1x, block=%2bu", pngenc_handle, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_FUNC(cellPngEncEncodePicture, "handle=0x%1x, picture=*0x%2x, encodeParam=*0x%3x, outputParam=*0x%4x", HLE_LOG_TODO),
   { "cellPngEncWaitForOutput", "handle=0x%1x, streamInfoNum=*0x%2x, block=%3bu", pngenc_handle_and_out, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellPngEncGetStreamInfo", "handle=0x%1x, streamInfo=*0x%2x", pngenc_handle_and_out, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellPngEncReset", "handle=0x%1x", pngenc_handle, 0, 0, 0, HLE_LOG_TODO, 0 }
};

HLE_MODULE_STATE(cellPngEnc, cellPngEnc_functions, pngenc_reset);
