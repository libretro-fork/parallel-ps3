/* The Direct3D 12 renderer's textures and samplers: see d3d12_texture.h.
 * Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include "d3d12_texture.h"
#include "../Common/image_copy.h"

/* The interface identifiers, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;
EXTERN_C const GUID IID_ID3D12DescriptorHeap;

/* The method as the C binary interface has it - the handle through a
 * pointer - which is not how every header declares it */
typedef void (STDMETHODCALLTYPE *rsx_d3d12_texture_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

static bool rsx_d3d12_textures_heap(ID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count,
      ID3D12DescriptorHeap **heap, D3D12_CPU_DESCRIPTOR_HANDLE *start, uint32_t *step)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   memset(&desc, 0, sizeof(desc));
   desc.Type           = type;
   desc.NumDescriptors = count;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap, (void**)heap)) || !*heap)
      return false;
   ((rsx_d3d12_texture_start_t)(*heap)->lpVtbl->GetCPUDescriptorHandleForHeapStart)(*heap, start);
   *step = ID3D12Device_GetDescriptorHandleIncrementSize(device, type);
   return true;
}

bool rsx_d3d12_textures_make(struct rsx_d3d12_textures *textures, ID3D12Device *device)
{
   void (*release)(void*, struct rsx_d3d12_texture*) = textures->textures_release;
   void *user = textures->textures_release_user;
   D3D12_SHADER_RESOURCE_VIEW_DESC nothing;
   D3D12_SAMPLER_DESC sampler;

   memset(textures, 0, sizeof(*textures));
   textures->textures_release      = release;
   textures->textures_release_user = user;
   if (!device)
      return false;
   textures->textures_device       = device;
   rsx_texture_table_reset(&textures->textures_table);
   textures->textures_slots        = (struct rsx_d3d12_texture*)calloc(RSX_D3D12_TEXTURES_SLOTS, sizeof(struct rsx_d3d12_texture));
   textures->textures_sampler_keys = (struct rsx_d3d11_sampler_key*)calloc(RSX_D3D12_SAMPLERS_SLOTS, sizeof(struct rsx_d3d11_sampler_key));
   textures->textures_sampler_taken = (uint8_t*)calloc(RSX_D3D12_SAMPLERS_SLOTS, 1);
   if (     !textures->textures_slots || !textures->textures_sampler_keys || !textures->textures_sampler_taken
         || !rsx_d3d12_textures_heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, RSX_D3D12_TEXTURES_SLOTS + 1,
               &textures->textures_views, &textures->textures_views_start, &textures->textures_views_step)
         || !rsx_d3d12_textures_heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, RSX_D3D12_SAMPLERS_SLOTS + 1,
               &textures->textures_samplers, &textures->textures_samplers_start, &textures->textures_samplers_step)
         || !rsx_d3d12_heap_make(&textures->textures_upload, device, D3D12_HEAP_TYPE_UPLOAD, RSX_D3D12_TEXTURES_UPLOAD, 2))
   {
      rsx_d3d12_textures_free(textures, NULL);
      return false;
   }
   /* (with none each texture has memory of its own) */
   rsx_d3d12_texture_memory_make(&textures->textures_memory, device);

   /* what a table has where a draw has no texture: reads as nothing */
   textures->textures_no_view.ptr = textures->textures_views_start.ptr
      + (SIZE_T)textures->textures_views_step * RSX_D3D12_TEXTURES_SLOTS;
   memset(&nothing, 0, sizeof(nothing));
   nothing.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
   nothing.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
   nothing.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   nothing.Texture2D.MipLevels     = 1;
   ID3D12Device_CreateShaderResourceView(device, NULL, &nothing, textures->textures_no_view);

   textures->textures_no_sampler.ptr = textures->textures_samplers_start.ptr
      + (SIZE_T)textures->textures_samplers_step * RSX_D3D12_SAMPLERS_SLOTS;
   memset(&sampler, 0, sizeof(sampler));
   sampler.Filter         = D3D12_FILTER_MIN_MAG_MIP_POINT;
   sampler.AddressU       = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
   sampler.AddressV       = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
   sampler.AddressW       = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
   sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
   sampler.MaxLOD         = D3D12_FLOAT32_MAX;
   ID3D12Device_CreateSampler(device, &sampler, textures->textures_no_sampler);
   return true;
}

