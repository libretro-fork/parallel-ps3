/* The Direct3D 12 renderer's descriptor tables (Emu/RSX/D3D12/d3d12_bind.c)
 * on a Direct3D 12 driver:
 *
 * - a table of samplers made of the same as one before is that one, whatever
 *   came between; of others, or of the same in another epoch, it is not; more
 *   sets than a page holds go on in another page, and are found there;
 * - the views' pages are all of one heap, made with the first, and come round
 *   again once the lists that read them have run, waited for when none has;
 * - with every page the open list's, there is none to be had.
 *
 * Usage: test_d3d12_bind */

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include "../../Emu/RSX/D3D12/d3d12_bind.h"
#include "../libretro_d3d12_device.h"
#include "test_common.h"

EXTERN_C const GUID IID_ID3D12DescriptorHeap;
typedef void (STDMETHODCALLTYPE *cpu_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

#define KINDS 200

static struct rsx_d3d12_bind tables;

int main(void)
{
   struct rsx_d3d12_commands c;
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   ID3D12DescriptorHeap *kinds = NULL;
   D3D12_CPU_DESCRIPTOR_HANDLE start, cpu, from[RSX_D3D12_BIND_PS_SAMPLERS];
   D3D12_GPU_DESCRIPTOR_HANDLE gpu, first, second, sets[KINDS];
   UINT step;
   uint32_t i, k, round, epoch, taken;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_bind: no Direct3D 12 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   TEST_CHECK(rsx_d3d12_bind_make(&tables, lr_d3d12_device()));

   memset(&desc, 0, sizeof(desc));
   desc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
   desc.NumDescriptors = KINDS;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(lr_d3d12_device(), &desc, &IID_ID3D12DescriptorHeap, (void**)&kinds)));
   if (!kinds)
      return 1;
   ((cpu_start_t)kinds->lpVtbl->GetCPUDescriptorHandleForHeapStart)(kinds, &start);
   step = ID3D12Device_GetDescriptorHandleIncrementSize(lr_d3d12_device(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
   for (i = 0; i < KINDS; i++)
   {
      D3D12_SAMPLER_DESC sampler;
      memset(&sampler, 0, sizeof(sampler));
      sampler.Filter   = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
      sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
      sampler.MaxLOD   = (float)i;
      cpu.ptr          = start.ptr + (SIZE_T)step * i;
      ID3D12Device_CreateSampler(lr_d3d12_device(), &sampler, cpu);
   }

#define SET(kind) do { for (k = 0; k < RSX_D3D12_BIND_PS_SAMPLERS; k++) \
      from[k].ptr = start.ptr + (SIZE_T)step * (k == 3 ? (kind) : 0); } while (0)

   /* Found again */
   SET(1);
   TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 0, &first));
   SET(2);
   TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 0, &second));
   TEST_CHECK(first.ptr != second.ptr);
   taken = tables.bind_samplers.ring_at;
   for (i = 0; i < 1000; i++)
   {
      SET(1 + (i & 1));
      TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 0, &gpu));
      TEST_CHECK(gpu.ptr == ((i & 1) ? second.ptr : first.ptr));
   }
   TEST_CHECK(tables.bind_samplers.ring_at == taken);
   SET(1);
   TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 10, 0, &gpu) && gpu.ptr != first.ptr);
   TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 1, &gpu) && gpu.ptr != first.ptr);
   TEST_CHECK(!rsx_d3d12_bind_sampler_set(&tables, &c, from, 0, 0, &gpu));
   TEST_CHECK(!rsx_d3d12_bind_sampler_set(&tables, &c, from, 17, 0, &gpu));

   /* More than a page has: another heap, and there each is found while the
    * page lasts */
   for (round = 0; round < 6; round++)
   {
      epoch = tables.bind_epoch;
      for (i = 0; i < KINDS; i++)
      {
         SET(i);
         TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 2, &sets[i]));
         if (i && tables.bind_epoch == epoch)
         {
            SET(i - 1);
            TEST_CHECK(rsx_d3d12_bind_sampler_set(&tables, &c, from, 16, 2, &gpu) && gpu.ptr == sets[i - 1].ptr);
         }
         epoch = tables.bind_epoch;
      }
      rsx_d3d12_commands_run(&c);
   }
   TEST_CHECK(tables.bind_epoch >= 6);

   /* The views: one heap for good */
   TEST_CHECK(tables.bind_views.ring_whole && tables.bind_views.ring_count > 1);
   for (i = 0; i < tables.bind_views.ring_count; i++)
      TEST_CHECK(tables.bind_views.ring_heaps[i] == tables.bind_views.ring_heaps[0]
            && tables.bind_views.ring_gpu[i].ptr == tables.bind_views.ring_gpu[0].ptr
               + (UINT64)tables.bind_views.ring_step * tables.bind_views.ring_size * i);
   for (i = 0; i < 100000; i++)
   {
      TEST_CHECK(rsx_d3d12_bind_views(&tables, &c, RSX_D3D12_BIND_PS_VIEWS, &cpu, &gpu));
      TEST_CHECK(gpu.ptr >= tables.bind_views.ring_gpu[0].ptr && gpu.ptr + (UINT64)tables.bind_views.ring_step * RSX_D3D12_BIND_PS_VIEWS
            <= tables.bind_views.ring_gpu[0].ptr + (UINT64)tables.bind_views.ring_step * tables.bind_views.ring_size * tables.bind_views.ring_count);
      if ((i & 255) == 255)
         rsx_d3d12_commands_run(&c);
   }

   /* All of it for a list that is still open */
   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));
   taken = tables.bind_views.ring_count * (tables.bind_views.ring_size / RSX_D3D12_BIND_PS_VIEWS);
   for (i = 0; i <= taken && rsx_d3d12_bind_views(&tables, &c, RSX_D3D12_BIND_PS_VIEWS, &cpu, &gpu); i++) { }
   TEST_CHECK(i <= taken && i + 2 * (tables.bind_views.ring_size / RSX_D3D12_BIND_PS_VIEWS) > taken);
   rsx_d3d12_commands_run(&c);
   TEST_CHECK(rsx_d3d12_bind_views(&tables, &c, RSX_D3D12_BIND_PS_VIEWS, &cpu, &gpu));

   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));
   printf("test_d3d12_bind: %u pages of samplers, %u of views in one heap, %u waits: %s\n",
         (unsigned)tables.bind_samplers.ring_count, (unsigned)tables.bind_views.ring_count, (unsigned)c.commands_waits, test_failures ? "FAIL" : "ok");
   ID3D12DescriptorHeap_Release(kinds);
   rsx_d3d12_bind_free(&tables);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   return test_failures ? 1 : 0;
}
