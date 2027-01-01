/* The Direct3D 12 renderer's command lists (Emu/RSX/D3D12/d3d12_commands.c)
 * on a Direct3D 12 driver: many lists run one after another without the
 * thread waiting for the GPU, on allocators taken again once the GPU is past
 * them.
 *
 * - every run gives a value one higher than the last, and the next list is
 *   open at once;
 * - the allocators never number more than the ring has;
 * - what the lists drew is there at the end: a target each list cleared to
 *   its own colour holds the last one's.
 *
 * Windows only (built and run there, or under wine with a Direct3D 12).
 *
 * Usage: test_d3d12_commands.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include "../libretro_d3d12_device.h"
#include "../libretro_sw_frames.h"
#include "../../Emu/RSX/D3D12/d3d12_commands.h"
#include "test_common.h"

#define LISTS 1500

int main(void)
{
   struct rsx_d3d12_commands c;
   D3D12_CPU_DESCRIPTOR_HANDLE target;
   const void *data = NULL;
   unsigned width = 0, height = 0;
   size_t pitch = 0;
   UINT64 last = 0;
   int i;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_commands: no Direct3D 12 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(!rsx_d3d12_commands_make(&c, NULL, NULL));
   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   TEST_CHECK(lr_d3d12_device_readback_target(32, 32, &target) != NULL);

   for (i = 1; i <= LISTS && c.commands_list; i++)
   {
      FLOAT colour[4];
      UINT64 value;
      colour[0] = 0.0f;
      colour[1] = (FLOAT)((i >> 8) & 255) / 255.0f;
      colour[2] = (FLOAT)(i & 255) / 255.0f;
      colour[3] = 1.0f;
      ID3D12GraphicsCommandList_ClearRenderTargetView(c.commands_list, target, colour, 0, NULL);
      value = rsx_d3d12_commands_run(&c);
      TEST_CHECK(value == last + 1);
      last = value;
   }
   TEST_CHECK(c.commands_list != NULL);
   TEST_CHECK(c.commands_count >= 1 && c.commands_count <= RSX_D3D12_COMMANDS_ALLOCATORS);
   TEST_CHECK(c.commands_value == (UINT64)LISTS);

   /* what the last list drew, read back: blue first, and the list's number is in blue and green */
   lr_d3d12_device_readback_publish();
   TEST_CHECK(rsx_d3d12_commands_done(&c, last));
   TEST_CHECK(sw_frames_take(&data, &width, &height, &pitch));
   if (data)
   {
      const uint8_t *first = (const uint8_t*)data;
      TEST_CHECK(width == 32 && height == 32);
      TEST_CHECK(first[0] == (LISTS & 255) && first[1] == ((LISTS >> 8) & 255) && first[2] == 0);
   }

   printf("test_d3d12_commands: %d lists run on %u allocators, the thread waiting for the GPU %u times: %s\n",
         LISTS, (unsigned)c.commands_count, (unsigned)c.commands_waits, test_failures ? "FAIL" : "ok");
   rsx_d3d12_commands_wait(&c, c.commands_value);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   sw_frames_free();
   return test_failures ? 1 : 0;
}
