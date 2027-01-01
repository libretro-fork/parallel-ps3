/* The Direct3D 12 renderer's draw targets (Emu/RSX/D3D12/d3d12_target.c) on
 * a Direct3D 12 driver: buffers at more places than are kept, so that the
 * one unused longest goes while lists that clear it are still to run -
 * which it must outlive (rsx_d3d12_commands_retire); each cleared whole to
 * one colour and in a rectangle to another, copied out, and all the copies
 * read at the end: every one has the two colours where they belong. No list
 * is waited for until the last.
 *
 * Windows only; under wine it runs on vkd3d-proton. Not part of `check`.
 *
 * Usage: test_d3d12_target.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include "../libretro_d3d12_device.h"
#include "../../Emu/RSX/D3D12/d3d12_commands.h"
#include "../../Emu/RSX/D3D12/d3d12_target.h"
#include "test_common.h"

#define ROUNDS 1200
#define PLACES 41      /* more than RSX_D3D12_TARGETS_MAX */
#define SIDE   16
#define PITCH  256     /* a copied row's place: a multiple of 256 */

EXTERN_C const GUID IID_ID3D12Resource;

static unsigned released;

static void on_release(void *user, struct rsx_d3d12_target *target)
{
   (void)user;
   (void)target;
   released++;
}

/* a round's place, size and colours */
static void round_values(uint32_t i, uint32_t *address, uint32_t *side, float *whole, float *part)
{
   *address = 0x1000u * (1u + (i * 7u) % PLACES);
   /* a place is drawn to at another size now and then */
   *side    = (i % 11u == 10u) ? SIDE / 2 : SIDE;
   whole[0] = (float)(i & 255u) / 255.0f;            /* red */
   whole[1] = (float)((i >> 8) & 255u) / 255.0f;     /* green */
   whole[2] = 0.25f;
   whole[3] = 1.0f;
   part[0]  = 1.0f - whole[0];
   part[1]  = whole[1];
   part[2]  = 0.75f;
   part[3]  = 1.0f;
}

