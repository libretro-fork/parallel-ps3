/* The Direct3D 11 renderer's heaps (Emu/RSX/D3D11/d3d11_heap.c) on a Direct3D
 * 11 driver: thousands of draws, each bringing its own constants (in two
 * stages, by window), its own parameters (a raw buffer) and its own bytes (a
 * texel buffer), written one after another into heaps small enough to be
 * started over hundreds of times.
 *
 * The stages are compiled here from GLSL to Direct3D bytecode by
 * libretro-common's rslc, declared as the renderer's are (a uniform block
 * that is an array of unstated length, push constants, a readonly storage
 * block, a usamplerBuffer). Each draw covers the target with a colour only
 * its own blocks give; now and then the target is read back:
 *
 * - every draw read back has the colour of its own blocks: no draw reads
 *   another's, across however many times the heaps were started over;
 * - the same with the heaps as a device has them that cannot write a buffer
 *   on without waiting, or bind a window (every draw starts them over).
 *
 * Windows only (built and run there, or under wine):
 *   test_d3d11_heap.exe */

#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d3d11_1.h>

#include <gfx/shaders/rslc.h>

#include "../../Emu/RSX/D3D11/d3d11_heap.h"
#include "test_common.h"

#define DRAWS 6000
#define SIDE  4

static const char vs_source[] =
   "#version 450\n"
   "#extension GL_EXT_uniform_buffer_unsized_array : require\n"
   "layout(std430, set=0, binding=3) uniform Contexts { vec4 tint[]; };\n"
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
   "layout(location=5) in vec4 colour;\n"
   "layout(location=0) out vec4 o;\n"
   "void main() { o = colour * scale; }\n";

static ID3D11Device        *s_device;
static ID3D11DeviceContext *s_context;

static bool compiled(const char *source, enum rslc_stage stage, struct rslc_result *result)
{
   struct rslc_opts opts;
   char err[256];
   memset(&opts, 0, sizeof(opts));
   memset(result, 0, sizeof(*result));
   err[0]                   = 0;
   opts.dst                 = RSLC_DST_DXBC;
   opts.version             = 50;
   opts.err                 = err;
   opts.err_cap             = sizeof(err);
   opts.dx_link_by_location = true;
   if (!rslc_compile(source, strlen(source), stage, &opts, result))
   {
      fprintf(stderr, "test_d3d11_heap: %s\n", err);
      return false;
   }
   return true;
}

