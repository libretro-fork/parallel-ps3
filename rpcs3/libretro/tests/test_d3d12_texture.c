/* The Direct3D 12 renderer's textures and samplers
 * (Emu/RSX/D3D12/d3d12_texture.c) on a Direct3D 12 driver: more textures
 * than the table keeps, so that it is emptied while lists that copy into
 * the old ones are still to run; each one's texels written where the module
 * says and copied back out, and all the copies read at the end. One texture
 * has a level larger than a page of the upload heap, which goes through a
 * buffer of its own. More kinds of sampler than are kept, so that they are
 * started over. Then many times the memory the textures' blocks have at the
 * start, given up a hundred at a time while lists still read them, so that
 * places are had again and more blocks asked for. No list is waited for
 * until the last.
 *
 * Windows only; under wine it runs on vkd3d-proton. Not part of `check`.
 *
 * Usage: test_d3d12_texture.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include "../libretro_d3d12_device.h"
#include "../../Emu/RSX/D3D12/d3d12_commands.h"
#include "../../Emu/RSX/D3D12/d3d12_texture.h"
#include "test_common.h"

#define TEXTURES 2300   /* more than three quarters of RSX_D3D12_TEXTURES_SLOTS */
#define SIDE     8
#define PITCH    256
#define LARGE    512    /* a texture of 1 MB */
#define LARGES   600
#define BIG      2100   /* a level of more bytes than RSX_D3D12_TEXTURES_UPLOAD */

EXTERN_C const GUID IID_ID3D12Resource;

static unsigned released;

static void on_release(void *user, struct rsx_d3d12_texture *texture)
{
   (void)user;
   (void)texture;
   released++;
}

static uint32_t texel_of(uint32_t texture, uint32_t x, uint32_t y)
{
   return 0xFF000000u | ((texture & 0xFFFu) << 8) | ((x * 13u + y * 7u + texture) & 0xFFu);
}

/* the texture's texels out again, to where they are read at the end */
static void copy_out(struct rsx_d3d12_commands *c, struct rsx_d3d12_texture *texture, ID3D12Resource *out,
      UINT64 at, unsigned from, unsigned width, unsigned height, unsigned pitch)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_BOX box;

   rsx_d3d12_commands_transition(c, texture->texture_resource, texture->texture_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
   texture->texture_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = texture->texture_resource;
   src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource = out;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint.Offset             = at;
   dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_B8G8R8A8_UNORM;
   dst.PlacedFootprint.Footprint.Width    = width;
   dst.PlacedFootprint.Footprint.Height   = height;
   dst.PlacedFootprint.Footprint.Depth    = 1;
   dst.PlacedFootprint.Footprint.RowPitch = pitch;
   box.left   = box.top = from;
   box.front  = 0;
   box.right  = from + width;
   box.bottom = from + height;
   box.back   = 1;
   ID3D12GraphicsCommandList_CopyTextureRegion(c->commands_list, &dst, 0, 0, 0, &src, &box);
   rsx_d3d12_texture_read(c, texture);
}