int main(void)
{
   struct rsx_d3d12_commands c;
   struct rsx_d3d12_targets targets;
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *shown = NULL, *out = NULL;
   uint8_t *read = NULL;
   uint32_t i, wrong = 0;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_target: no Direct3D 12 device here: skipped\n");
      return 0;
   }

   memset(&targets, 0, sizeof(targets));
   targets.targets_release = on_release;
   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   TEST_CHECK(rsx_d3d12_targets_make(&targets, lr_d3d12_device()));

   /* what a buffer is copied out to, as a frame is, and where the copies
    * are kept to be read */
   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = SIDE;
   desc.Height           = SIDE;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = RSX_D3D12_TARGET_COLOUR_FORMAT;
   desc.SampleDesc.Count = 1;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommittedResource(lr_d3d12_device(), &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_SOURCE, NULL, &IID_ID3D12Resource, (void**)&shown)));
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = (UINT64)(ROUNDS + 3) * PITCH * SIDE;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommittedResource(lr_d3d12_device(), &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&out)));
   if (test_failures || !shown || !out)
      return 1;

   for (i = 0; i < ROUNDS && c.commands_list; i++)
   {
      D3D12_TEXTURE_COPY_LOCATION dst, src;
      uint32_t address, side;
      float whole[4], part[4];
      int copied;

      round_values(i, &address, &side, whole, part);

      /* a colour buffer, and with every third a depth buffer at a place of
       * its own */
      TEST_CHECK(rsx_d3d12_targets_set(&targets, &c, address, (i % 3u) ? 0u : address + 0x800u, side, side));
      TEST_CHECK(targets.targets_now_colour && targets.targets_now_width == side);
      TEST_CHECK(!(i % 3u) == !!targets.targets_now_depth);
      rsx_d3d12_targets_bind(&targets, &c);
      rsx_d3d12_targets_clear(&targets, &c, 0, 0, 0x1000, 0x1000, whole, true, 0.5f, true, 7);
      /* the right half, and past the buffer's edge: cut off there */
      rsx_d3d12_targets_clear(&targets, &c, (int32_t)side / 2, 0, 0x1000, 0x1000, part, false, 0.0f, false, 0);

      copied = rsx_d3d12_targets_copy_out(&targets, &c, address, shown, D3D12_RESOURCE_STATE_COPY_SOURCE, SIDE, SIDE);
      TEST_CHECK(copied == (side == SIDE ? 2 : 1));
      TEST_CHECK(targets.targets_now_colour->target_state == D3D12_RESOURCE_STATE_RENDER_TARGET);
      TEST_CHECK(rsx_d3d12_targets_copy_out(&targets, &c, 0x7770000u, shown, D3D12_RESOURCE_STATE_COPY_SOURCE, SIDE, SIDE) == 0);

      memset(&dst, 0, sizeof(dst));
      memset(&src, 0, sizeof(src));
      src.pResource = shown;
      src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = out;
      dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Offset             = (UINT64)i * PITCH * SIDE;
      dst.PlacedFootprint.Footprint.Format   = RSX_D3D12_TARGET_COLOUR_FORMAT;
      dst.PlacedFootprint.Footprint.Width    = SIDE;
      dst.PlacedFootprint.Footprint.Height   = SIDE;
      dst.PlacedFootprint.Footprint.Depth    = 1;
      dst.PlacedFootprint.Footprint.RowPitch = PITCH;
      ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, NULL);

      if ((i % 8u) == 7u)
         rsx_d3d12_commands_run(&c);
   }

   /* several colour buffers at once, as a fragment program with several
    * outputs draws to: counted to the first that is none or is there
    * twice, all cleared together, each copied out */
   if (c.commands_list)
   {
      static const float both[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
      uint32_t many[4];
      unsigned k;

      many[0] = 0x900000u; many[1] = 0x910000u; many[2] = 0x900000u; many[3] = 0x930000u;
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 4, RSX_D3D12_TARGET_COLOUR_FORMAT, 0, SIDE, SIDE));
      TEST_CHECK(targets.targets_now_colours_count == 2);
      many[1] = 0;
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 4, RSX_D3D12_TARGET_COLOUR_FORMAT, 0, SIDE, SIDE));
      TEST_CHECK(targets.targets_now_colours_count == 1 && targets.targets_now_colour == targets.targets_now_colours[0]);
      many[1] = 0x910000u; many[2] = 0x920000u; many[3] = 0;
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 4, RSX_D3D12_TARGET_COLOUR_FORMAT, 0x940000u, SIDE, SIDE));
      TEST_CHECK(targets.targets_now_colours_count == 3 && targets.targets_now_depth);
      TEST_CHECK(targets.targets_now_colours[0]->target_address == 0x900000u
            && targets.targets_now_colours[2]->target_address == 0x920000u);
      /* the same again is the same buffers */
      k = targets.targets_made;
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 3, RSX_D3D12_TARGET_COLOUR_FORMAT, 0x940000u, SIDE, SIDE) && targets.targets_made == k);
      /* in another format the place holds another buffer; one that is not
       * of the frame's format is not copied out as a frame */
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 1, DXGI_FORMAT_R16G16B16A16_FLOAT, 0, SIDE, SIDE));
      TEST_CHECK(targets.targets_made == k + 1 && targets.targets_now_colour->target_format == DXGI_FORMAT_R16G16B16A16_FLOAT);
      TEST_CHECK(rsx_d3d12_targets_copy_out(&targets, &c, many[0], shown, D3D12_RESOURCE_STATE_COPY_SOURCE, SIDE, SIDE) == 0);
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 3, RSX_D3D12_TARGET_COLOUR_FORMAT, 0x940000u, SIDE, SIDE));
      TEST_CHECK(targets.targets_made == k + 1 && targets.targets_now_colours_count == 3);
      /* a place drawn to in turn at two sizes has two buffers, and none is
       * made again; the one that is not there now is not found */
      TEST_CHECK(rsx_d3d12_targets_set(&targets, &c, many[0], 0x940000u, SIDE / 2, SIDE / 2) && targets.targets_made == k + 3);
      {
         unsigned turn;
         for (turn = 0; turn < 8; turn++)
         {
            uint32_t w = 0, h = 0;
            const uint32_t now = (turn & 1u) ? SIDE / 2 : SIDE;
            TEST_CHECK(rsx_d3d12_targets_set(&targets, &c, many[0], 0x940000u, now, now) && targets.targets_made == k + 3);
            TEST_CHECK(rsx_d3d12_targets_size_at(&targets, many[0], &w, &h) && w == now && h == now);
            TEST_CHECK(rsx_d3d12_targets_depth_at(&targets, 0x940000u) == targets.targets_now_depth);
         }
      }
      TEST_CHECK(rsx_d3d12_targets_set_many(&targets, &c, many, 3, RSX_D3D12_TARGET_COLOUR_FORMAT, 0x940000u, SIDE, SIDE));
      TEST_CHECK(targets.targets_made == k + 3 && targets.targets_now_colours_count == 3);
      rsx_d3d12_targets_bind(&targets, &c);
      rsx_d3d12_targets_clear(&targets, &c, 0, 0, SIDE, SIDE, both, true, 1.0f, false, 0);
      for (k = 0; k < 3; k++)
      {
         D3D12_TEXTURE_COPY_LOCATION dst, src;
         TEST_CHECK(rsx_d3d12_targets_copy_out(&targets, &c, many[k], shown, D3D12_RESOURCE_STATE_COPY_SOURCE, SIDE, SIDE) == 2);
         memset(&dst, 0, sizeof(dst));
         memset(&src, 0, sizeof(src));
         src.pResource = shown;
         src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         dst.pResource = out;
         dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         dst.PlacedFootprint.Offset             = (UINT64)(ROUNDS + k) * PITCH * SIDE;
         dst.PlacedFootprint.Footprint.Format   = RSX_D3D12_TARGET_COLOUR_FORMAT;
         dst.PlacedFootprint.Footprint.Width    = SIDE;
         dst.PlacedFootprint.Footprint.Height   = SIDE;
         dst.PlacedFootprint.Footprint.Depth    = 1;
         dst.PlacedFootprint.Footprint.RowPitch = PITCH;
         ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, NULL);
      }
   }

   TEST_CHECK(targets.targets_made > PLACES);
   TEST_CHECK(released > 0);
   TEST_CHECK(c.commands_retired_count > 0 || released > 0);
   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));

   TEST_CHECK(SUCCEEDED(ID3D12Resource_Map(out, 0, NULL, (void**)&read)) && read);
   if (read)
   {
      for (i = 0; i < ROUNDS; i++)
      {
         const uint8_t *px = read + (size_t)i * PITCH * SIDE;
         uint32_t address, side, x, y;
         float whole[4], part[4];
         int bad = 0;

         round_values(i, &address, &side, whole, part);
         for (y = 0; y < side; y++)
            for (x = 0; x < side; x++)
            {
               /* blue, green, red, alpha */
               const float *want = x >= side / 2 ? part : whole;
               const uint8_t *p  = px + (size_t)y * PITCH + x * 4;
               int k;
               for (k = 0; k < 3; k++)
               {
                  int w = (int)(want[2 - k] * 255.0f + 0.5f);
                  if (p[k] < w - 1 || p[k] > w + 1)
                     bad = 1;
               }
               if (p[3] != 255)
                  bad = 1;
            }
         if (bad && !wrong)
            printf("test_d3d12_target: round %u: %u %u %u %u read first\n", (unsigned)i, px[0], px[1], px[2], px[3]);
         wrong += bad;
      }
      for (i = 0; i < 3; i++)
      {
         /* blue, green, red of 0.2 0.4 0.6: 153 102 51 */
         const uint8_t *px = read + (size_t)(ROUNDS + i) * PITCH * SIDE + (size_t)(SIDE - 1) * PITCH + (SIDE - 1) * 4;
         if (px[0] != 153 || px[1] != 102 || px[2] != 51 || px[3] != 255)
            wrong++;
      }
      TEST_CHECK(wrong == 0);
   }

   printf("test_d3d12_target: %d rounds at %d places: %u buffers made, %u given up while lists were to run, %u copies wrong: %s\n",
         ROUNDS, PLACES, (unsigned)targets.targets_made, released, (unsigned)wrong, test_failures ? "FAIL" : "ok");

   rsx_d3d12_targets_free(&targets, NULL);
   ID3D12Resource_Release(out);
   ID3D12Resource_Release(shown);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   return test_failures ? 1 : 0;
}
