/* The Direct3D 12 renderer's draws on a Direct3D 12 driver, with its
 * programs' registers as the root signature has them (Emu/RSX/D3D12/
 * d3d12_bind.c), its pipelines (d3d12_pipeline.c), its heaps (d3d12_heap.c)
 * and its lists (d3d12_commands.c), and stages rslc compiles here to DXIL.
 *
 * Every draw has blocks of its own - constants for the vertex stage (b3)
 * and the fragment stage (b0), its parameters read by offset (t2), a byte
 * of a vertex stream (t0) and the index of them all (b1) - and reads a
 * texture through a sampler (t5, s5). It fills a small target with a colour
 * that is worked out from all of them, and the target is copied out. The
 * lists are run sixteen draws at a time and never waited for; at the end
 * every draw's colour is what its blocks say.
 *
 * Windows only (built and run there, or under wine with a Direct3D 12).
 *
 * Usage: test_d3d12_draw.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include <gfx/shaders/rslc.h>

#include "../libretro_d3d12_device.h"
#include "../../Emu/RSX/D3D12/d3d12_commands.h"
#include "../../Emu/RSX/D3D12/d3d12_heap.h"
#include "../../Emu/RSX/D3D12/d3d12_bind.h"
#include "../../Emu/RSX/D3D12/d3d12_pipeline.h"
#include "test_common.h"

#define DRAWS 3000
#define SIDE  4

static const char vs_source[] =
   "#version 450\n"
   "layout(std430, set=0, binding=3) uniform Contexts { vec4 tint[4]; };\n"
   "layout(push_constant) uniform push_block { uint draw; };\n"
   "struct draw_t { uint tint_index; uint texel_at; uint unused0; uint unused1; };\n"
   "layout(std430, set=0, binding=2) readonly buffer Draws { draw_t draws[]; };\n"
   "layout(set=0, binding=0) uniform usamplerBuffer stream;\n"
   "layout(location=5) out vec4 colour;\n"
   "void main()\n"
   "{\n"
   "   vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);\n"
   "   gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0);\n"
   "   uint texel = texelFetch(stream, int(draws[draw].texel_at)).x;\n"
   "   colour = tint[draws[draw].tint_index] + vec4(float(texel) / 255.0, 0.0, 0.0, 0.0);\n"
   "}\n";

static const char fs_source[] =
   "#version 450\n"
   "layout(std430, set=1, binding=0) uniform Fragment { vec4 scale; };\n"
   "layout(set=1, binding=5) uniform sampler2D tex;\n"
   "layout(location=5) in vec4 colour;\n"
   "layout(location=0) out vec4 o;\n"
   "layout(location=1) out vec4 o1;\n"
   "void main() { o = colour * scale * texture(tex, vec2(0.5)); o1 = o.bgra; }\n";

static bool compiled(const char *source, enum rslc_stage stage, struct rslc_result *result)
{
   struct rslc_opts opts;
   char err[256];
   memset(&opts, 0, sizeof(opts));
   memset(result, 0, sizeof(*result));
   err[0]                   = 0;
   opts.dst                 = RSLC_DST_DXIL;
   opts.version             = 50;
   opts.err                 = err;
   opts.err_cap             = sizeof(err);
   opts.dx_link_by_location = true;
   if (!rslc_compile(source, strlen(source), stage, &opts, result))
   {
      fprintf(stderr, "test_d3d12_draw: %s\n", err);
      return false;
   }
   return true;
}

static ID3D12Resource *resource_of(const D3D12_RESOURCE_DESC *desc, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES props;
   ID3D12Resource *made = NULL;
   memset(&props, 0, sizeof(props));
   props.Type = type;
   if (FAILED(ID3D12Device_CreateCommittedResource(lr_d3d12_device(), &props, D3D12_HEAP_FLAG_NONE, desc, state,
               NULL, &IID_ID3D12Resource, (void**)&made)))
      return NULL;
   return made;
}

/* The numbers a draw is made of */
static void draw_values(uint32_t i, float tints[16], float scale[4], uint32_t *tint_index, uint8_t *texel)
{
   uint32_t k;
   for (k = 0; k < 16; k++)
      tints[k] = (float)((i * 7 + k * 13) % 32) / 255.0f;
   for (k = 0; k < 4; k++)
      scale[k] = (float)(1 + (i + k) % 3);
   *tint_index = i % 4;
   *texel      = (uint8_t)((i * 5) % 64);
}