int main(void)
{
   struct rsx_d3d12_commands c;
   struct rsx_d3d12_textures textures;
   struct rsx_d3d11_texture_key key;
   struct rsx_d3d11_sampler_key sampler;
   struct rsx_d3d12_texture *texture;
   D3D12_CPU_DESCRIPTOR_HANDLE first, again;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *out = NULL;
   const UINT64 big_at = (UINT64)TEXTURES * PITCH * SIDE;
   const UINT64 large_at = big_at + 513 * PITCH;
   uint32_t n, blocks = 0, small_in_blocks = 0, large_waits = 0, in_blocks = 0, again_had = 0;
   uint8_t *read = NULL;
   uint32_t i, x, y, wrong = 0, row_pitch = 0, rows = 0, waits = 0;
   uint32_t *texels;
   bool retry = false;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_texture: no Direct3D 12 device here: skipped\n");
      return 0;
   }

   memset(&textures, 0, sizeof(textures));
   textures.textures_release = on_release;
   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   TEST_CHECK(rsx_d3d12_textures_make(&textures, lr_d3d12_device()));

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = large_at + (UINT64)LARGES * PITCH * SIDE;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommittedResource(lr_d3d12_device(), &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&out)));
   if (test_failures || !out)
      return 1;

   memset(&key, 0, sizeof(key));
   key.key_width  = SIDE;
   key.key_height = SIDE;
   key.key_depth  = 1;
   key.key_levels = 1;
   key.key_kind   = RSX_D3D11_TEXTURE_2D;

   for (i = 0; i < TEXTURES && c.commands_list; i++)
   {
      key.key_address = 0x10000u + i * 0x100u;
      TEST_CHECK(!rsx_d3d12_textures_find(&textures, &key));
      texture = rsx_d3d12_textures_add(&textures, &c, &key, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_UNKNOWN);
      TEST_CHECK(texture && rsx_d3d12_textures_find(&textures, &key) == texture);
      if (!texture)
         break;
      small_in_blocks += texture->texture_place.memory_size != 0;
      texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      if (!texels && retry)
      {
         /* every page of the upload heap is the GPU's still */
         waits++;
         rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));
         texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      }
      TEST_CHECK(texels && rows == SIDE && row_pitch >= SIDE * 4 && !(row_pitch & 255u));
      if (!texels)
         break;
      for (y = 0; y < SIDE; y++)
         for (x = 0; x < SIDE; x++)
            ((uint32_t*)((uint8_t*)texels + (size_t)y * row_pitch))[x] = texel_of(i, x, y);
      rsx_d3d12_texture_level_done(&textures, &c, texture);
      rsx_d3d12_texture_read(&c, texture);
      TEST_CHECK(texture->texture_state == RSX_D3D12_TEXTURE_READ);
      copy_out(&c, texture, out, (UINT64)i * PITCH * SIDE, 0, SIDE, SIDE, PITCH);
      if ((i % 16u) == 15u)
      {
         rsx_d3d12_commands_run(&c);
         rsx_d3d12_textures_frame(&textures, &c);
      }
   }
   /* the old ones went, never all at once */
   TEST_CHECK(!textures.textures_emptied && released + textures.textures_table.table_used == TEXTURES);
   TEST_CHECK(TEXTURES <= RSX_D3D12_TEXTURES_SLOTS || released >= TEXTURES - RSX_D3D12_TEXTURES_SLOTS);

   /* a level larger than a page: a row of it is read back */
   key.key_address = 0x7000000u;
   key.key_width   = BIG;
   key.key_height  = BIG;
   texture = rsx_d3d12_textures_add(&textures, &c, &key, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_UNKNOWN);
   TEST_CHECK(texture != NULL);
   if (texture)
   {
      texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      TEST_CHECK(texels && !retry && rows == BIG && textures.textures_level_own);
      if (texels)
      {
         for (y = 0; y < BIG; y++)
            for (x = 0; x < BIG; x++)
               ((uint32_t*)((uint8_t*)texels + (size_t)y * row_pitch))[x] = texel_of(y, x, 0);
         rsx_d3d12_texture_level_done(&textures, &c, texture);
         TEST_CHECK(!textures.textures_level_own);
         /* its last 64 texels of every 33rd row, 64 rows of them */
         {
            D3D12_TEXTURE_COPY_LOCATION dst, src;
            D3D12_BOX box;
            rsx_d3d12_commands_transition(&c, texture->texture_resource, texture->texture_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
            texture->texture_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
            for (y = 0; y < 64; y++)
            {
               memset(&dst, 0, sizeof(dst));
               memset(&src, 0, sizeof(src));
               src.pResource = texture->texture_resource;
               src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
               dst.pResource = out;
               dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
               dst.PlacedFootprint.Offset             = big_at + (UINT64)y * 512;
               dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_B8G8R8A8_UNORM;
               dst.PlacedFootprint.Footprint.Width    = 64;
               dst.PlacedFootprint.Footprint.Height   = 1;
               dst.PlacedFootprint.Footprint.Depth    = 1;
               dst.PlacedFootprint.Footprint.RowPitch = 256;
               box.left = BIG - 64; box.right = BIG; box.top = y * 33; box.bottom = y * 33 + 1; box.front = 0; box.back = 1;
               ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, &box);
            }
            rsx_d3d12_texture_read(&c, texture);
         }
      }
   }

   /* a texture of one row */
   key.key_address = 0x7800000u;
   key.key_width   = 64;
   key.key_height  = 0;
   key.key_kind    = RSX_D3D11_TEXTURE_1D;
   texture = rsx_d3d12_textures_add(&textures, &c, &key, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_UNKNOWN);
   TEST_CHECK(texture != NULL);
   if (texture)
   {
      texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      TEST_CHECK(texels && rows == 1);
      if (texels)
      {
         D3D12_TEXTURE_COPY_LOCATION dst, src;
         for (x = 0; x < 64; x++)
            texels[x] = texel_of(77, x, 5);
         rsx_d3d12_texture_level_done(&textures, &c, texture);
         rsx_d3d12_commands_transition(&c, texture->texture_resource, texture->texture_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
         texture->texture_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
         memset(&dst, 0, sizeof(dst));
         memset(&src, 0, sizeof(src));
         src.pResource = texture->texture_resource;
         src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         dst.pResource = out;
         dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         dst.PlacedFootprint.Offset             = big_at + (UINT64)512 * PITCH;
         dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_B8G8R8A8_UNORM;
         dst.PlacedFootprint.Footprint.Width    = 64;
         dst.PlacedFootprint.Footprint.Height   = 1;
         dst.PlacedFootprint.Footprint.Depth    = 1;
         dst.PlacedFootprint.Footprint.RowPitch = 256;
         ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, NULL);
         rsx_d3d12_texture_read(&c, texture);
      }
   }

   /* 600 MB of textures, 120 at a time */
   key.key_kind   = RSX_D3D11_TEXTURE_2D;
   key.key_width  = LARGE;
   key.key_height = LARGE;
   for (i = 0; i < LARGES && c.commands_list; i++)
   {
      key.key_address = 0x8000000u + i * 0x100u;
      texture = rsx_d3d12_textures_add(&textures, &c, &key, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_UNKNOWN);
      TEST_CHECK(texture != NULL);
      if (!texture)
         break;
      if (texture->texture_place.memory_size)
      {
         in_blocks++;
         again_had += textures.textures_memory.memory_blocks[texture->texture_place.memory_block]->block_reused;
      }
      texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      if (!texels && retry)
      {
         large_waits++;
         rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));
         texels = (uint32_t*)rsx_d3d12_texture_level(&textures, &c, texture, 0, 0, &row_pitch, &rows, &retry);
      }
      TEST_CHECK(texels && rows == LARGE);
      if (!texels)
         break;
      for (y = 0; y < LARGE; y++)
         for (x = 0; x < LARGE; x++)
            ((uint32_t*)((uint8_t*)texels + (size_t)y * row_pitch))[x] = texel_of(i, x, y);
      rsx_d3d12_texture_level_done(&textures, &c, texture);
      /* read out at once, or - a place had again too early shows - with the
       * last of those it is with */
      rsx_d3d12_texture_read(&c, texture);
      if (i % 120 == 119 || i == LARGES - 1)
      {
         for (n = i - i % 120; n <= i; n++)
         {
            key.key_address = 0x8000000u + n * 0x100u;
            texture = rsx_d3d12_textures_find(&textures, &key);
            TEST_CHECK(texture != NULL);
            if (texture)
               copy_out(&c, texture, out, large_at + (UINT64)n * PITCH * SIDE, LARGE - SIDE, SIDE, SIDE, PITCH);
         }
         rsx_d3d12_textures_empty(&textures, &c);
         rsx_d3d12_commands_run(&c);
      }
   }
   TEST_CHECK(in_blocks && again_had && small_in_blocks);
   blocks = textures.textures_memory.memory_count;

   /* the samplers: a kind is made once, until there are more kinds than
    * are kept */
   memset(&sampler, 0, sizeof(sampler));
   sampler.sampler_wrap_s = sampler.sampler_wrap_t = sampler.sampler_wrap_r = 1;
   sampler.sampler_min = sampler.sampler_mag = 1;
   sampler.sampler_anisotropy = 1;
   sampler.sampler_max_lod = 12.0f;
   first = rsx_d3d12_sampler(&textures, &sampler);
   again = rsx_d3d12_sampler(&textures, &sampler);
   TEST_CHECK(first.ptr && first.ptr == again.ptr && textures.textures_samplers_used == 1);
   for (i = 1; i <= RSX_D3D12_SAMPLERS_SLOTS; i++)
   {
      sampler.sampler_border = i;
      TEST_CHECK(rsx_d3d12_sampler(&textures, &sampler).ptr != 0);
   }
   TEST_CHECK(textures.textures_samplers_epoch == 1);
   TEST_CHECK(textures.textures_samplers_used > 0 && textures.textures_samplers_used < RSX_D3D12_SAMPLERS_SLOTS / 4 * 3);

   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));

   TEST_CHECK(SUCCEEDED(ID3D12Resource_Map(out, 0, NULL, (void**)&read)) && read);
   if (read)
   {
      for (i = 0; i < TEXTURES; i++)
      {
         int bad = 0;
         for (y = 0; y < SIDE; y++)
            for (x = 0; x < SIDE; x++)
               if (((const uint32_t*)(read + (size_t)i * PITCH * SIDE + (size_t)y * PITCH))[x] != texel_of(i, x, y))
                  bad = 1;
         wrong += bad;
      }
      for (y = 0; y < 64; y++)
         for (x = 0; x < 64; x++)
            if (((const uint32_t*)(read + big_at + (size_t)y * 512))[x] != texel_of(y * 33, BIG - 64 + x, 0))
               wrong++;
      for (x = 0; x < 64; x++)
         if (((const uint32_t*)(read + big_at + (size_t)512 * PITCH))[x] != texel_of(77, x, 5))
            wrong++;
      for (i = 0; i < LARGES; i++)
      {
         int bad = 0;
         for (y = 0; y < SIDE; y++)
            for (x = 0; x < SIDE; x++)
               if (((const uint32_t*)(read + large_at + (size_t)i * PITCH * SIDE + (size_t)y * PITCH))[x]
                     != texel_of(i, LARGE - SIDE + x, LARGE - SIDE + y))
                  bad = 1;
         wrong += bad;
      }
      TEST_CHECK(wrong == 0);
   }

   printf("test_d3d12_texture: %u small ones in blocks; %d of 1 MB, %u in blocks, %u of those where others may have been, %u blocks at the end, %u waits for a page\n",
         (unsigned)small_in_blocks, LARGES, (unsigned)in_blocks, (unsigned)again_had, (unsigned)blocks, (unsigned)large_waits);
   printf("test_d3d12_texture: %d textures written and read back, the table emptied %u times with lists still to run (the queue waited for %u times for a page), one level through a buffer of its own, one texture of a single row, the samplers started over once: %u wrong: %s\n",
         TEXTURES, (unsigned)textures.textures_emptied, (unsigned)waits, (unsigned)wrong, test_failures ? "FAIL" : "ok");

   rsx_d3d12_textures_free(&textures, NULL);
   ID3D12Resource_Release(out);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   return test_failures ? 1 : 0;
}