/* How many textures go in a frame when there are many */
#define RSX_D3D12_TEXTURES_A_FRAME 8

static void rsx_d3d12_texture_gone(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_texture *texture)
{
   if (textures->textures_release)
      textures->textures_release(textures->textures_release_user, texture);
   if (commands)
      rsx_d3d12_commands_retire(commands, (IUnknown*)texture->texture_resource);
   else
      ID3D12Resource_Release(texture->texture_resource);
   rsx_d3d12_texture_memory_give(&textures->textures_memory, commands, &texture->texture_place);
   memset(texture, 0, sizeof(*texture));
}

void rsx_d3d12_textures_empty(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands)
{
   unsigned i;
   if (!textures->textures_slots)
      return;
   for (i = 0; i < RSX_D3D12_TEXTURES_SLOTS; i++)
      if (textures->textures_slots[i].texture_resource)
         rsx_d3d12_texture_gone(textures, commands, &textures->textures_slots[i]);
   rsx_texture_table_reset(&textures->textures_table);
}

static void rsx_d3d12_textures_oldest(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands, uint32_t slot)
{
   rsx_d3d12_texture_gone(textures, commands, &textures->textures_slots[slot]);
   rsx_texture_table_remove(&textures->textures_table, slot);
}

void rsx_d3d12_textures_room(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands, uint32_t count)
{
   while (RSX_D3D12_TEXTURES_SLOTS - textures->textures_table.table_used < count)
   {
      const uint32_t slot = rsx_texture_table_unused(&textures->textures_table);
      if (slot == RSX_TEXTURE_TABLE_NONE)
      {
         rsx_d3d12_textures_empty(textures, commands);
         textures->textures_emptied++;
         return;
      }
      rsx_d3d12_textures_oldest(textures, commands, slot);
   }
}

void rsx_d3d12_textures_frame(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands)
{
   unsigned i;

   textures->textures_table.table_frame++;
   for (i = 0; i < RSX_D3D12_TEXTURES_A_FRAME && textures->textures_table.table_used > RSX_D3D12_TEXTURES_SLOTS / 4 * 3; i++)
   {
      const uint32_t slot = rsx_texture_table_unused(&textures->textures_table);
      if (slot == RSX_TEXTURE_TABLE_NONE)
         return;
      rsx_d3d12_textures_oldest(textures, commands, slot);
   }
}

void rsx_d3d12_textures_free(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands)
{
   void (*release)(void*, struct rsx_d3d12_texture*) = textures->textures_release;
   void *user = textures->textures_release_user;

   rsx_d3d12_textures_empty(textures, commands);
   rsx_d3d12_texture_memory_free(&textures->textures_memory, commands);
   free(textures->textures_slots);
   free(textures->textures_sampler_keys);
   free(textures->textures_sampler_taken);
   if (textures->textures_level_own)
      ID3D12Resource_Release(textures->textures_level_own);
   /* descriptors on these are only copied from, never read by a list */
   if (textures->textures_views)
      ID3D12DescriptorHeap_Release(textures->textures_views);
   if (textures->textures_samplers)
      ID3D12DescriptorHeap_Release(textures->textures_samplers);
   if (textures->textures_upload.heap_device)
   {
      if (commands)
      {
         uint32_t i;
         for (i = 0; i < textures->textures_upload.heap_count; i++)
         {
            rsx_d3d12_commands_retire(commands, (IUnknown*)textures->textures_upload.heap_pages[i]);
            textures->textures_upload.heap_pages[i] = NULL;
         }
         textures->textures_upload.heap_count = 0;
      }
      rsx_d3d12_heap_free(&textures->textures_upload);
   }
   memset(textures, 0, sizeof(*textures));
   textures->textures_release      = release;
   textures->textures_release_user = user;
}

