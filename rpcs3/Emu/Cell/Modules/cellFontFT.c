/* cellFontFT: the console's font library over FreeType. It can be opened; what
 * it has of FreeType is not there yet. C89. */

#include "../hle_module.h"

#define FONT_ERROR_INVALID_PARAMETER 0x80540002u
#define FONT_LIBRARY_SIZE            12u   /* a CellFontLibrary */
#define FONT_FT_REVISION             0x43u

/* lib: where the library's address goes */
static uint64_t font_ft_open(const struct hle_caller *call, uint32_t config, uint32_t lib)
{
   if (!lib)
      return HLE_RESULT(FONT_ERROR_INVALID_PARAMETER);
   hle_store32(call, lib, 0);
   if (!config)
      return HLE_RESULT(FONT_ERROR_INVALID_PARAMETER);
   hle_store32(call, lib, hle_memory_alloc(FONT_LIBRARY_SIZE, 0x10000));
   return 0;
}

static uint64_t cellFontInitLibraryFreeType(const struct hle_caller *call)
{
   return font_ft_open(call, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static uint64_t cellFontInitLibraryFreeTypeWithRevision(const struct hle_caller *call)
{
   return font_ft_open(call, HLE_ARG32(call, 1), HLE_ARG32(call, 2));
}

static uint64_t cellFontFTGetRevisionFlags(const struct hle_caller *call)
{
   if (HLE_ARG32(call, 0))
      hle_store64(call, HLE_ARG32(call, 0), FONT_FT_REVISION);
   return 0;
}

static uint64_t cellFontFTGetInitializedRevisionFlags(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? 0 : HLE_RESULT(FONT_ERROR_INVALID_PARAMETER);
}

static const struct hle_function_info cellFontFT_functions[] =
{
   HLE_FUNC(cellFontInitLibraryFreeType, "config=*0x%1x, lib=**0x%2x", HLE_LOG_TODO),
   HLE_FUNC(cellFontInitLibraryFreeTypeWithRevision, "revisionFlags=0x%1lx, config=*0x%2x, lib=**0x%3x", HLE_LOG_TODO),
   HLE_FUNC_VOID(cellFontFTGetRevisionFlags, "revisionFlags=*0x%1x", HLE_LOG_NOTICE),
   HLE_FUNC(cellFontFTGetInitializedRevisionFlags, "revisionFlags=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(FTCacheStream_CacheEnd, ""),
   HLE_TODO(FTCacheStream_CacheInit, ""),
   HLE_TODO(FTCacheStream_CalcCacheIndexSize, ""),
   HLE_TODO(FTCacheStream_End, ""),
   HLE_TODO(FTCacheStream_Init, ""),
   HLE_TODO(FTFaceH_Close, ""),
   HLE_TODO(FTFaceH_FontFamilyName, ""),
   HLE_TODO(FTFaceH_FontStyleName, ""),
   HLE_TODO(FTFaceH_GetAscender, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxHeight, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxMaxX, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxMaxY, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxMinX, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxMinY, ""),
   HLE_TODO(FTFaceH_GetBoundingBoxWidth, ""),
   HLE_TODO(FTFaceH_GetCompositeCodes, ""),
   HLE_TODO(FTFaceH_GetGlyphImage, ""),
   HLE_TODO(FTFaceH_GetGlyphMetrics, ""),
   HLE_TODO(FTFaceH_GetKerning, ""),
   HLE_TODO(FTFaceH_GetMaxHorizontalAdvance, ""),
   HLE_TODO(FTFaceH_GetMaxVerticalAdvance, ""),
   HLE_TODO(FTFaceH_GetRenderBufferSize, ""),
   HLE_TODO(FTFaceH_GetRenderEffectSlant, ""),
   HLE_TODO(FTFaceH_GetRenderEffectWeight, ""),
   HLE_TODO(FTFaceH_GetRenderScale, ""),
   HLE_TODO(FTFaceH_GetRenderScalePixel, ""),
   HLE_TODO(FTFaceH_GetRenderScalePoint, ""),
   HLE_TODO(FTFaceH_SetCompositeCodes, ""),
   HLE_TODO(FTFaceH_SetRenderEffectSlant, ""),
   HLE_TODO(FTFaceH_SetRenderEffectWeight, ""),
   HLE_TODO(FTFaceH_SetRenderScalePixel, ""),
   HLE_TODO(FTFaceH_SetRenderScalePoint, ""),
   HLE_TODO(FTManager_CloseFace, ""),
   HLE_TODO(FTManager_Done_FreeType, ""),
   HLE_TODO(FTManager_Init_FreeType, ""),
   HLE_TODO(FTManager_OpenFileFace, ""),
   HLE_TODO(FTManager_OpenMemFace, ""),
   HLE_TODO(FTManager_OpenStreamFace, ""),
   HLE_TODO(FTManager_SetFontOpenMode, "")
};

HLE_MODULE(cellFontFT, cellFontFT_functions);
