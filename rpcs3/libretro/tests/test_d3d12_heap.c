/* The Direct3D 12 renderer's heaps (Emu/RSX/D3D12/d3d12_heap.c) on a
 * Direct3D 12 driver: blocks written one after another and read by the GPU
 * later, from lists run without waiting for it.
 *
 * Every block is filled with its own number and a list copies its first
 * words out of the page into a buffer; the lists are run a few blocks at a
 * time and never waited for. At the end the buffer has every block's
 * number: no page was written again while a list that reads it had yet to
 * run.
 *
 * - a block starts where it was asked to (a multiple of its alignment) and
 *   fits its page; one larger than a page is refused;
 * - the heap goes on in other pages (its epoch says so) and makes no more
 *   pages than it may.
 *
 * Windows only (built and run there, or under wine with a Direct3D 12).
 *
 * Usage: test_d3d12_heap.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include "../libretro_d3d12_device.h"
#include "../../Emu/RSX/D3D12/d3d12_commands.h"
#include "../../Emu/RSX/D3D12/d3d12_heap.h"
#include "test_common.h"

#define BLOCKS 3000
#define PAGE   65536u

static int heap_run(bool fast)
{
   D3D12_HEAP_TYPE type;
   struct rsx_d3d12_commands c;
   struct rsx_d3d12_heap heap;
   D3D12_HEAP_PROPERTIES props;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *out = NULL;
   uint32_t *read = NULL;
   uint32_t offset = 0, i, wrong = 0;

   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_heap: no Direct3D 12 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   type = rsx_d3d12_heap_type(lr_d3d12_device(), fast);
   TEST_CHECK(fast || type == D3D12_HEAP_TYPE_UPLOAD);
   TEST_CHECK(!rsx_d3d12_heap_make(&heap, lr_d3d12_device(), type, 1000, 1));
   TEST_CHECK(rsx_d3d12_heap_make(&heap, lr_d3d12_device(), type, PAGE, 1));
   TEST_CHECK(heap.heap_count == 1);
   TEST_CHECK(!rsx_d3d12_heap_alloc(&heap, &c, PAGE + 256, 256, &offset));

   memset(&props, 0, sizeof(props));
   props.Type = D3D12_HEAP_TYPE_READBACK;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = BLOCKS * 8;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommittedResource(lr_d3d12_device(), &props, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&out)));
   if (!out)
      return 1;

   for (i = 0; i < BLOCKS && c.commands_list; i++)
   {
      /* sizes and alignments that change, a constant buffer's among them */
      uint32_t size  = 1024 + (i % 7) * 512;
      uint32_t align = (i % 3) == 0 ? RSX_D3D12_HEAP_CONSTANTS_ALIGN : (i % 3) == 1 ? 16 : 4;
      uint32_t k, *block = (uint32_t*)rsx_d3d12_heap_alloc(&heap, &c, size, align, &offset);

      TEST_CHECK(block != NULL);
      if (!block)
         break;
      TEST_CHECK(!(offset & (align - 1)) && offset + size <= PAGE);
      TEST_CHECK(rsx_d3d12_heap_address(&heap, offset) == ID3D12Resource_GetGPUVirtualAddress(rsx_d3d12_heap_page(&heap)) + offset);
      for (k = 0; k < size / 4; k++)
         block[k] = i * 2654435761u + k;
      ID3D12GraphicsCommandList_CopyBufferRegion(c.commands_list, out, (UINT64)i * 8, rsx_d3d12_heap_page(&heap), offset, 8);
      if ((i % 5) == 4)
         rsx_d3d12_commands_run(&c);
   }
   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));

   TEST_CHECK(heap.heap_epoch > 10);
   TEST_CHECK(heap.heap_count > 1 && heap.heap_count <= RSX_D3D12_HEAP_PAGES);
   TEST_CHECK(SUCCEEDED(ID3D12Resource_Map(out, 0, NULL, (void**)&read)) && read);
   if (read)
   {
      for (i = 0; i < BLOCKS; i++)
         wrong += read[i * 2] != i * 2654435761u || read[i * 2 + 1] != i * 2654435761u + 1;
      TEST_CHECK(wrong == 0);
   }

   printf("test_d3d12_heap: memory of type %d: %d blocks through %u pages, started over %u times, %u read wrong by the GPU: %s\n",
         (int)type, BLOCKS, (unsigned)heap.heap_count, (unsigned)heap.heap_epoch, (unsigned)wrong, test_failures ? "FAIL" : "ok");
   ID3D12Resource_Release(out);
   rsx_d3d12_heap_free(&heap);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   return test_failures ? 1 : 0;
}

int main(void)
{
   int failed;
   setvbuf(stdout, NULL, _IONBF, 0);
   failed  = heap_run(false);
   failed |= heap_run(true);
   return failed;
}