static uint32_t rsx_d3d12_key_hash(const void *key, size_t size)
{
   /* FNV-1a over the key's bytes */
   const uint8_t *bytes = (const uint8_t*)key;
   uint32_t hash = 2166136261u;
   size_t i;
   for (i = 0; i < size; i++)
      hash = (hash ^ bytes[i]) * 16777619u;
   return hash;
}

struct rsx_d3d12_texture *rsx_d3d12_textures_find(struct rsx_d3d12_textures *textures,
      const struct rsx_d3d11_texture_key *key)
{
   uint32_t slot = rsx_texture_table_first(&textures->textures_table, rsx_d3d12_key_hash(key, sizeof(*key)));
   for (; slot != RSX_TEXTURE_TABLE_NONE; slot = rsx_texture_table_next(&textures->textures_table, slot))
   {
      struct rsx_d3d12_texture *texture = &textures->textures_slots[slot];
      if (!memcmp(&texture->texture_key, key, sizeof(*key)))
      {
         rsx_texture_table_use(&textures->textures_table, slot);
         return texture;
      }
   }
   return NULL;
}

struct rsx_d3d12_texture *rsx_d3d12_textures_add(struct rsx_d3d12_textures *textures,
      struct rsx_d3d12_commands *commands, const struct rsx_d3d11_texture_key *key,
      DXGI_FORMAT format, DXGI_FORMAT view_format)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC view;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   struct rsx_d3d12_texture *texture;
   struct rsx_d3d12_texture_place place;
   ID3D12Resource *resource;
   uint32_t slot;

   if (!key->key_width || !key->key_levels || (!key->key_height && key->key_kind != RSX_D3D11_TEXTURE_1D))
      return NULL;

   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = key->key_kind == RSX_D3D11_TEXTURE_3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
      : (key->key_kind == RSX_D3D11_TEXTURE_1D ? D3D12_RESOURCE_DIMENSION_TEXTURE1D : D3D12_RESOURCE_DIMENSION_TEXTURE2D);
   desc.Width            = key->key_scale ? rsx_image_scaled_side(key->key_width, key->key_scale) : key->key_width;
   desc.Height           = key->key_kind == RSX_D3D11_TEXTURE_1D ? 1
      : (key->key_scale ? rsx_image_scaled_side(key->key_height, key->key_scale) : key->key_height);
   desc.DepthOrArraySize = key->key_kind == RSX_D3D11_TEXTURE_3D ? (key->key_depth ? key->key_depth : 1)
      : (key->key_kind == RSX_D3D11_TEXTURE_CUBE ? 6 : 1);
   desc.MipLevels        = key->key_levels;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   /* made to be written: its texels follow */
   resource = rsx_d3d12_texture_memory_texture(&textures->textures_memory, commands, &desc, &place);
   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   if (!resource && (FAILED(ID3D12Device_CreateCommittedResource(textures->textures_device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&resource)) || !resource))
      return NULL;

   rsx_d3d12_textures_room(textures, commands, 1);
   slot    = rsx_texture_table_add(&textures->textures_table, rsx_d3d12_key_hash(key, sizeof(*key)));
   texture = &textures->textures_slots[slot];
   memset(texture, 0, sizeof(*texture));
   texture->texture_key      = *key;
   texture->texture_resource = resource;
   texture->texture_place    = place;
   texture->texture_state    = D3D12_RESOURCE_STATE_COPY_DEST;
   texture->texture_desc     = desc;
   texture->texture_levels   = key->key_levels;
   texture->texture_made     = ++textures->textures_made;
   texture->texture_view.ptr = textures->textures_views_start.ptr + (SIZE_T)textures->textures_views_step * slot;

   memset(&view, 0, sizeof(view));
   view.Format                  = view_format != DXGI_FORMAT_UNKNOWN ? view_format : format;
   view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   if (key->key_kind == RSX_D3D11_TEXTURE_1D)
   {
      view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE1D;
      view.Texture1D.MipLevels = key->key_levels;
   }
   else if (key->key_kind == RSX_D3D11_TEXTURE_3D)
   {
      view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE3D;
      view.Texture3D.MipLevels = key->key_levels;
   }
   else if (key->key_kind == RSX_D3D11_TEXTURE_CUBE)
   {
      view.ViewDimension         = D3D12_SRV_DIMENSION_TEXTURECUBE;
      view.TextureCube.MipLevels = key->key_levels;
   }
   else
   {
      view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE2D;
      view.Texture2D.MipLevels = key->key_levels;
   }
   ID3D12Device_CreateShaderResourceView(textures->textures_device, resource, &view, texture->texture_view);

   return texture;
}

