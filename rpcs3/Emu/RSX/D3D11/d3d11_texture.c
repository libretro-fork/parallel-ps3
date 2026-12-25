/* The Direct3D 11 renderer's textures: see d3d11_texture.h. Windows only.
 * C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <stdlib.h>
#include <string.h>

#include "d3d11_texture.h"
#include "../Common/drawn_memory.h"
#include "../Common/image_copy.h"

/* the console's formats (CELL_GCM_TEXTURE_*) */
enum
{
   GCM_B8 = 0x81, GCM_A1R5G5B5 = 0x82, GCM_A4R4G4B4 = 0x83, GCM_R5G6B5 = 0x84, GCM_A8R8G8B8 = 0x85,
   GCM_DXT1 = 0x86, GCM_DXT23 = 0x87, GCM_DXT45 = 0x88, GCM_G8B8 = 0x8B, GCM_B8R8_G8R8 = 0x8D,
   GCM_R8B8_R8G8 = 0x8E, GCM_R6G5B5 = 0x8F, GCM_X16 = 0x94, GCM_Y16_X16 = 0x95, GCM_R5G5B5A1 = 0x97,
   GCM_HILO8 = 0x98, GCM_HILO_S8 = 0x99, GCM_W16_Z16_Y16_X16_FLOAT = 0x9A, GCM_W32_Z32_Y32_X32_FLOAT = 0x9B,
   GCM_X32_FLOAT = 0x9C, GCM_D1R5G5B5 = 0x9D, GCM_D8R8G8B8 = 0x9E, GCM_Y16_X16_FLOAT = 0x9F,
   GCM_DEPTH24_D8 = 0x90, GCM_DEPTH24_D8_FLOAT = 0x91, GCM_DEPTH16 = 0x92, GCM_DEPTH16_FLOAT = 0x93
};

#define SW_R RSX_D3D11_SWIZZLE_R
#define SW_G RSX_D3D11_SWIZZLE_G
#define SW_B RSX_D3D11_SWIZZLE_B
#define SW_A RSX_D3D11_SWIZZLE_A
#define SW_0 RSX_D3D11_SWIZZLE_ZERO
#define SW_1 RSX_D3D11_SWIZZLE_ONE

static void rsx_d3d11_format_set(struct rsx_d3d11_texture_format *format, DXGI_FORMAT dxgi,
      unsigned a, unsigned r, unsigned g, unsigned b, unsigned texel_size)
{
   format->format_dxgi       = dxgi;
   format->format_swizzle[0] = (uint8_t)a;
   format->format_swizzle[1] = (uint8_t)r;
   format->format_swizzle[2] = (uint8_t)g;
   format->format_swizzle[3] = (uint8_t)b;
   format->format_texel_size = (uint8_t)texel_size;
   format->format_fix        = RSX_D3D11_TEXEL_FIX_NONE;
   format->format_compressed = false;
}