/* The draws, with the heaps as caps has them; how many were read back right */
static int run(const struct rsx_d3d11_heap_caps *caps, ID3D11VertexShader *vertex, ID3D11PixelShader *pixel,
      unsigned *started_over)
{
   struct rsx_d3d11_heap tints, pushes, draws, texels, scales;
   D3D11_TEXTURE2D_DESC desc;
   D3D11_VIEWPORT viewport;
   D3D11_RASTERIZER_DESC raster_desc;
   ID3D11Texture2D *target = NULL, *staging = NULL;
   ID3D11RenderTargetView *rtv = NULL;
   ID3D11RasterizerState *raster = NULL;
   ID3D11ShaderResourceView *views[3];
   int i, right = 0;

   TEST_CHECK(rsx_d3d11_heap_make(&tints, s_device, caps, RSX_D3D11_HEAP_CONSTANTS, 4096));
   TEST_CHECK(rsx_d3d11_heap_make(&pushes, s_device, caps, RSX_D3D11_HEAP_CONSTANTS, 65536));
   TEST_CHECK(rsx_d3d11_heap_make(&scales, s_device, caps, RSX_D3D11_HEAP_CONSTANTS, 4096));
   TEST_CHECK(rsx_d3d11_heap_make(&draws, s_device, caps, RSX_D3D11_HEAP_RAW, 8192));
   TEST_CHECK(rsx_d3d11_heap_make(&texels, s_device, caps, RSX_D3D11_HEAP_TEXELS, 4096));
   /* a block larger than the heap is refused, and a size that is no
    * multiple of a window's unit */
   {
      struct rsx_d3d11_heap odd;
      uint32_t at;
      TEST_CHECK(!rsx_d3d11_heap_make(&odd, s_device, caps, RSX_D3D11_HEAP_CONSTANTS, 1000));
      TEST_CHECK(!rsx_d3d11_heap_alloc(&texels, s_context, 8192, 1, &at));
   }

   memset(&desc, 0, sizeof(desc));
   desc.Width            = SIDE;
   desc.Height           = SIDE;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.BindFlags        = D3D11_BIND_RENDER_TARGET;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &target)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateRenderTargetView(s_device, (ID3D11Resource*)target, NULL, &rtv)));
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &staging)));
   if (!target || !rtv || !staging)
      return 0;

   memset(&raster_desc, 0, sizeof(raster_desc));
   raster_desc.FillMode        = D3D11_FILL_SOLID;
   raster_desc.CullMode        = D3D11_CULL_NONE;
   raster_desc.DepthClipEnable = TRUE;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateRasterizerState(s_device, &raster_desc, &raster)));
   memset(&viewport, 0, sizeof(viewport));
   viewport.Width    = (FLOAT)SIDE;
   viewport.Height   = (FLOAT)SIDE;
   viewport.MaxDepth = 1.0f;

   ID3D11DeviceContext_IASetPrimitiveTopology(s_context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   ID3D11DeviceContext_VSSetShader(s_context, vertex, NULL, 0);
   ID3D11DeviceContext_PSSetShader(s_context, pixel, NULL, 0);
   ID3D11DeviceContext_RSSetState(s_context, raster);
   ID3D11DeviceContext_RSSetViewports(s_context, 1, &viewport);
   ID3D11DeviceContext_OMSetRenderTargets(s_context, 1, &rtv, NULL);
   /* the texel heap in t0, the raw heap in t2: bound once, read at the
    * offsets each draw is told */
   views[0] = texels.heap_view;
   views[1] = NULL;
   views[2] = draws.heap_view;
   ID3D11DeviceContext_VSSetShaderResources(s_context, 0, 3, views);

   for (i = 0; i < DRAWS; i++)
   {
      uint32_t tint_at, push_at, draw_at, texel_at, scale_at, tint_start, texel_len = 1 + (uint32_t)(i * 13) % 60;
      float   *tint  = (float*)rsx_d3d11_heap_alloc(&tints, s_context, 16, 16, &tint_at);
      uint8_t *bytes = (uint8_t*)rsx_d3d11_heap_alloc(&texels, s_context, texel_len, 1, &texel_at);
      uint32_t *draw = (uint32_t*)rsx_d3d11_heap_alloc(&draws, s_context, 16, 16, &draw_at);
      uint32_t *push = (uint32_t*)rsx_d3d11_heap_alloc(&pushes, s_context, 16, RSX_D3D11_HEAP_WINDOW_ALIGN, &push_at);
      float   *scale = (float*)rsx_d3d11_heap_alloc(&scales, s_context, 16, RSX_D3D11_HEAP_WINDOW_ALIGN, &scale_at);
      uint8_t  red   = (uint8_t)(i * 7), green = (uint8_t)i, blue = (uint8_t)(i >> 8);
      int      half  = i & 1;

      TEST_CHECK(tint && bytes && draw && push && scale);
      if (!tint || !bytes || !draw || !push || !scale)
         break;

      tint_start = rsx_d3d11_heap_window_start(&tints, tint_at);
      tint[0] = 0.0f;
      tint[1] = (float)green / 255.0f;
      tint[2] = (float)blue / 255.0f;
      tint[3] = 1.0f;
      memset(bytes, 0xa5, texel_len);
      bytes[0] = red;
      draw[0]  = (tint_at - tint_start) / 16;
      draw[1]  = texel_at;
      draw[2]  = draw[3] = 0;
      push[0]  = draw_at / 16;
      push[1]  = push[2] = push[3] = 0;
      scale[0] = half ? 0.5f : 1.0f;
      scale[1] = scale[2] = scale[3] = 1.0f;

      rsx_d3d11_heap_flush(&tints, s_context);
      rsx_d3d11_heap_flush(&texels, s_context);
      rsx_d3d11_heap_flush(&draws, s_context);
      rsx_d3d11_heap_flush(&pushes, s_context);
      rsx_d3d11_heap_flush(&scales, s_context);

      rsx_d3d11_heap_bind_window(&tints, caps, s_context, 0, 3, tint_start, 4096);
      rsx_d3d11_heap_bind_window(&pushes, caps, s_context, 0, 1, rsx_d3d11_heap_window_start(&pushes, push_at), 16);
      rsx_d3d11_heap_bind_window(&scales, caps, s_context, 1, 0, rsx_d3d11_heap_window_start(&scales, scale_at), 16);
      /* where a heap is started over at every draw, its one block is at its start */
      if (!pushes.heap_appends)
         TEST_CHECK(push_at == 0 && scale_at == 0 && tint_at == 0);
      ID3D11DeviceContext_Draw(s_context, 3, 0);

      if (i % 97 == 0 || i == DRAWS - 1)
      {
         D3D11_MAPPED_SUBRESOURCE map;
         ID3D11DeviceContext_CopyResource(s_context, (ID3D11Resource*)staging, (ID3D11Resource*)target);
         if (SUCCEEDED(ID3D11DeviceContext_Map(s_context, (ID3D11Resource*)staging, 0, D3D11_MAP_READ, 0, &map)))
         {
            const uint8_t *px = (const uint8_t*)map.pData + map.RowPitch + 4;
            int want_red = half ? (red + 1) / 2 : red;
            int ok = abs((int)px[0] - want_red) <= 1 && px[1] == green && px[2] == blue && px[3] == 255;
            if (!ok)
               fprintf(stderr, "test_d3d11_heap: draw %d: %u %u %u %u, not %d %u %u 255\n", i,
                     px[0], px[1], px[2], px[3], want_red, green, blue);
            TEST_CHECK(ok);
            right += ok;
            ID3D11DeviceContext_Unmap(s_context, (ID3D11Resource*)staging, 0);
         }
         else
            TEST_CHECK(!"the staging texture maps");
      }
   }

   *started_over = tints.heap_epoch;
   ID3D11DeviceContext_ClearState(s_context);
   ID3D11RasterizerState_Release(raster);
   ID3D11RenderTargetView_Release(rtv);
   ID3D11Texture2D_Release(target);
   ID3D11Texture2D_Release(staging);
   rsx_d3d11_heap_free(&tints);
   rsx_d3d11_heap_free(&pushes);
   rsx_d3d11_heap_free(&scales);
   rsx_d3d11_heap_free(&draws);
   rsx_d3d11_heap_free(&texels);
   TEST_CHECK(!tints.heap_buffer && !texels.heap_view);
   return right;
}