/* What the pipelines' worker is given that is not a pipeline */
static retro_atomic_int_t test_calls_made;
static retro_atomic_int_t test_calls_out_of_order;
static DWORD test_calls_thread;
static int test_call_args[100];

static void test_worker_call(void *arg)
{
   /* each once: its own number is taken away, and is not there twice */
   if (!arg || *(int*)arg < 0 || GetCurrentThreadId() == test_calls_thread)
      retro_atomic_store_release_int(&test_calls_out_of_order, 1);
   else
      *(int*)arg = -1 - *(int*)arg;
   retro_atomic_fetch_add_int(&test_calls_made, 1);
}

/* Two programs that a call makes when it is let, and a pipeline of them that
 * is asked for before that */
struct test_programs
{
   HANDLE test_let;
   const void *test_vs, *test_fs;
   size_t test_vs_size, test_fs_size;
   retro_atomic_int_t test_ready; /* as the call leaves them: 1 there, -1 never */
   int test_becomes;
};

static void test_programs_call(void *arg)
{
   struct test_programs *t = (struct test_programs*)arg;
   WaitForSingleObject(t->test_let, INFINITE);
   retro_atomic_store_release_int(&t->test_ready, t->test_becomes);
}

static int test_programs_get(void *vertex, void *fragment, struct rsx_d3d12_pipeline_job *job)
{
   struct test_programs *t = (struct test_programs*)vertex;
   const int ready = retro_atomic_load_acquire_int(&t->test_ready);
   if (vertex != fragment)
      return -1;
   if (ready == 1)
   {
      job->job_vertex        = t->test_vs;
      job->job_vertex_size   = t->test_vs_size;
      job->job_fragment      = t->test_fs;
      job->job_fragment_size = t->test_fs_size;
      job->job_names[0]      = 7001;
      job->job_names[1]      = 7002;
   }
   return ready;
}