bool rsx_d3d11_texture_format_of(uint32_t gcm_format, struct rsx_d3d11_texture_format *format)
{
   memset(format, 0, sizeof(*format));
   switch (gcm_format)
   {
      case GCM_A8R8G8B8:
      case GCM_B8R8_G8R8:   /* decoded to 8-bit colour as they are uploaded */
      case GCM_R8B8_R8G8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B8G8R8A8_UNORM, SW_A, SW_R, SW_G, SW_B, 4);
         return true;
      case GCM_D8R8G8B8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B8G8R8A8_UNORM, SW_1, SW_R, SW_G, SW_B, 4);
         return true;
      case GCM_DXT1:
         rsx_d3d11_format_set(format, DXGI_FORMAT_BC1_UNORM, SW_A, SW_R, SW_G, SW_B, 8);
         format->format_compressed = true;
         return true;
      case GCM_DXT23:
         rsx_d3d11_format_set(format, DXGI_FORMAT_BC2_UNORM, SW_A, SW_R, SW_G, SW_B, 16);
         format->format_compressed = true;
         return true;
      case GCM_DXT45:
         rsx_d3d11_format_set(format, DXGI_FORMAT_BC3_UNORM, SW_A, SW_R, SW_G, SW_B, 16);
         format->format_compressed = true;
         return true;
      case GCM_B8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R8_UNORM, SW_1, SW_R, SW_R, SW_R, 1);
         return true;
      case GCM_G8B8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R8G8_UNORM, SW_G, SW_R, SW_G, SW_R, 2);
         return true;
      case GCM_HILO8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R8G8_UNORM, SW_R, SW_G, SW_R, SW_G, 2);
         return true;
      case GCM_HILO_S8:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R8G8_SNORM, SW_R, SW_G, SW_R, SW_G, 2);
         return true;
      case GCM_R5G6B5:
      case GCM_R6G5B5:      /* made 5-6-5 as it is uploaded */
         rsx_d3d11_format_set(format, DXGI_FORMAT_B5G6R5_UNORM, SW_A, SW_R, SW_G, SW_B, 2);
         return true;
      case GCM_A1R5G5B5:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B5G5R5A1_UNORM, SW_A, SW_R, SW_G, SW_B, 2);
         return true;
      case GCM_D1R5G5B5:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B5G5R5A1_UNORM, SW_1, SW_R, SW_G, SW_B, 2);
         return true;
      case GCM_R5G5B5A1:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B5G5R5A1_UNORM, SW_A, SW_R, SW_G, SW_B, 2);
         format->format_fix = RSX_D3D11_TEXEL_FIX_RGBA5551;
         return true;
      case GCM_A4R4G4B4:
         rsx_d3d11_format_set(format, DXGI_FORMAT_B4G4R4A4_UNORM, SW_A, SW_R, SW_G, SW_B, 2);
         return true;
      case GCM_X16:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16_UNORM, SW_R, SW_1, SW_R, SW_1, 2);
         return true;
      case GCM_Y16_X16:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16G16_UNORM, SW_G, SW_R, SW_G, SW_R, 4);
         return true;
      case GCM_Y16_X16_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16G16_FLOAT, SW_R, SW_G, SW_R, SW_G, 4);
         return true;
      case GCM_W16_Z16_Y16_X16_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16G16B16A16_FLOAT, SW_A, SW_R, SW_G, SW_B, 8);
         return true;
      case GCM_W32_Z32_Y32_X32_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R32G32B32A32_FLOAT, SW_A, SW_R, SW_G, SW_B, 16);
         return true;
      case GCM_X32_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R32_FLOAT, SW_R, SW_R, SW_R, SW_R, 4);
         return true;
      case GCM_DEPTH24_D8:
      case GCM_DEPTH24_D8_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R24G8_TYPELESS, SW_R, SW_R, SW_R, SW_R, 4);
         format->format_view_dxgi = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
         format->format_fix       = gcm_format == GCM_DEPTH24_D8 ? RSX_D3D11_TEXEL_FIX_D24S8 : RSX_D3D11_TEXEL_FIX_D24FS8;
         return true;
      case GCM_DEPTH16:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16_UNORM, SW_R, SW_R, SW_R, SW_R, 2);
         return true;
      case GCM_DEPTH16_FLOAT:
         rsx_d3d11_format_set(format, DXGI_FORMAT_R16_UNORM, SW_R, SW_R, SW_R, SW_R, 2);
         format->format_fix = RSX_D3D11_TEXEL_FIX_D16F;
         return true;
      default:
         break;
   }
   return false;
}

uint32_t rsx_d3d11_swizzle_bits(const uint8_t swizzle[4])
{
   /* red, green, blue, alpha from bit 20, three bits each */
   return ((uint32_t)swizzle[1] << 20) | ((uint32_t)swizzle[2] << 23)
        | ((uint32_t)swizzle[3] << 26) | ((uint32_t)swizzle[0] << 29);
}

void rsx_d3d11_texel_fix_rgba5551(uint16_t *to, const uint16_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
      to[i] = (uint16_t)((from[i] >> 1) | (from[i] << 15));
}

void rsx_d3d11_texel_fix_d24s8(uint32_t *to, const uint32_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
      to[i] = (from[i] >> 8) | (from[i] << 24);
}