int main(void)
{
   static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
   struct rsx_d3d11_heap_caps caps, none;
   struct rslc_result vs, fs;
   ID3D11DeviceContext1 *context1 = NULL;
   ID3D11VertexShader *vertex = NULL;
   ID3D11PixelShader *pixel = NULL;
   unsigned over_appending = 0, over_plain = 0;
   int right_appending, right_plain, read = DRAWS / 97 + 1 + ((DRAWS - 1) % 97 ? 1 : 0);
   HRESULT hr;

   hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels, 2, D3D11_SDK_VERSION, &s_device, NULL, &s_context);
   if (hr == E_INVALIDARG)
      hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels + 1, 1, D3D11_SDK_VERSION, &s_device, NULL, &s_context);
   if (FAILED(hr))
   {
      printf("test_d3d11_heap: no Direct3D 11 device here: skipped\n");
      return 0;
   }

   TEST_CHECK(compiled(vs_source, RSLC_STAGE_VERTEX, &vs));
   TEST_CHECK(compiled(fs_source, RSLC_STAGE_FRAGMENT, &fs));
   if (test_failures)
      return 1;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateVertexShader(s_device, vs.spirv, vs.spirv_len * 4, NULL, &vertex)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreatePixelShader(s_device, fs.spirv, fs.spirv_len * 4, NULL, &pixel)));
   if (!vertex || !pixel)
      return 1;

   if (FAILED(ID3D11DeviceContext_QueryInterface(s_context, &IID_ID3D11DeviceContext1, (void**)&context1)))
      context1 = NULL;
   rsx_d3d11_heap_caps_of(&caps, s_device, context1);
   memset(&none, 0, sizeof(none));

   right_appending = run(&caps, vertex, pixel, &over_appending);
   right_plain     = run(&none, vertex, pixel, &over_plain);
   TEST_CHECK(right_appending == read && right_plain == read);
   /* written on, a heap of 4096 bytes takes 256 blocks of 16 before it is
    * started over; not written on, every draw starts it over */
   if (caps.caps_append_constants)
      TEST_CHECK(over_appending >= DRAWS / 256 - 1 && over_appending <= DRAWS / 256 + 1);
   TEST_CHECK(over_plain >= DRAWS - 1);

   printf("test_d3d11_heap: %d draws, each with its own blocks in five heaps: %d of %d read back right with the heaps written on%s (started over %u times), %d of %d with them started over at every draw: %s\n",
         DRAWS, right_appending, read, caps.caps_append_constants ? " and bound by window" : " - this device has no windows, so as the second run",
         over_appending, right_plain, read, test_failures ? "FAIL" : "ok");

   if (context1)
      ID3D11DeviceContext1_Release(context1);
   ID3D11PixelShader_Release(pixel);
   ID3D11VertexShader_Release(vertex);
   ID3D11DeviceContext_Release(s_context);
   ID3D11Device_Release(s_device);
   return test_failures ? 1 : 0;
}