int main(void)
{
   struct rsx_d3d12_commands c;
   struct rsx_d3d12_heap constants, parameters, stream;
   struct rsx_d3d12_bind bind;
   struct rsx_d3d12_pipelines pipelines;
   struct rsx_d3d12_pipeline_key key;
   struct rslc_result vs, fs;
   ID3D12PipelineState *pipeline;
   ID3D12Resource *target, *target1, *out, *texture, *upload;
   ID3D12DescriptorHeap *rtv_heap = NULL;
   D3D12_DESCRIPTOR_HEAP_DESC heap_desc;
   D3D12_CPU_DESCRIPTOR_HANDLE rtv, rtvs[2];
   D3D12_RESOURCE_DESC desc;
   D3D12_VIEWPORT viewport;
   D3D12_RECT scissor;
   D3D12_SAMPLER_DESC sampler;
   uint8_t *read = NULL, *texels = NULL;
   uint32_t i, wrong = 0, epoch_seen = 0;
   bool fresh_list = true;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_draw: no Direct3D 12 device here: skipped\n");
      return 0;
   }
   if (!compiled(vs_source, RSLC_STAGE_VERTEX, &vs) || !compiled(fs_source, RSLC_STAGE_FRAGMENT, &fs))
      return 1;

   TEST_CHECK(rsx_d3d12_commands_make(&c, lr_d3d12_device(), lr_d3d12_device_queue()));
   if (getenv("D3D12_RECORD"))
      TEST_CHECK(rsx_d3d12_commands_record_apart(&c));
   TEST_CHECK(rsx_d3d12_heap_make(&constants, lr_d3d12_device(), D3D12_HEAP_TYPE_UPLOAD, 65536, 1));
   TEST_CHECK(rsx_d3d12_heap_make(&parameters, lr_d3d12_device(), D3D12_HEAP_TYPE_UPLOAD, 16384, 1));
   TEST_CHECK(rsx_d3d12_heap_make(&stream, lr_d3d12_device(), D3D12_HEAP_TYPE_UPLOAD, 4096, 1));
   TEST_CHECK(rsx_d3d12_bind_make(&bind, lr_d3d12_device()));
   TEST_CHECK(rsx_d3d12_pipelines_make(&pipelines, lr_d3d12_device(), bind.bind_root));
   if (test_failures)
      return 1;

   /* The pipeline: nothing culled or tested */
   memset(&key, 0, sizeof(key));
   key.pipeline_vertex                = 1;
   key.pipeline_fragment              = 2;
   /* two targets, as a fragment program with two outputs draws to: the
    * second gets the first's colour with red and blue the other way
    * about, and its green is not written */
   key.pipeline_blend.blend_targets   = 2;
   key.pipeline_blend.blend_write[0]  = 15;
   key.pipeline_blend.blend_write[1]  = 13;
   key.pipeline_formats[1]            = DXGI_FORMAT_R8G8B8A8_UNORM;
   key.pipeline_raster.raster_depth_clip = 1;
   key.pipeline_formats[0]            = DXGI_FORMAT_R8G8B8A8_UNORM;
   key.pipeline_topology              = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   pipeline = rsx_d3d12_pipeline(&pipelines, &key, vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
   TEST_CHECK(pipeline != NULL);
   /* the same key is the same pipeline, and no second one is made */
   TEST_CHECK(rsx_d3d12_pipeline(&pipelines, &key, vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) == pipeline);
   TEST_CHECK(pipelines.pipelines_used == 1);
   if (!pipeline)
   {
      printf("test_d3d12_draw: Direct3D 12 does not take the stages: FAIL\n");
      return 1;
   }

   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = SIDE;
   desc.Height           = SIDE;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
   target = resource_of(&desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET);
   target1 = resource_of(&desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET);
   /* the texture every draw reads: one texel, half of everything but alpha */
   desc.Width  = 1;
   desc.Height = 1;
   desc.Flags  = D3D12_RESOURCE_FLAG_NONE;
   texture = resource_of(&desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = (UINT64)(DRAWS + 1) * 1024;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   out = resource_of(&desc, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
   desc.Width = 256;
   upload = resource_of(&desc, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
   memset(&heap_desc, 0, sizeof(heap_desc));
   heap_desc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
   heap_desc.NumDescriptors = 2;
   TEST_CHECK(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(lr_d3d12_device(), &heap_desc, &IID_ID3D12DescriptorHeap, (void**)&rtv_heap)));
   TEST_CHECK(target && target1 && texture && out && upload && rtv_heap);
   if (test_failures)
      return 1;
   ((void (STDMETHODCALLTYPE*)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*))rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart)(rtv_heap, &rtv);
   ID3D12Device_CreateRenderTargetView(lr_d3d12_device(), target, NULL, rtv);
   rtvs[0]     = rtv;
   rtvs[1].ptr = rtv.ptr + ID3D12Device_GetDescriptorHandleIncrementSize(lr_d3d12_device(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
   ID3D12Device_CreateRenderTargetView(lr_d3d12_device(), target1, NULL, rtvs[1]);

   TEST_CHECK(SUCCEEDED(ID3D12Resource_Map(upload, 0, NULL, (void**)&texels)) && texels);
   if (texels)
   {
      D3D12_TEXTURE_COPY_LOCATION dst, src;
      texels[0] = texels[1] = texels[2] = 128;
      texels[3] = 255;
      memset(&dst, 0, sizeof(dst));
      memset(&src, 0, sizeof(src));
      dst.pResource = texture;
      dst.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      src.pResource = upload;
      src.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      src.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
      src.PlacedFootprint.Footprint.Width    = 1;
      src.PlacedFootprint.Footprint.Height   = 1;
      src.PlacedFootprint.Footprint.Depth    = 1;
      src.PlacedFootprint.Footprint.RowPitch = 256;
      ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, NULL);
      rsx_d3d12_commands_transition(&c, texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      rsx_d3d12_commands_run(&c);
   }

   memset(&viewport, 0, sizeof(viewport));
   viewport.Width    = (FLOAT)SIDE;
   viewport.Height   = (FLOAT)SIDE;
   viewport.MaxDepth = 1.0f;
   scissor.left   = scissor.top = 0;
   scissor.right  = scissor.bottom = SIDE;
   memset(&sampler, 0, sizeof(sampler));
   sampler.Filter         = D3D12_FILTER_MIN_MAG_MIP_POINT;
   sampler.AddressU       = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
   sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
   sampler.MaxLOD         = 1000.0f;

   for (i = 0; i < DRAWS && c.commands_list; i++)
   {
      ID3D12GraphicsCommandList *list = c.commands_list;
      D3D12_SHADER_RESOURCE_VIEW_DESC view;
      D3D12_CPU_DESCRIPTOR_HANDLE cpu, at;
      D3D12_GPU_DESCRIPTOR_HANDLE vs_views, ps_views, ps_samplers;
      D3D12_TEXTURE_COPY_LOCATION dst, src;
      float tints[16], scale[4];
      uint32_t tint_index, tint_at = 0, scale_at = 0, draw_at = 0, texel_at = 0;
      uint32_t draw_words[RSX_D3D12_BIND_DRAW_WORDS];
      uint32_t *parameter;
      uint8_t texel, *byte;
      void *block;

      if (fresh_list)
      {
         rsx_d3d12_bind_begin(&bind, list);
         ID3D12GraphicsCommandList_SetPipelineState(list, pipeline);
         ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
         ID3D12GraphicsCommandList_RSSetViewports(list, 1, &viewport);
         ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &scissor);
         ID3D12GraphicsCommandList_OMSetRenderTargets(list, 2, rtvs, FALSE, NULL);
         fresh_list = false;
      }

      draw_values(i, tints, scale, &tint_index, &texel);

      /* the draw's blocks */
      block = rsx_d3d12_heap_alloc(&constants, &c, 256, RSX_D3D12_HEAP_CONSTANTS_ALIGN, &tint_at);
      TEST_CHECK(block != NULL);
      if (!block)
         break;
      memcpy(block, tints, sizeof(tints));
      ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, RSX_D3D12_ROOT_VS_CONSTANTS + 3,
            rsx_d3d12_heap_address(&constants, tint_at));
      block = rsx_d3d12_heap_alloc(&constants, &c, 256, RSX_D3D12_HEAP_CONSTANTS_ALIGN, &scale_at);
      TEST_CHECK(block != NULL);
      if (!block)
         break;
      memcpy(block, scale, sizeof(scale));
      ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, RSX_D3D12_ROOT_PS_CONSTANTS + 0,
            rsx_d3d12_heap_address(&constants, scale_at));
      /* its parameters are the third of a run of them: the index says which */
      parameter = (uint32_t*)rsx_d3d12_heap_alloc(&parameters, &c, 48, 4, &draw_at);
      byte      = (uint8_t*)rsx_d3d12_heap_alloc(&stream, &c, 16, 1, &texel_at);
      TEST_CHECK(parameter && byte);
      if (!parameter || !byte)
         break;
      memset(parameter, 0xEE, 48);
      parameter[8] = tint_index;
      parameter[9] = 5;           /* which byte of the stream's block */
      memset(byte, 0xEE, 16);
      byte[5]  = texel;
      /* the push block's words go in the list */
      draw_words[0] = 2;
      draw_words[1] = draw_words[2] = draw_words[3] = 0;
      ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(list, RSX_D3D12_ROOT_VS_DRAW,
            RSX_D3D12_BIND_DRAW_WORDS, draw_words, 0);

      /* the tables: the stream's bytes at t0 and the parameters' words at
       * t2, each view starting where the block does; the texture at t5 and
       * its sampler at s5 */
      do
      {
      epoch_seen = bind.bind_epoch;
      TEST_CHECK(rsx_d3d12_bind_views(&bind, &c, RSX_D3D12_BIND_VS_VIEWS, &cpu, &vs_views));
      memset(&view, 0, sizeof(view));
      view.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
      view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      view.Format                  = DXGI_FORMAT_R8_UINT;
      view.Buffer.FirstElement     = texel_at;
      view.Buffer.NumElements      = 16;
      ID3D12Device_CreateShaderResourceView(lr_d3d12_device(), rsx_d3d12_heap_page(&stream), &view, cpu);
      view.Format              = DXGI_FORMAT_R32_TYPELESS;
      view.Buffer.FirstElement = draw_at / 4;
      view.Buffer.NumElements  = 12;
      view.Buffer.Flags        = D3D12_BUFFER_SRV_FLAG_RAW;
      at.ptr = cpu.ptr + (SIZE_T)bind.bind_views.ring_step * 2;
      ID3D12Device_CreateShaderResourceView(lr_d3d12_device(), rsx_d3d12_heap_page(&parameters), &view, at);

      TEST_CHECK(rsx_d3d12_bind_views(&bind, &c, RSX_D3D12_BIND_PS_VIEWS, &cpu, &ps_views));
      at.ptr = cpu.ptr + (SIZE_T)bind.bind_views.ring_step * 5;
      ID3D12Device_CreateShaderResourceView(lr_d3d12_device(), texture, NULL, at);
      TEST_CHECK(rsx_d3d12_bind_samplers(&bind, &c, RSX_D3D12_BIND_PS_SAMPLERS, &cpu, &ps_samplers));
      at.ptr = cpu.ptr + (SIZE_T)bind.bind_samplers.ring_step * 5;
      ID3D12Device_CreateSampler(lr_d3d12_device(), &sampler, at);
      /* a table went on in another page while these were made: the ones
       * made before it are in a heap the list no longer has, and all of
       * them are made again */
      } while (bind.bind_epoch != epoch_seen);
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, RSX_D3D12_ROOT_VS_VIEWS, vs_views);
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, RSX_D3D12_ROOT_PS_VIEWS, ps_views);
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, RSX_D3D12_ROOT_PS_SAMPLERS, ps_samplers);

      ID3D12GraphicsCommandList_DrawInstanced(list, 3, 1, 0, 0);

      /* what it drew, out to where it is read at the end */
      memset(&dst, 0, sizeof(dst));
      memset(&src, 0, sizeof(src));
      src.pResource = target;
      src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = out;
      dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Offset             = (UINT64)i * 1024;
      dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
      dst.PlacedFootprint.Footprint.Width    = SIDE;
      dst.PlacedFootprint.Footprint.Height   = SIDE;
      dst.PlacedFootprint.Footprint.Depth    = 1;
      dst.PlacedFootprint.Footprint.RowPitch = 256;
      rsx_d3d12_commands_transition(&c, target, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
      ID3D12GraphicsCommandList_CopyTextureRegion(list, &dst, 0, 0, 0, &src, NULL);
      rsx_d3d12_commands_transition(&c, target, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);

      if ((i % 16) == 15)
      {
         rsx_d3d12_commands_run(&c);
         fresh_list = true;
      }
   }
   /* the second target as the last draw left it, after all the first's copies */
   if (c.commands_list)
   {
      D3D12_TEXTURE_COPY_LOCATION dst, src;
      memset(&dst, 0, sizeof(dst));
      memset(&src, 0, sizeof(src));
      src.pResource = target1;
      src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = out;
      dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Offset             = (UINT64)DRAWS * 1024;
      dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
      dst.PlacedFootprint.Footprint.Width    = SIDE;
      dst.PlacedFootprint.Footprint.Height   = SIDE;
      dst.PlacedFootprint.Footprint.Depth    = 1;
      dst.PlacedFootprint.Footprint.RowPitch = 256;
      rsx_d3d12_commands_transition(&c, target1, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
      ID3D12GraphicsCommandList_CopyTextureRegion(c.commands_list, &dst, 0, 0, 0, &src, NULL);
   }
   rsx_d3d12_commands_wait(&c, rsx_d3d12_commands_run(&c));

   TEST_CHECK(SUCCEEDED(ID3D12Resource_Map(out, 0, NULL, (void**)&read)) && read);
   if (read)
   {
      /* the last draw's colour in the first target, and in the second:
       * red and blue changed about, green as it was made (never written) */
      const uint8_t *one = read + (size_t)(DRAWS - 1) * 1024;
      const uint8_t *two = read + (size_t)DRAWS * 1024;
      TEST_CHECK(two[0] == one[2] && two[2] == one[0] && two[3] == one[3] && two[1] == 0);
      if (!(two[0] == one[2] && two[2] == one[0] && two[3] == one[3] && two[1] == 0))
         printf("test_d3d12_draw: the second target has %u %u %u %u, the first %u %u %u %u\n",
               two[0], two[1], two[2], two[3], one[0], one[1], one[2], one[3]);
   }
   if (read)
   {
      for (i = 0; i < DRAWS; i++)
      {
         float tints[16], scale[4];
         uint32_t tint_index, k;
         uint8_t texel;
         int bad = 0;
         draw_values(i, tints, scale, &tint_index, &texel);
         for (k = 0; k < 4; k++)
         {
            /* (tint + the stream's byte in red) * scale * the texture's half (alpha whole) */
            float v = (tints[tint_index * 4 + k] + (k == 0 ? (float)texel / 255.0f : 0.0f)) * scale[k]
               * (k == 3 ? 1.0f : 128.0f / 255.0f);
            int want = (int)(v * 255.0f + 0.5f);
            int first = read[(size_t)i * 1024 + k];
            int last  = read[(size_t)i * 1024 + 3 * 256 + 3 * 4 + k];
            if (want > 255)
               want = 255;
            if (first < want - 1 || first > want + 1 || last != first)
               bad = 1;
         }
         if (bad && !wrong)
            printf("test_d3d12_draw: draw %u: %u %u %u %u read\n", (unsigned)i, read[(size_t)i * 1024],
                  read[(size_t)i * 1024 + 1], read[(size_t)i * 1024 + 2], read[(size_t)i * 1024 + 3]);
         wrong += bad;
      }
      TEST_CHECK(wrong == 0);
   }
   TEST_CHECK(bind.bind_epoch > 0);
   TEST_CHECK(constants.heap_epoch > 0);

   printf("test_d3d12_draw: %d draws, each with its own blocks and tables: %u drew wrong; the tables went on in another page %u times, the constants %u: %s\n",
         DRAWS, (unsigned)wrong, (unsigned)bind.bind_epoch, (unsigned)constants.heap_epoch, test_failures ? "FAIL" : "ok");

   ID3D12DescriptorHeap_Release(rtv_heap);
   ID3D12Resource_Release(upload);
   ID3D12Resource_Release(out);
   ID3D12Resource_Release(texture);
   ID3D12Resource_Release(target);
   ID3D12Resource_Release(target1);
   /* Pipelines made by the worker: asked for, each is none at first and
    * the same one from when it is there; one Direct3D does not make is
    * counted once and not asked for again; more asked for at once than
    * the worker holds are made where they are asked; and the worker goes
    * with jobs still given. */
   {
      struct rsx_d3d12_pipeline_key keys[420];
      ID3D12PipelineState *got[420];
      unsigned i, there = 0, waited = 0, at_once = 0;
      uint32_t used = pipelines.pipelines_used, refused = pipelines.pipelines_refused;
      static const uint8_t rubbish[64] = { 1, 2, 3 };

      /* no worker yet: the caller is told to do it */
      TEST_CHECK(!rsx_d3d12_pipelines_call(&pipelines, test_worker_call, NULL));
      TEST_CHECK(rsx_d3d12_pipelines_worker_start(&pipelines, 4));
      for (i = 0; i < 420; i++)
      {
         keys[i] = key;
         keys[i].pipeline_raster.raster_depth_bias = (int32_t)(i + 1);
         got[i] = NULL;
      }

      for (i = 0; i < 40; i++)
         TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) == NULL);
      TEST_CHECK(pipelines.pipelines_used == used + 40);
      while (there < 40 && waited < 20000)
      {
         there = 0;
         for (i = 0; i < 40; i++)
         {
            ID3D12PipelineState *now = rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
            if (got[i])
               TEST_CHECK(now == got[i]);
            got[i] = now;
            there += now != NULL;
         }
         if (there < 40)
         {
            Sleep(1);
            waited++;
         }
      }
      TEST_CHECK(there == 40);
      TEST_CHECK(pipelines.pipelines_used == used + 40);
      /* the one that draws with it: the same, asked either way */
      TEST_CHECK(rsx_d3d12_pipeline(&pipelines, &keys[7], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) == got[7]);

      /* not made */
      TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &keys[40], rubbish, sizeof(rubbish), rubbish, sizeof(rubbish)) == NULL);
      for (waited = 0; waited < 20000 && pipelines.pipelines_refused == refused; waited++)
      {
         Sleep(1);
         TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &keys[40], rubbish, sizeof(rubbish), rubbish, sizeof(rubbish)) == NULL);
      }
      TEST_CHECK(pipelines.pipelines_refused == refused + 1);
      TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &keys[40], rubbish, sizeof(rubbish), rubbish, sizeof(rubbish)) == NULL);
      TEST_CHECK(rsx_d3d12_pipeline(&pipelines, &keys[40], rubbish, sizeof(rubbish), rubbish, sizeof(rubbish)) == NULL);
      TEST_CHECK(pipelines.pipelines_refused == refused + 1);

      /* 360 at once, to a worker that holds 256 */
      for (i = 41; i < 401; i++)
         at_once += rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) != NULL;
      for (there = 0, waited = 0; there < 360 && waited < 60000; waited++)
      {
         there = 0;
         for (i = 41; i < 401; i++)
            there += rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) != NULL;
         if (there < 360)
            Sleep(1);
      }
      TEST_CHECK(there == 360);
      TEST_CHECK(pipelines.pipelines_used == used + 401);

      /* Something else given to them between pipelines: each done once,
       * on one of their threads */
      {
         unsigned asked = 0;
         retro_atomic_store_release_int(&test_calls_made, 0);
         retro_atomic_store_release_int(&test_calls_out_of_order, 0);
         test_calls_thread = GetCurrentThreadId();
         for (i = 0; i < 100; i++)
         {
            test_call_args[i] = (int)i;
            if (rsx_d3d12_pipelines_call(&pipelines, test_worker_call, &test_call_args[i]))
               asked++;
            rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
         }
         TEST_CHECK(asked == 100);
         for (waited = 0; (unsigned)retro_atomic_load_acquire_int(&test_calls_made) < asked && waited < 60000; waited++)
            Sleep(1);
         TEST_CHECK((unsigned)retro_atomic_load_acquire_int(&test_calls_made) == asked);
         TEST_CHECK(retro_atomic_load_acquire_int(&test_calls_out_of_order) == 0);
         for (i = 0; i < 100; i++)
            TEST_CHECK(test_call_args[i] == -1 - (int)i);
         TEST_CHECK(pipelines.pipelines_workers == 4);
         TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &keys[5], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) == got[5]);
         TEST_CHECK(pipelines.pipelines_used == used + 401);
         printf("test_d3d12_draw: 4 workers made %u calls between pipelines: %s\n", asked, test_failures ? "FAIL" : "ok");
      }

      /* Some that go first, more than there is room for there, after others:
       * calls and pipelines, each once. None is given ahead of its programs
       * then. */
      {
         struct rsx_d3d12_pipeline_key first = key;
         for (i = 0; i < 100; i++)
         {
            test_call_args[i] = (int)i;
            pipelines.pipelines_first = i >= 20;
            first.pipeline_raster.raster_depth_bias = 3000000 + (int32_t)i;
            TEST_CHECK(rsx_d3d12_pipelines_call(&pipelines, test_worker_call, &test_call_args[i]));
            rsx_d3d12_pipeline_async(&pipelines, &first, vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
         }
         first.pipeline_raster.raster_depth_bias = 4000000;
         TEST_CHECK(!rsx_d3d12_pipeline_early(&pipelines, &first, test_programs_get, NULL, NULL));
         pipelines.pipelines_first = false;
         /* (by the workers alone: the calls are not for this thread) */
         for (waited = 0; waited < 20000 && rsx_d3d12_pipelines_busy(&pipelines); waited++)
         {
            Sleep(1);
            rsx_d3d12_pipeline_early_pending(&pipelines, &first);
         }
         TEST_CHECK(!rsx_d3d12_pipelines_busy(&pipelines));
         TEST_CHECK(retro_atomic_load_acquire_int(&test_calls_out_of_order) == 0);
         for (i = 0; i < 100; i++)
         {
            first.pipeline_raster.raster_depth_bias = 3000000 + (int32_t)i;
            TEST_CHECK(test_call_args[i] == -1 - (int)i && rsx_d3d12_pipeline_there(&pipelines, &first));
         }
         printf("test_d3d12_draw: calls and pipelines that go first: %s\n", test_failures ? "FAIL" : "ok");
      }

      /* What a run of a game starts with: many given, and all there when it
       * goes on - more than are held at once, one that Direct3D does not
       * make, with one worker and with four, three times over with the
       * workers ended and started between */
      {
         struct rsx_d3d12_pipeline_key early = key;
         unsigned round, missing = 0;
         for (round = 0; round < 3; round++)
         {
            const uint32_t had = pipelines.pipelines_used;
            rsx_d3d12_pipelines_finish(&pipelines);
            rsx_d3d12_pipelines_worker_stop(&pipelines);
            TEST_CHECK(pipelines.pipelines_workers == 0 && !pipelines.pipelines_jobs);
            /* with none there is nothing to wait for */
            rsx_d3d12_pipelines_finish(&pipelines);
            TEST_CHECK(rsx_d3d12_pipelines_worker_start(&pipelines, round == 1 ? 1 : 4));
            refused = pipelines.pipelines_refused;
            for (i = 0; i < 500; i++)
            {
               early.pipeline_raster.raster_depth_bias = -(int32_t)(1 + round * 1000 + i);
               if (i == 77)
                  rsx_d3d12_pipeline_async(&pipelines, &early, rubbish, sizeof(rubbish), rubbish, sizeof(rubbish));
               else
                  rsx_d3d12_pipeline_async(&pipelines, &early, vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
            }
            rsx_d3d12_pipelines_finish(&pipelines);
            TEST_CHECK(pipelines.pipelines_refused == refused + 1);
            TEST_CHECK(pipelines.pipelines_used == had + 500);
            for (i = 0; i < 500; i++)
            {
               early.pipeline_raster.raster_depth_bias = -(int32_t)(1 + round * 1000 + i);
               if (!rsx_d3d12_pipeline(&pipelines, &early, NULL, 0, NULL, 0) != (i == 77))
                  missing++;
            }
            TEST_CHECK(pipelines.pipelines_used == had + 500);
         }
         TEST_CHECK(missing == 0);
         printf("test_d3d12_draw: 3 times 500 pipelines given and waited for, %u not there: %s\n", missing, test_failures ? "FAIL" : "ok");
      }

      /* Asked for before its programs are there: made when they are, with
       * nothing more asked. What is given after is drawn with meanwhile */
      {
         static struct test_programs t[2];
         struct rsx_d3d12_pipeline_key early = key;
         struct rsx_d3d12_pipeline_key never = key;
         struct rsx_d3d12_pipeline_key other = key;
         const uint32_t had = pipelines.pipelines_used;
         early.pipeline_raster.raster_depth_bias = 100001;
         never.pipeline_raster.raster_depth_bias = 100002;
         refused = pipelines.pipelines_refused;
         for (i = 0; i < 2; i++)
         {
            t[i].test_let     = CreateEventA(NULL, TRUE, FALSE, NULL);
            t[i].test_vs      = vs.spirv;
            t[i].test_vs_size = vs.spirv_len * 4;
            t[i].test_fs      = fs.spirv;
            t[i].test_fs_size = fs.spirv_len * 4;
            t[i].test_becomes = i ? -1 : 1;
            retro_atomic_store_release_int(&t[i].test_ready, 0);
            TEST_CHECK(rsx_d3d12_pipelines_call(&pipelines, test_programs_call, &t[i]));
         }
         TEST_CHECK(rsx_d3d12_pipeline_early(&pipelines, &early, test_programs_get, &t[0], &t[0]));
         TEST_CHECK(!rsx_d3d12_pipeline_early(&pipelines, &early, test_programs_get, &t[0], &t[0]));
         TEST_CHECK(pipelines.pipelines_used == had + 1);
         for (there = 0, waited = 0; there < 100 && waited < 60000; waited++)
         {
            there = 0;
            for (i = 0; i < 100; i++)
            {
               other.pipeline_raster.raster_depth_bias = 200000 + (int32_t)i;
               there += rsx_d3d12_pipeline_async(&pipelines, &other, vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4) != NULL;
            }
            if (there < 100)
               Sleep(1);
         }
         TEST_CHECK(there == 100);
         TEST_CHECK(!retro_atomic_load_acquire_int(&t[0].test_ready));
         TEST_CHECK(!rsx_d3d12_pipeline_async(&pipelines, &early, NULL, 0, NULL, 0));
         TEST_CHECK(rsx_d3d12_pipeline_early_pending(&pipelines, &early));
         TEST_CHECK(!rsx_d3d12_pipeline_early_pending(&pipelines, &never) && !rsx_d3d12_pipeline_there(&pipelines, &early));
         TEST_CHECK(rsx_d3d12_pipeline_early(&pipelines, &never, test_programs_get, &t[1], &t[1]));
         SetEvent(t[0].test_let);
         SetEvent(t[1].test_let);
         rsx_d3d12_pipelines_finish(&pipelines);
         TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &early, NULL, 0, NULL, 0) != NULL);
         TEST_CHECK(!rsx_d3d12_pipeline_async(&pipelines, &never, NULL, 0, NULL, 0));
         TEST_CHECK(pipelines.pipelines_refused == refused + 1);
         TEST_CHECK(!rsx_d3d12_pipeline_early_pending(&pipelines, &early) && !pipelines.pipelines_early);
         /* the same one by the names its programs have now, not made again */
         other = early;
         other.pipeline_vertex   = 7001;
         other.pipeline_fragment = 7002;
         TEST_CHECK(rsx_d3d12_pipeline_there(&pipelines, &other));
         TEST_CHECK(rsx_d3d12_pipeline_async(&pipelines, &other, NULL, 0, NULL, 0) == rsx_d3d12_pipeline_async(&pipelines, &early, NULL, 0, NULL, 0));
         TEST_CHECK(pipelines.pipelines_used == had + 103);
         for (i = 0; i < 2; i++)
            CloseHandle(t[i].test_let);
         printf("test_d3d12_draw: a pipeline before its programs, and 100 past a call that took long: %s\n", test_failures ? "FAIL" : "ok");
      }

      /* and some it is left with */
      for (i = 401; i < 420; i++)
         rsx_d3d12_pipeline_async(&pipelines, &keys[i], vs.spirv, vs.spirv_len * 4, fs.spirv, fs.spirv_len * 4);
      printf("test_d3d12_draw: the workers made 40 pipelines, then 360 asked for at once (%u of them made where they were asked): %s\n",
            at_once, test_failures ? "FAIL" : "ok");
   }

   rsx_d3d12_pipelines_free(&pipelines);
   rsx_d3d12_bind_free(&bind);
   rsx_d3d12_heap_free(&stream);
   rsx_d3d12_heap_free(&parameters);
   rsx_d3d12_heap_free(&constants);
   rsx_d3d12_commands_free(&c);
   lr_d3d12_device_close();
   return test_failures ? 1 : 0;
}