void rsx_d3d11_texel_copy(void *to, const void *from, size_t size, unsigned fix)
{
   if (fix == RSX_D3D11_TEXEL_FIX_RGBA5551)
      rsx_d3d11_texel_fix_rgba5551((uint16_t*)to, (const uint16_t*)from, size / 2);
   else if (fix == RSX_D3D11_TEXEL_FIX_D24S8)
      rsx_d3d11_texel_fix_d24s8((uint32_t*)to, (const uint32_t*)from, size / 4);
   else if (fix == RSX_D3D11_TEXEL_FIX_D24FS8)
      rsx_drawn_z24f_words((uint32_t*)to, (const uint32_t*)from, size / 4);
   else if (fix == RSX_D3D11_TEXEL_FIX_D16F)
      rsx_drawn_z16f_words((uint16_t*)to, (const uint16_t*)from, size / 2);
   else if (to != from)
      memcpy(to, from, size);
}

bool rsx_d3d11_textures_make(struct rsx_d3d11_textures *textures)
{
   memset(textures, 0, sizeof(*textures));
   textures->textures_slots = (struct rsx_d3d11_texture*)calloc(RSX_D3D11_TEXTURES_SLOTS, sizeof(struct rsx_d3d11_texture));
   rsx_texture_table_reset(&textures->textures_table);
   return textures->textures_slots != NULL;
}

/* How many textures go in a frame when there are many */
#define RSX_D3D11_TEXTURES_A_FRAME 8

static void rsx_d3d11_texture_gone(struct rsx_d3d11_textures *textures,
      struct rsx_d3d11_texture *texture)
{
   if (textures->textures_release)
      textures->textures_release(textures->textures_release_user, texture);
   if (texture->texture_view)
      ID3D11ShaderResourceView_Release(texture->texture_view);
   ID3D11Resource_Release(texture->texture_resource);
   memset(texture, 0, sizeof(*texture));
}

void rsx_d3d11_textures_empty(struct rsx_d3d11_textures *textures)
{
   unsigned i;
   if (!textures->textures_slots)
      return;
   for (i = 0; i < RSX_D3D11_TEXTURES_SLOTS; i++)
      if (textures->textures_slots[i].texture_resource)
         rsx_d3d11_texture_gone(textures, &textures->textures_slots[i]);
   rsx_texture_table_reset(&textures->textures_table);
}

static void rsx_d3d11_textures_oldest(struct rsx_d3d11_textures *textures, uint32_t slot)
{
   rsx_d3d11_texture_gone(textures, &textures->textures_slots[slot]);
   rsx_texture_table_remove(&textures->textures_table, slot);
}

void rsx_d3d11_textures_room(struct rsx_d3d11_textures *textures, uint32_t count)
{
   while (RSX_D3D11_TEXTURES_SLOTS - textures->textures_table.table_used < count)
   {
      const uint32_t slot = rsx_texture_table_unused(&textures->textures_table);
      if (slot == RSX_TEXTURE_TABLE_NONE)
      {
         rsx_d3d11_textures_empty(textures);
         textures->textures_emptied++;
         return;
      }
      rsx_d3d11_textures_oldest(textures, slot);
   }
}

void rsx_d3d11_textures_frame(struct rsx_d3d11_textures *textures)
{
   unsigned i;

   textures->textures_table.table_frame++;
   for (i = 0; i < RSX_D3D11_TEXTURES_A_FRAME && textures->textures_table.table_used > RSX_D3D11_TEXTURES_SLOTS / 4 * 3; i++)
   {
      const uint32_t slot = rsx_texture_table_unused(&textures->textures_table);
      if (slot == RSX_TEXTURE_TABLE_NONE)
         return;
      rsx_d3d11_textures_oldest(textures, slot);
   }
}

void rsx_d3d11_textures_free(struct rsx_d3d11_textures *textures)
{
   if (textures->textures_slots)
   {
      rsx_d3d11_textures_empty(textures);
      free(textures->textures_slots);
   }
   memset(textures, 0, sizeof(*textures));
}

static uint32_t rsx_d3d11_texture_key_hash(const struct rsx_d3d11_texture_key *key)
{
   /* FNV-1a over the key's bytes */
   const uint8_t *bytes = (const uint8_t*)key;
   uint32_t hash = 2166136261u;
   size_t i;
   for (i = 0; i < sizeof(*key); i++)
      hash = (hash ^ bytes[i]) * 16777619u;
   return hash;
}