void *rsx_d3d12_texture_level(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_texture *texture, unsigned level, unsigned face,
      uint32_t *row_pitch, uint32_t *rows, bool *retry)
{
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
   UINT64 total = 0, row_bytes = 0;
   UINT row_count = 0;
   UINT index     = level + face * texture->texture_levels;
   uint32_t offset = 0;
   uint8_t *mapping;

   *retry = false;
   textures->textures_level_from = NULL;
   if (level >= texture->texture_levels || !commands->commands_list)
      return NULL;

   /* how Direct3D wants the level laid out: its rows a multiple of 256
    * bytes apart, its place a multiple of 512 */
   ID3D12Device_GetCopyableFootprints(textures->textures_device, &texture->texture_desc, index, 1, 0,
         &footprint, &row_count, &row_bytes, &total);
   if (!total || total > 0xFFFFFFFFu)
      return NULL;

   if (total <= textures->textures_upload.heap_size)
   {
      mapping = (uint8_t*)rsx_d3d12_heap_alloc(&textures->textures_upload, commands, (uint32_t)total,
            D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &offset);
      if (!mapping)
      {
         /* every page is the GPU's to copy from still */
         *retry = true;
         return NULL;
      }
      textures->textures_level_from = rsx_d3d12_heap_page(&textures->textures_upload);
   }
   else
   {
      /* larger than a page: a buffer for this one copy */
      D3D12_HEAP_PROPERTIES heap;
      D3D12_RESOURCE_DESC desc;
      D3D12_RANGE none;
      void *mapped = NULL;

      memset(&heap, 0, sizeof(heap));
      heap.Type = D3D12_HEAP_TYPE_UPLOAD;
      memset(&desc, 0, sizeof(desc));
      desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width            = total;
      desc.Height           = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels        = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(ID3D12Device_CreateCommittedResource(textures->textures_device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                  D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&textures->textures_level_own))
            || !textures->textures_level_own)
         return NULL;
      none.Begin = none.End = 0;
      if (FAILED(ID3D12Resource_Map(textures->textures_level_own, 0, &none, &mapped)) || !mapped)
      {
         ID3D12Resource_Release(textures->textures_level_own);
         textures->textures_level_own = NULL;
         return NULL;
      }
      mapping = (uint8_t*)mapped;
      textures->textures_level_from = textures->textures_level_own;
   }

   footprint.Offset                  = offset;
   textures->textures_level_footprint = footprint;
   textures->textures_level_index     = index;
   *row_pitch = footprint.Footprint.RowPitch;
   *rows      = row_count;
   return mapping;
}

void rsx_d3d12_texture_level_cancel(struct rsx_d3d12_textures *textures)
{
   /* no list has it */
   if (textures->textures_level_own)
      ID3D12Resource_Release(textures->textures_level_own);
   textures->textures_level_own  = NULL;
   textures->textures_level_from = NULL;
}

