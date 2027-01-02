/* cellVpost: a decoded video picture made one to show, YUV 4:2:0 to RGBA in
 * the size the game asks for (cellVpost_conv.c). C89. */

#include "../hle_module.h"
#include "cellVpost_conv.h"
#include "hle_handles.h"

#define VPOST_ERROR_C_ARG_HDL_INVALID 0x80610471u
#define VPOST_ERROR_E_ARG_HDL_INVALID 0x806104a1u

#define VPOST_HANDLES 1023u

static retro_atomic_int_t       s_vpost_slots[VPOST_HANDLES];
static retro_atomic_int_t       s_vpost_next;
static struct vpost_conv       *s_vpost_conv[VPOST_HANDLES];  /* a slot's, while it is taken */
static const struct hle_handles s_vpost_handles = { s_vpost_slots, VPOST_HANDLES, &s_vpost_next };

static void vpost_give_back(uint32_t handle)
{
   vpost_conv_free(s_vpost_conv[handle - 1]);
   s_vpost_conv[handle - 1] = NULL;
   hle_handles_free(&s_vpost_handles, handle);
}

/* What the last game left open */
static void vpost_reset(void)
{
   uint32_t i;
   for (i = 1; i <= VPOST_HANDLES; i++)
      if (retro_atomic_load_acquire_int(&s_vpost_slots[i - 1]))
         vpost_give_back(i);
   retro_atomic_store_release_int(&s_vpost_next, 0);
}

/* A CellVpostAttr: how much memory, the delay (a byte), and the version's
 * two halves */
static uint64_t cellVpostQueryAttr(const struct hle_caller *call)
{
   const uint32_t attr = HLE_ARG32(call, 1);
   hle_store32(call, attr, 4 * 1024 * 1024);
   call->hle_memory[attr + 4] = 0;
   hle_store32(call, attr + 8, 0x260000);
   hle_store32(call, attr + 12, 0x280000);
   return 0;
}

static uint64_t vpost_open(const struct hle_caller *call)
{
   uint32_t handle = hle_handles_take(&s_vpost_handles);
   if (handle)
   {
      s_vpost_conv[handle - 1] = vpost_conv_new();
      hle_handles_name(&s_vpost_handles, handle);
   }
   hle_store32(call, HLE_ARG32(call, 2), handle);
   return 0;
}

static uint64_t cellVpostClose(const struct hle_caller *call)
{
   const uint32_t handle = HLE_ARG32(call, 0);
   if (!hle_handles_close(&s_vpost_handles, handle))
      return HLE_RESULT(VPOST_ERROR_C_ARG_HDL_INVALID);
   if (hle_handles_leave(&s_vpost_handles, handle))
      vpost_give_back(handle);
   return 0;
}

/* A CellVpostCtrlParam's words, by where they are in it, and its byte */
#define CTRL_IN_WIDTH   12u
#define CTRL_IN_HEIGHT  16u
#define CTRL_IN_CHROMA  20u
#define CTRL_IN_RANGE   24u   /* 0: full */
#define CTRL_IN_MATRIX  28u   /* 1: BT.709 */
#define CTRL_OUT_WIDTH  48u
#define CTRL_OUT_HEIGHT 52u
#define CTRL_OUT_ALPHA  72u
#define CTRL_USERDATA   80u

/* A CellVpostPictureInfo's: of what came in and of what went out, 36 bytes
 * each, then the userdata and two words of nothing. What is not here is 0:
 * 8 bits deep, progressive, whole frames, planar YUV in and RGBA out */
#define INFO_WIDTH     0u
#define INFO_HEIGHT    4u
#define INFO_CHROMA   20u
#define INFO_RANGE    28u
#define INFO_MATRIX   32u
#define INFO_OUT      36u
#define INFO_USERDATA 72u
#define INFO_SIZE     88u

static uint64_t cellVpostExec(const struct hle_caller *call)
{
   const uint32_t handle = HLE_ARG32(call, 0);
   const uint32_t ctrl   = HLE_ARG32(call, 2);
   const uint32_t info   = HLE_ARG32(call, 4);
   uint32_t in_w, in_h, out_w, out_h, chroma, range, matrix, i;

   if (!hle_handles_enter(&s_vpost_handles, handle))
      return HLE_RESULT(VPOST_ERROR_E_ARG_HDL_INVALID);

   in_w   = hle_load32(call, ctrl + CTRL_IN_WIDTH);
   in_h   = hle_load32(call, ctrl + CTRL_IN_HEIGHT);
   out_w  = hle_load32(call, ctrl + CTRL_OUT_WIDTH);
   out_h  = hle_load32(call, ctrl + CTRL_OUT_HEIGHT);
   chroma = hle_load32(call, ctrl + CTRL_IN_CHROMA);
   range  = hle_load32(call, ctrl + CTRL_IN_RANGE);
   matrix = hle_load32(call, ctrl + CTRL_IN_MATRIX);

   for (i = 0; i < INFO_USERDATA; i += 4)
      hle_store32(call, info + i, 0);
   hle_store32(call, info + INFO_WIDTH, in_w);
   hle_store32(call, info + INFO_HEIGHT, in_h);
   hle_store32(call, info + INFO_OUT + INFO_WIDTH, out_w);
   hle_store32(call, info + INFO_OUT + INFO_HEIGHT, out_h);
   for (i = 0; i <= INFO_OUT; i += INFO_OUT)
   {
      hle_store32(call, info + i + INFO_CHROMA, chroma);
      hle_store32(call, info + i + INFO_RANGE, range);
      hle_store32(call, info + i + INFO_MATRIX, matrix);
   }
   hle_store32(call, info + INFO_USERDATA, hle_load32(call, ctrl + CTRL_USERDATA));
   hle_store32(call, info + INFO_USERDATA + 4, hle_load32(call, ctrl + CTRL_USERDATA + 4));
   hle_store32(call, info + INFO_USERDATA + 8, 0);
   hle_store32(call, info + INFO_USERDATA + 12, 0);

   if (s_vpost_conv[handle - 1])
      vpost_conv_exec(s_vpost_conv[handle - 1], call->hle_memory + HLE_ARG32(call, 3), out_w, out_h,
            call->hle_memory + HLE_ARG32(call, 1), in_w, in_h, range == 0, matrix == 1, call->hle_memory[ctrl + CTRL_OUT_ALPHA]);

   if (hle_handles_leave(&s_vpost_handles, handle))
      vpost_give_back(handle);
   return 0;
}

static const struct hle_function_info cellVpost_functions[] =
{
   HLE_FUNC(cellVpostQueryAttr, "cfgParam=*0x%1x, attr=*0x%2x", HLE_LOG_WARNING),
   { "cellVpostOpen", "cfgParam=*0x%1x, resource=*0x%2x, handle=*0x%3x", vpost_open, 0, 0, 0, HLE_LOG_WARNING, 0 },
   { "cellVpostOpenEx", "cfgParam=*0x%1x, resource=*0x%2x, handle=*0x%3x", vpost_open, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_FUNC(cellVpostClose, "handle=0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellVpostExec, "handle=0x%1x, inPicBuff=*0x%2x, ctrlParam=*0x%3x, outPicBuff=*0x%4x, picInfo=*0x%5x", HLE_LOG_TRACE)
};

HLE_MODULE_STATE(cellVpost, cellVpost_functions, vpost_reset);