struct rsx_d3d11_texture *rsx_d3d11_textures_find(struct rsx_d3d11_textures *textures,
      const struct rsx_d3d11_texture_key *key)
{
   uint32_t slot = rsx_texture_table_first(&textures->textures_table, rsx_d3d11_texture_key_hash(key));
   for (; slot != RSX_TEXTURE_TABLE_NONE; slot = rsx_texture_table_next(&textures->textures_table, slot))
   {
      struct rsx_d3d11_texture *texture = &textures->textures_slots[slot];
      if (!memcmp(&texture->texture_key, key, sizeof(*key)))
      {
         rsx_texture_table_use(&textures->textures_table, slot);
         return texture;
      }
   }
   return NULL;
}

struct rsx_d3d11_texture *rsx_d3d11_textures_add(struct rsx_d3d11_textures *textures,
      ID3D11Device *device, const struct rsx_d3d11_texture_key *key, DXGI_FORMAT format,
      DXGI_FORMAT view_format)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC view_desc;
   struct rsx_d3d11_texture *texture;
   ID3D11Resource *resource = NULL;
   ID3D11ShaderResourceView *view = NULL;
   uint32_t slot;
   HRESULT made;

   if (!key->key_width || !key->key_levels || (!key->key_height && key->key_kind != RSX_D3D11_TEXTURE_1D))
      return NULL;

   if (key->key_kind == RSX_D3D11_TEXTURE_1D)
   {
      D3D11_TEXTURE1D_DESC desc;
      memset(&desc, 0, sizeof(desc));
      desc.Width     = key->key_width;
      desc.MipLevels = key->key_levels;
      desc.ArraySize = 1;
      desc.Format    = format;
      desc.Usage     = D3D11_USAGE_DEFAULT;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      made = ID3D11Device_CreateTexture1D(device, &desc, NULL, (ID3D11Texture1D**)&resource);
   }
   else if (key->key_kind == RSX_D3D11_TEXTURE_3D)
   {
      D3D11_TEXTURE3D_DESC desc;
      memset(&desc, 0, sizeof(desc));
      desc.Width     = key->key_width;
      desc.Height    = key->key_height;
      desc.Depth     = key->key_depth ? key->key_depth : 1;
      desc.MipLevels = key->key_levels;
      desc.Format    = format;
      desc.Usage     = D3D11_USAGE_DEFAULT;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      made = ID3D11Device_CreateTexture3D(device, &desc, NULL, (ID3D11Texture3D**)&resource);
   }
   else
   {
      D3D11_TEXTURE2D_DESC desc;
      memset(&desc, 0, sizeof(desc));
      desc.Width            = key->key_scale ? rsx_image_scaled_side(key->key_width, key->key_scale) : key->key_width;
      desc.Height           = key->key_scale ? rsx_image_scaled_side(key->key_height, key->key_scale) : key->key_height;
      desc.MipLevels        = key->key_levels;
      desc.ArraySize        = key->key_kind == RSX_D3D11_TEXTURE_CUBE ? 6 : 1;
      desc.Format           = format;
      desc.SampleDesc.Count = 1;
      desc.Usage            = D3D11_USAGE_DEFAULT;
      desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags        = key->key_kind == RSX_D3D11_TEXTURE_CUBE ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
      made = ID3D11Device_CreateTexture2D(device, &desc, NULL, (ID3D11Texture2D**)&resource);
   }
   if (FAILED(made))
      return NULL;
   /* the view a texture of its kind has when none is described; described
    * when the texture is read as another format than it is made as */
   memset(&view_desc, 0, sizeof(view_desc));
   view_desc.Format = view_format;
   if (key->key_kind == RSX_D3D11_TEXTURE_1D)
   {
      view_desc.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE1D;
      view_desc.Texture1D.MipLevels = key->key_levels;
   }
   else if (key->key_kind == RSX_D3D11_TEXTURE_3D)
   {
      view_desc.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE3D;
      view_desc.Texture3D.MipLevels = key->key_levels;
   }
   else if (key->key_kind == RSX_D3D11_TEXTURE_CUBE)
   {
      view_desc.ViewDimension         = D3D11_SRV_DIMENSION_TEXTURECUBE;
      view_desc.TextureCube.MipLevels = key->key_levels;
   }
   else
   {
      view_desc.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
      view_desc.Texture2D.MipLevels = key->key_levels;
   }
   if (FAILED(ID3D11Device_CreateShaderResourceView(device, resource,
               view_format != DXGI_FORMAT_UNKNOWN ? &view_desc : NULL, &view)))
   {
      ID3D11Resource_Release(resource);
      return NULL;
   }

   rsx_d3d11_textures_room(textures, 1);
   slot    = rsx_texture_table_add(&textures->textures_table, rsx_d3d11_texture_key_hash(key));
   texture = &textures->textures_slots[slot];
   texture->texture_key      = *key;
   texture->texture_resource = resource;
   texture->texture_view     = view;
   texture->texture_tag      = 0;
   texture->texture_drawn    = 0;
   texture->texture_checked  = 0;
   texture->texture_first    = 0;
   texture->texture_last     = 0;
   texture->texture_watched  = false;
   texture->texture_levels   = key->key_levels;
   textures->textures_made++;
   return texture;
}