void rsx_d3d12_texture_level_done(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_texture *texture)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;

   if (!textures->textures_level_from || !commands->commands_list)
      return;

   if (texture->texture_state != D3D12_RESOURCE_STATE_COPY_DEST)
   {
      rsx_d3d12_commands_transition(commands, texture->texture_resource, texture->texture_state,
            D3D12_RESOURCE_STATE_COPY_DEST);
      texture->texture_state = D3D12_RESOURCE_STATE_COPY_DEST;
   }

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   dst.pResource        = texture->texture_resource;
   dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.SubresourceIndex = textures->textures_level_index;
   src.pResource        = textures->textures_level_from;
   src.Type             = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   src.PlacedFootprint  = textures->textures_level_footprint;
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, NULL);

   if (textures->textures_level_own)
   {
      /* its one copy is in the list: it goes when the GPU has made it */
      rsx_d3d12_commands_retire(commands, (IUnknown*)textures->textures_level_own);
      textures->textures_level_own = NULL;
   }
   textures->textures_level_from = NULL;
}

void rsx_d3d12_texture_copy_out(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture,
      unsigned level, unsigned face, ID3D12Resource *to)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;

   if (level >= texture->texture_levels || !commands->commands_list)
      return;

   if (texture->texture_state != D3D12_RESOURCE_STATE_COPY_SOURCE)
   {
      rsx_d3d12_commands_transition(commands, texture->texture_resource, texture->texture_state,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
      texture->texture_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
   }

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   dst.pResource        = to;
   dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   src.pResource        = texture->texture_resource;
   src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   src.SubresourceIndex = level + face * texture->texture_levels;
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, NULL);
}

void rsx_d3d12_texture_copy(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture,
      unsigned level, unsigned face, uint32_t x, uint32_t y, uint32_t z, ID3D12Resource *from,
      uint32_t from_x, uint32_t from_y, uint32_t width, uint32_t height)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_BOX box;

   if (level >= texture->texture_levels || !commands->commands_list)
      return;

   if (texture->texture_state != D3D12_RESOURCE_STATE_COPY_DEST)
   {
      rsx_d3d12_commands_transition(commands, texture->texture_resource, texture->texture_state,
            D3D12_RESOURCE_STATE_COPY_DEST);
      texture->texture_state = D3D12_RESOURCE_STATE_COPY_DEST;
   }

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   dst.pResource        = texture->texture_resource;
   dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.SubresourceIndex = level + face * texture->texture_levels;
   src.pResource        = from;
   src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   box.left   = from_x;
   box.top    = from_y;
   box.front  = 0;
   box.right  = from_x + width;
   box.bottom = from_y + height;
   box.back   = 1;
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, x, y, z, &src, width ? &box : NULL);
}

void rsx_d3d12_texture_read(struct rsx_d3d12_commands *commands, struct rsx_d3d12_texture *texture)
{
   if (!texture || !texture->texture_resource || !commands->commands_list
         || texture->texture_state == RSX_D3D12_TEXTURE_READ)
      return;
   rsx_d3d12_commands_transition(commands, texture->texture_resource, texture->texture_state,
         RSX_D3D12_TEXTURE_READ);
   texture->texture_state = RSX_D3D12_TEXTURE_READ;
}

