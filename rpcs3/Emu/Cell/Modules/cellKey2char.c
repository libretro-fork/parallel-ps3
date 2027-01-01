/* cellKey2char: a key of a keyboard to the character it is. Only what each
 * call is given is looked at. C89. */

#include "../hle_module.h"

#define K2C_ERROR_INVALID_HANDLE      0x80121302u
#define K2C_ERROR_INVALID_PARAMETER   0x80121303u
#define K2C_ERROR_ALREADY_INITIALIZED 0x80121304u
#define K2C_ERROR_UNINITIALIZED       0x80121305u
#define K2C_ERROR_OTHER               0x80121306u

#define K2C_MODE_LAST        2    /* CELL_KEY2CHAR_MODE_NATIVE2 */
#define K2C_ARRANGEMENT_LAST 24u  /* CELL_KB_MAPPING_TURKISH_TURKEY */
#define K2C_KEYCODE          8u   /* of a CellKey2CharKeyData: where it is */

static const uint8_t *k2c_handle(const struct hle_caller *call)
{
   return call->hle_memory + HLE_ARG32(call, 0);
}

/* What is wrong with the handle a call comes with: 0 nothing, when it was
 * opened */
static uint32_t k2c_wrong(const struct hle_caller *call)
{
   if (!HLE_ARG32(call, 0))
      return K2C_ERROR_INVALID_HANDLE;
   return k2c_handle(call)[8] ? 0 : K2C_ERROR_UNINITIALIZED;
}

static uint64_t cellKey2CharOpen(const struct hle_caller *call)
{
   if (!HLE_ARG32(call, 0))
      return HLE_RESULT(K2C_ERROR_INVALID_HANDLE);
   return k2c_handle(call)[8] ? HLE_RESULT(K2C_ERROR_ALREADY_INITIALIZED) : 0;
}

static uint64_t cellKey2CharClose(const struct hle_caller *call)
{
   return HLE_RESULT(k2c_wrong(call));
}

static uint64_t cellKey2CharGetChar(const struct hle_caller *call)
{
   const uint32_t wrong = k2c_wrong(call);
   const uint32_t key   = HLE_ARG32(call, 1);

   if (wrong)
      return HLE_RESULT(wrong);
   if (!HLE_ARG32(call, 2) || !key || !hle_load16(call, key + K2C_KEYCODE))
      return HLE_RESULT(K2C_ERROR_INVALID_PARAMETER);
   return 0;
}

static uint64_t cellKey2CharSetMode(const struct hle_caller *call)
{
   const uint32_t wrong = k2c_wrong(call);

   if (wrong)
      return HLE_RESULT(wrong);
   if ((int32_t)HLE_ARG32(call, 1) > K2C_MODE_LAST)
      return HLE_RESULT(K2C_ERROR_INVALID_PARAMETER);
   return k2c_handle(call)[0] == 255 ? HLE_RESULT(K2C_ERROR_OTHER) : 0;
}

static uint64_t cellKey2CharSetArrangement(const struct hle_caller *call)
{
   const uint32_t wrong = k2c_wrong(call);

   if (wrong)
      return HLE_RESULT(wrong);
   /* (one below 0 is above it) */
   return HLE_ARG32(call, 1) > K2C_ARRANGEMENT_LAST ? HLE_RESULT(K2C_ERROR_INVALID_PARAMETER) : 0;
}

static const struct hle_function_info cellKey2char_functions[] =
{
   HLE_FUNC(cellKey2CharOpen, "handle=*0x%1x", HLE_LOG_TODO),
   HLE_FUNC(cellKey2CharClose, "handle=*0x%1x", HLE_LOG_TODO),
   HLE_FUNC(cellKey2CharGetChar, "handle=*0x%1x, kdata=*0x%2x, charCode=**0x%3x, charNum=*0x%4x, processed=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellKey2CharSetMode, "handle=*0x%1x, mode=0x%2x", HLE_LOG_TODO),
   HLE_FUNC(cellKey2CharSetArrangement, "handle=*0x%1x, arrange=0x%2x", HLE_LOG_TODO)
};

HLE_MODULE(cellKey2char, cellKey2char_functions);