void rsx_d3d11_texture_write(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, const void *texels, uint32_t row_pitch, uint32_t slice_pitch)
{
   if (level >= texture->texture_levels)
      return;
   ID3D11DeviceContext_UpdateSubresource(context, texture->texture_resource,
         level + face * texture->texture_levels, NULL, texels, row_pitch, slice_pitch);
}

void rsx_d3d11_texture_copy_out(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, ID3D11Texture2D *to)
{
   if (level < texture->texture_levels)
      ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource*)to, 0, 0, 0, 0,
            texture->texture_resource, level + face * texture->texture_levels, NULL);
}

void rsx_d3d11_texture_copy(const struct rsx_d3d11_texture *texture, ID3D11DeviceContext *context,
      unsigned level, unsigned face, uint32_t x, uint32_t y, uint32_t z, ID3D11Texture2D *from,
      uint32_t from_x, uint32_t from_y, uint32_t width, uint32_t height)
{
   D3D11_BOX box;
   if (level >= texture->texture_levels)
      return;
   box.left   = from_x;
   box.top    = from_y;
   box.front  = 0;
   box.right  = from_x + width;
   box.bottom = from_y + height;
   box.back   = 1;
   ID3D11DeviceContext_CopySubresourceRegion(context, texture->texture_resource,
         level + face * texture->texture_levels, x, y, z, (ID3D11Resource*)from, 0, width ? &box : NULL);
}

ID3D11ShaderResourceView *rsx_d3d11_picture_make(ID3D11Device *device, ID3D11DeviceContext *context,
      uint32_t width, uint32_t height, uint32_t layers, bool array, DXGI_FORMAT format, const void *texels)
{
   D3D11_SHADER_RESOURCE_VIEW_DESC view_desc;
   D3D11_TEXTURE2D_DESC desc;
   ID3D11Texture2D *texture       = NULL;
   ID3D11ShaderResourceView *view = NULL;
   const uint32_t row             = width * (format == DXGI_FORMAT_R8_UNORM ? 1 : 4);
   void *nothing                  = NULL;
   uint32_t i;

   if (!width || !height || !layers)
      return NULL;
   memset(&desc, 0, sizeof(desc));
   desc.Width            = width;
   desc.Height           = height;
   desc.MipLevels        = 1;
   desc.ArraySize        = layers;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
   if (!texels && !(nothing = calloc(height, row)))
      return NULL;
   if (SUCCEEDED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &texture)))
   {
      for (i = 0; i < layers; i++)
         ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource*)texture, i, NULL,
               texels ? (const void*)((const uint8_t*)texels + (size_t)row * height * i) : nothing, row, 0);
      memset(&view_desc, 0, sizeof(view_desc));
      view_desc.Format = format;
      if (array)
      {
         view_desc.ViewDimension            = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
         view_desc.Texture2DArray.MipLevels = 1;
         view_desc.Texture2DArray.ArraySize = layers;
      }
      else
      {
         view_desc.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
         view_desc.Texture2D.MipLevels = 1;
      }
      if (FAILED(ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource*)texture, &view_desc, &view)))
         view = NULL;
      /* the view keeps it */
      ID3D11Texture2D_Release(texture);
   }
   free(nothing);
   return view;
}

#endif