D3D12_CPU_DESCRIPTOR_HANDLE rsx_d3d12_sampler(struct rsx_d3d12_textures *textures,
      const struct rsx_d3d11_sampler_key *key)
{
   /* the two versions' descriptions are one structure under two names */
   typedef char rsx_d3d12_sampler_same[sizeof(D3D12_SAMPLER_DESC) == sizeof(D3D11_SAMPLER_DESC) ? 1 : -1];
   D3D12_CPU_DESCRIPTOR_HANDLE handle;
   D3D11_SAMPLER_DESC desc11;
   D3D12_SAMPLER_DESC desc;
   uint32_t slot = rsx_d3d12_key_hash(key, sizeof(*key)) & (RSX_D3D12_SAMPLERS_SLOTS - 1);

   (void)sizeof(rsx_d3d12_sampler_same);
   while (textures->textures_sampler_taken[slot])
   {
      if (!memcmp(&textures->textures_sampler_keys[slot], key, sizeof(*key)))
      {
         handle.ptr = textures->textures_samplers_start.ptr + (SIZE_T)textures->textures_samplers_step * slot;
         return handle;
      }
      slot = (slot + 1) & (RSX_D3D12_SAMPLERS_SLOTS - 1);
   }

   if (textures->textures_samplers_used >= RSX_D3D12_SAMPLERS_SLOTS / 4 * 3)
   {
      /* more kinds than a game has: started over. What tables hold are
       * copies, which stay as they are. */
      memset(textures->textures_sampler_taken, 0, RSX_D3D12_SAMPLERS_SLOTS);
      textures->textures_samplers_used = 0;
      textures->textures_samplers_epoch++;
      slot = rsx_d3d12_key_hash(key, sizeof(*key)) & (RSX_D3D12_SAMPLERS_SLOTS - 1);
   }

   rsx_d3d11_state_sampler_desc(key, &desc11);
   desc.Filter         = (D3D12_FILTER)desc11.Filter;
   desc.AddressU       = (D3D12_TEXTURE_ADDRESS_MODE)desc11.AddressU;
   desc.AddressV       = (D3D12_TEXTURE_ADDRESS_MODE)desc11.AddressV;
   desc.AddressW       = (D3D12_TEXTURE_ADDRESS_MODE)desc11.AddressW;
   desc.MipLODBias     = desc11.MipLODBias;
   desc.MaxAnisotropy  = desc11.MaxAnisotropy;
   desc.ComparisonFunc = (D3D12_COMPARISON_FUNC)desc11.ComparisonFunc;
   desc.BorderColor[0] = desc11.BorderColor[0];
   desc.BorderColor[1] = desc11.BorderColor[1];
   desc.BorderColor[2] = desc11.BorderColor[2];
   desc.BorderColor[3] = desc11.BorderColor[3];
   desc.MinLOD         = desc11.MinLOD;
   desc.MaxLOD         = desc11.MaxLOD;

   handle.ptr = textures->textures_samplers_start.ptr + (SIZE_T)textures->textures_samplers_step * slot;
   ID3D12Device_CreateSampler(textures->textures_device, &desc, handle);
   textures->textures_sampler_keys[slot]  = *key;
   textures->textures_sampler_taken[slot] = 1;
   textures->textures_samplers_used++;
   return handle;
}

void *rsx_d3d12_frame_begin(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t *row_pitch, uint32_t *offset, bool *retry)
{
   uint32_t pitch = (width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1)
                  & ~(uint32_t)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   void *mapping;

   *retry = false;
   if (!commands->commands_list || !width || !height || width > 16384 || height > 16384
         || (uint64_t)pitch * height > textures->textures_upload.heap_size)
      return NULL;

   mapping = rsx_d3d12_heap_alloc(&textures->textures_upload, commands, pitch * height,
         D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, offset);
   if (!mapping)
      *retry = true;
   *row_pitch = pitch;
   return mapping;
}

void rsx_d3d12_frame_end(struct rsx_d3d12_textures *textures, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t row_pitch, uint32_t offset,
      ID3D12Resource *to, D3D12_RESOURCE_STATES to_state,
      DXGI_FORMAT format)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = rsx_d3d12_heap_page(&textures->textures_upload);
   src.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   src.PlacedFootprint.Offset             = offset;
   src.PlacedFootprint.Footprint.Format   = format;
   src.PlacedFootprint.Footprint.Width    = width;
   src.PlacedFootprint.Footprint.Height   = height;
   src.PlacedFootprint.Footprint.Depth    = 1;
   src.PlacedFootprint.Footprint.RowPitch = row_pitch;
   dst.pResource = to;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

   rsx_d3d12_commands_transition(commands, to, to_state, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, NULL);
   rsx_d3d12_commands_transition(commands, to, D3D12_RESOURCE_STATE_COPY_DEST, to_state);
}

void rsx_d3d12_picture_free(struct rsx_d3d12_picture *picture, struct rsx_d3d12_commands *commands)
{
   if (picture->picture_texture)
   {
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)picture->picture_texture);
      else
         ID3D12Resource_Release(picture->picture_texture);
   }
   /* a descriptor is copied where it is used: nothing reads this one later */
   if (picture->picture_heap)
      ID3D12DescriptorHeap_Release(picture->picture_heap);
   memset(picture, 0, sizeof(*picture));
}

bool rsx_d3d12_picture_make(struct rsx_d3d12_picture *picture, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height, uint32_t layers, bool array, DXGI_FORMAT format, const void *texels)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC view;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_RANGE none;
   ID3D12Resource *upload = NULL;
   ID3D12Device *device   = commands->commands_device;
   const uint32_t texel   = format == DXGI_FORMAT_R8_UNORM ? 1 : 4;
   const uint32_t row     = width * texel;
   const uint32_t pitch   = (row + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(uint32_t)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   const uint32_t slice   = (pitch * height + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1)
      & ~(uint32_t)(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
   uint8_t *mapped        = NULL;
   uint32_t step          = 0;
   uint32_t layer, y;

   memset(picture, 0, sizeof(*picture));
   if (!width || !height || !layers || !commands->commands_list)
      return false;

   memset(&heap, 0, sizeof(heap));
   memset(&desc, 0, sizeof(desc));
   heap.Type             = D3D12_HEAP_TYPE_DEFAULT;
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = width;
   desc.Height           = height;
   desc.DepthOrArraySize = (UINT16)layers;
   desc.MipLevels        = 1;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   if (FAILED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&picture->picture_texture)))
      picture->picture_texture = NULL;

   heap.Type             = D3D12_HEAP_TYPE_UPLOAD;
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = (UINT64)slice * layers;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.Format           = DXGI_FORMAT_UNKNOWN;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (     !picture->picture_texture
         || FAILED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&upload)))
      upload = NULL;

   memset(&none, 0, sizeof(none));
   if (     !upload
         || FAILED(ID3D12Resource_Map(upload, 0, &none, (void**)&mapped))
         || !rsx_d3d12_textures_heap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
               &picture->picture_heap, &picture->picture_view, &step))
   {
      if (upload)
         ID3D12Resource_Release(upload);
      /* in no list yet */
      rsx_d3d12_picture_free(picture, NULL);
      return false;
   }

   for (layer = 0; layer < layers; layer++)
   {
      D3D12_TEXTURE_COPY_LOCATION to;
      D3D12_TEXTURE_COPY_LOCATION from;

      for (y = 0; y < height; y++)
      {
         uint8_t *at = mapped + (size_t)slice * layer + (size_t)pitch * y;
         if (texels)
            memcpy(at, (const uint8_t*)texels + ((size_t)height * layer + y) * row, row);
         else
            memset(at, 0, row);
      }

      memset(&to, 0, sizeof(to));
      memset(&from, 0, sizeof(from));
      to.pResource                               = picture->picture_texture;
      to.Type                                    = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      to.SubresourceIndex                        = layer;
      from.pResource                             = upload;
      from.Type                                  = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      from.PlacedFootprint.Offset                = (UINT64)slice * layer;
      from.PlacedFootprint.Footprint.Format      = format;
      from.PlacedFootprint.Footprint.Width       = width;
      from.PlacedFootprint.Footprint.Height      = height;
      from.PlacedFootprint.Footprint.Depth       = 1;
      from.PlacedFootprint.Footprint.RowPitch    = pitch;
      ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &to, 0, 0, 0, &from, NULL);
   }
   ID3D12Resource_Unmap(upload, 0, NULL);
   rsx_d3d12_commands_retire(commands, (IUnknown*)upload);
   rsx_d3d12_commands_transition(commands, picture->picture_texture,
         D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

   memset(&view, 0, sizeof(view));
   view.Format                  = format;
   view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   if (array)
   {
      view.ViewDimension            = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
      view.Texture2DArray.MipLevels = 1;
      view.Texture2DArray.ArraySize = layers;
   }
   else
   {
      view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE2D;
      view.Texture2D.MipLevels = 1;
   }
   ID3D12Device_CreateShaderResourceView(device, picture->picture_texture, &view, picture->picture_view);
   return true;
}

#endif /* _WIN32 */
