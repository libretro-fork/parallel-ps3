/* Runs the fragment and vertex programs the core compiles to Direct3D
 * bytecode on a Direct3D 11 driver, and holds what each makes to what the
 * same program made on Vulkan from its SPIR-V. A fragment program draws; a
 * vertex program's position and outputs are captured (stream output here,
 * transform feedback there).
 *
 * test_shader_corpus writes a case for each fragment program written for
 * Direct3D (SHADER_CORPUS_D3D_CASES=<dir>): the program and the vertex stage
 * it is drawn with as bytecode, every buffer it reads as the Vulkan run
 * filled it, three ways, and what that run left in every target, in depth
 * and in stencil. This draws each case the same way - the same triangle,
 * textures made by the same rule, the same states - and compares: integers
 * and stencil exactly, floats to within a part in ten thousand (the two
 * drivers do not round a multiply-add or a power alike).
 *
 * A program that rounds its registers through half floats is held to a half
 * float's step instead: Mesa's software Vulkan driver, which the cases are
 * made on, was seen to leave the second value of each pair it packs
 * unrounded, where Direct3D's f32tof16 rounds every one.
 *
 * What it shows is that the bytecode means what the GLSL means. It does not
 * show a Windows driver takes it unless it is run on one.
 *
 * Windows only (built and run there, or under wine):
 *   shader_runner_d3d11.exe <dir> [first failures to print, 10] */

#define COBJMACROS
#include <windows.h>
#include <d3d11.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shader_run_case.h"

#define SIDE     SHADER_RUN_CASE_SIDE
#define TARGETS  12

static unsigned             s_halves, s_vertex_cases;
static ID3D11Device        *s_device;
static ID3D11DeviceContext *s_context;

static void must(int ok, const char *what)
{
   if (!ok)
   {
      fprintf(stderr, "shader_runner_d3d11: %s failed\n", what);
      exit(2);
   }
}

static uint32_t rd32(const uint8_t *p)
{
   uint32_t v;
   memcpy(&v, p, 4);
   return v;
}

/* ---- what a case's resources are, made as shader_runner.c makes them ---- */

struct made
{
   ID3D11Resource           *resources[SHADER_RUN_CASE_RESOURCES * 2 + TARGETS * 2 + 8];
   ID3D11ShaderResourceView *views[SHADER_RUN_CASE_RESOURCES];
   unsigned                  nresources, nviews;
   ID3D11Buffer             *blocks[SHADER_RUN_CASE_RESOURCES]; /* by the case's block index */
   int                       block_is_storage[SHADER_RUN_CASE_RESOURCES];
};

static void keep(struct made *m, void *resource)
{
   m->resources[m->nresources++] = (ID3D11Resource*)resource;
}

static void made_free(struct made *m)
{
   unsigned i;
   for (i = 0; i < m->nviews; i++)
      ID3D11ShaderResourceView_Release(m->views[i]);
   for (i = 0; i < m->nresources; i++)
      ID3D11Resource_Release(m->resources[i]);
   memset(m, 0, sizeof(*m));
}

static ID3D11ShaderResourceView *make_texture(struct made *m, const struct shader_run_case_resource *c)
{
   static uint8_t texels[8 * 8 * 6 * 4];
   uint32_t dim    = c->dim;
   uint32_t width  = dim == 2 ? 4u : 8u;
   uint32_t height = dim == 0 ? 1u : dim == 2 ? 4u : 8u;
   uint32_t deep   = dim == 2 ? 4u : 1u;
   uint32_t layers = dim == 3 ? 6u : 1u;
   size_t   count  = (size_t)width * height * deep * layers, i;
   DXGI_FORMAT format = c->depth ? DXGI_FORMAT_R32_TYPELESS
      : c->real ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UINT;
   DXGI_FORMAT view_format = c->depth ? DXGI_FORMAT_R32_FLOAT : format;
   D3D11_SHADER_RESOURCE_VIEW_DESC view;
   D3D11_SUBRESOURCE_DATA data[6];
   ID3D11ShaderResourceView *srv = NULL;
   ID3D11Resource *resource = NULL;

   for (i = 0; i < count; i++)
   {
      if (c->depth)
      {
         float v = (float)((i * 5 + c->salt * 3) % 11) / 10.0f;
         memcpy(texels + i * 4, &v, 4);
      }
      else
      {
         unsigned k;
         for (k = 0; k < 4; k++)
            texels[i * 4 + k] = (uint8_t)(c->real ? i * 37 + k * 71 + c->salt * 29 : (i + k + c->salt) & 7);
      }
   }
   for (i = 0; i < layers; i++)
   {
      data[i].pSysMem          = texels + i * width * height * 4;
      data[i].SysMemPitch      = width * 4;
      data[i].SysMemSlicePitch = width * height * 4;
   }

   memset(&view, 0, sizeof(view));
   view.Format = view_format;
   if (c->multisampled)
   {
      /* every sample one value, as the Vulkan run clears it */
      D3D11_TEXTURE2D_DESC desc;
      ID3D11Texture2D *texture = NULL;
      memset(&desc, 0, sizeof(desc));
      desc.Width            = width;
      desc.Height           = height;
      desc.MipLevels        = 1;
      desc.ArraySize        = 1;
      desc.Format           = format;
      desc.SampleDesc.Count = 4;
      desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | (c->depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET);
      must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &texture)), "a multisampled texture");
      resource = (ID3D11Resource*)texture;
      if (c->depth)
      {
         D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc;
         ID3D11DepthStencilView *dsv = NULL;
         memset(&dsv_desc, 0, sizeof(dsv_desc));
         dsv_desc.Format        = DXGI_FORMAT_D32_FLOAT;
         dsv_desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
         must(SUCCEEDED(ID3D11Device_CreateDepthStencilView(s_device, resource, &dsv_desc, &dsv)), "a depth view");
         ID3D11DeviceContext_ClearDepthStencilView(s_context, dsv, D3D11_CLEAR_DEPTH, 0.5f, 0);
         ID3D11DepthStencilView_Release(dsv);
      }
      else
      {
         static const FLOAT real_value[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
         static const FLOAT int_value[4]  = { 1.0f, 2.0f, 3.0f, 4.0f };
         ID3D11RenderTargetView *rtv = NULL;
         must(SUCCEEDED(ID3D11Device_CreateRenderTargetView(s_device, resource, NULL, &rtv)), "a target view");
         ID3D11DeviceContext_ClearRenderTargetView(s_context, rtv, c->real ? real_value : int_value);
         ID3D11RenderTargetView_Release(rtv);
      }
      view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
   }
   else if (dim == 0)
   {
      D3D11_TEXTURE1D_DESC desc;
      ID3D11Texture1D *texture = NULL;
      memset(&desc, 0, sizeof(desc));
      desc.Width     = width;
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.Format    = format;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      must(SUCCEEDED(ID3D11Device_CreateTexture1D(s_device, &desc, data, &texture)), "a 1D texture");
      resource = (ID3D11Resource*)texture;
      view.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE1D;
      view.Texture1D.MipLevels = 1;
   }
   else if (dim == 2)
   {
      D3D11_TEXTURE3D_DESC desc;
      ID3D11Texture3D *texture = NULL;
      memset(&desc, 0, sizeof(desc));
      desc.Width     = width;
      desc.Height    = height;
      desc.Depth     = deep;
      desc.MipLevels = 1;
      desc.Format    = format;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      must(SUCCEEDED(ID3D11Device_CreateTexture3D(s_device, &desc, data, &texture)), "a 3D texture");
      resource = (ID3D11Resource*)texture;
      view.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE3D;
      view.Texture3D.MipLevels = 1;
   }
   else
   {
      D3D11_TEXTURE2D_DESC desc;
      ID3D11Texture2D *texture = NULL;
      memset(&desc, 0, sizeof(desc));
      desc.Width            = width;
      desc.Height           = height;
      desc.MipLevels        = 1;
      desc.ArraySize        = layers;
      desc.Format           = format;
      desc.SampleDesc.Count = 1;
      desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags        = dim == 3 ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
      must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, data, &texture)), "a texture");
      resource = (ID3D11Resource*)texture;
      if (dim == 3)
      {
         view.ViewDimension         = D3D11_SRV_DIMENSION_TEXTURECUBE;
         view.TextureCube.MipLevels = 1;
      }
      else
      {
         view.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
         view.Texture2D.MipLevels = 1;
      }
   }
   keep(m, resource);
   must(SUCCEEDED(ID3D11Device_CreateShaderResourceView(s_device, resource, &view, &srv)), "a texture's view");
   m->views[m->nviews++] = srv;
   return srv;
}

/* A buffer read as texels (one byte each) or as raw words */
static ID3D11ShaderResourceView *make_buffer_view(struct made *m, const uint8_t *bytes, int raw, int real, ID3D11Buffer **out)
{
   D3D11_BUFFER_DESC desc;
   D3D11_SUBRESOURCE_DATA data;
   D3D11_SHADER_RESOURCE_VIEW_DESC view;
   ID3D11Buffer *buffer = NULL;
   ID3D11ShaderResourceView *srv = NULL;

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = SHADER_RUN_CASE_BLOCK;
   desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
   desc.MiscFlags = raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
   memset(&data, 0, sizeof(data));
   data.pSysMem = bytes;
   must(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &desc, bytes ? &data : NULL, &buffer)), "a buffer");
   keep(m, buffer);

   memset(&view, 0, sizeof(view));
   view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
   if (raw)
   {
      view.Format                = DXGI_FORMAT_R32_TYPELESS;
      view.BufferEx.NumElements  = SHADER_RUN_CASE_BLOCK / 4;
      view.BufferEx.Flags        = D3D11_BUFFEREX_SRV_FLAG_RAW;
   }
   else
   {
      view.Format               = real ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8_UINT;
      view.BufferEx.NumElements = SHADER_RUN_CASE_BLOCK;
   }
   must(SUCCEEDED(ID3D11Device_CreateShaderResourceView(s_device, (ID3D11Resource*)buffer, &view, &srv)), "a buffer's view");
   m->views[m->nviews++] = srv;
   if (out)
      *out = buffer;
   return srv;
}

static ID3D11Buffer *make_constants(struct made *m, unsigned size)
{
   D3D11_BUFFER_DESC desc;
   ID3D11Buffer *buffer = NULL;
   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = size;
   desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
   must(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &desc, NULL, &buffer)), "a constant buffer");
   keep(m, buffer);
   return buffer;
}

/* ---- the comparison ---- */

static float s_tolerance = 1.0e-4f;

static int floats_differ(const uint8_t *a, const uint8_t *b)
{
   float x, y, scale;
   if (!memcmp(a, b, 4))
      return 0;
   memcpy(&x, a, 4);
   memcpy(&y, b, 4);
   if (x != x && y != y)
      return 0;
   scale = (float)fabs(x) > (float)fabs(y) ? (float)fabs(x) : (float)fabs(y);
   if (scale < 1.0f)
      scale = 1.0f;
   return !((float)fabs(x - y) <= scale * s_tolerance);
}

/* What a stage reads, each in the register its binding is; the push
 * constants' buffer, or NULL */
static ID3D11Buffer *bind_resources(struct made *m, const struct shader_run_case_resource *res,
      uint32_t nresources, uint32_t has_push, int vertex, ID3D11SamplerState *plain, ID3D11SamplerState *compare)
{
   ID3D11Buffer *push = NULL;
   uint32_t i;
   for (i = 0; i < nresources; i++)
   {
      const struct shader_run_case_resource *c = &res[i];
      ID3D11ShaderResourceView *srv = NULL;
      switch (c->kind)
      {
         case SHADER_RUN_CASE_UNIFORM_BLOCK:
            m->blocks[c->block] = make_constants(m, SHADER_RUN_CASE_BLOCK);
            if (vertex)
               ID3D11DeviceContext_VSSetConstantBuffers(s_context, c->binding, 1, &m->blocks[c->block]);
            else
               ID3D11DeviceContext_PSSetConstantBuffers(s_context, c->binding, 1, &m->blocks[c->block]);
            continue;
         case SHADER_RUN_CASE_STORAGE_BLOCK:
            m->block_is_storage[c->block] = 1;
            srv = make_buffer_view(m, NULL, 1, 0, &m->blocks[c->block]);
            break;
         case SHADER_RUN_CASE_TEXEL_BUFFER:
         {
            static uint8_t texels[SHADER_RUN_CASE_BLOCK];
            size_t k;
            for (k = 0; k < SHADER_RUN_CASE_BLOCK; k++)
               texels[k] = (uint8_t)(k * 13 + c->binding);
            srv = make_buffer_view(m, texels, 0, c->real, NULL);
            break;
         }
         default:
            srv = make_texture(m, c);
            if (c->binding < 16)
            {
               if (vertex)
                  ID3D11DeviceContext_VSSetSamplers(s_context, c->binding, 1, c->depth ? &compare : &plain);
               else
                  ID3D11DeviceContext_PSSetSamplers(s_context, c->binding, 1, c->depth ? &compare : &plain);
            }
            break;
      }
      if (vertex)
         ID3D11DeviceContext_VSSetShaderResources(s_context, c->binding, 1, &srv);
      else
         ID3D11DeviceContext_PSSetShaderResources(s_context, c->binding, 1, &srv);
   }
   if (has_push)
   {
      /* the push constants are the block in register 1 */
      push = make_constants(m, 128);
      if (vertex)
         ID3D11DeviceContext_VSSetConstantBuffers(s_context, 1, 1, &push);
      else
         ID3D11DeviceContext_PSSetConstantBuffers(s_context, 1, 1, &push);
   }
   return push;
}

static void make_samplers(ID3D11SamplerState **plain, ID3D11SamplerState **compare)
{
   /* The samplers the Vulkan run has: nearest, repeating, the first level */
   D3D11_SAMPLER_DESC sampler;
   memset(&sampler, 0, sizeof(sampler));
   sampler.Filter         = D3D11_FILTER_MIN_MAG_MIP_POINT;
   sampler.AddressU       = D3D11_TEXTURE_ADDRESS_WRAP;
   sampler.AddressV       = D3D11_TEXTURE_ADDRESS_WRAP;
   sampler.AddressW       = D3D11_TEXTURE_ADDRESS_WRAP;
   sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
   must(SUCCEEDED(ID3D11Device_CreateSamplerState(s_device, &sampler, plain)), "a sampler");
   sampler.Filter         = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
   sampler.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
   must(SUCCEEDED(ID3D11Device_CreateSamplerState(s_device, &sampler, compare)), "a sampler");
}

/* ---- a vertex program's case: its outputs captured by stream output ---- */

#define CAPTURE_STRIDE   288u
#define CAPTURE_VERTICES 4u

static int run_vertex_case(const uint8_t *code, uint32_t code_len,
      const struct shader_run_case_resource *res, uint32_t nresources, uint32_t nblocks,
      uint32_t has_push, const uint8_t *seeds, size_t seed_len, char *why)
{
   static struct made m;
   static uint8_t untouched[CAPTURE_STRIDE * CAPTURE_VERTICES];
   D3D11_SO_DECLARATION_ENTRY decl[40];
   /* per captured component: 0 not written, 1 a float, 2 an integer */
   uint8_t written[CAPTURE_STRIDE / 4];
   uint8_t out_n[17], out_float[17];
   ID3D11VertexShader *vertex = NULL;
   ID3D11GeometryShader *stream = NULL;
   ID3D11SamplerState *plain = NULL, *compare = NULL;
   ID3D11Buffer *captured = NULL, *staging = NULL, *push;
   D3D11_BUFFER_DESC desc;
   UINT stride = CAPTURE_STRIDE, zero = 0, ndecl = 0;
   uint32_t parts, i, seed, loc;
   int result = 1, position = 0;

   memset(&m, 0, sizeof(m));
   memset(out_n, 0, sizeof(out_n));
   memset(out_float, 0, sizeof(out_float));
   memset(written, 0, sizeof(written));
   memset(untouched, 0xee, sizeof(untouched));

   /* What it writes, from its output signature */
   parts = rd32(code + 28);
   for (i = 0; i < parts; i++)
   {
      const uint8_t *part = code + rd32(code + 32 + i * 4);
      uint32_t count, k;
      if (memcmp(part, "OSGN", 4) && memcmp(part, "OSG5", 4))
         continue;
      count = rd32(part + 8);
      for (k = 0; k < count; k++)
      {
         const uint8_t *el   = part + 16 + k * 24;
         const char    *name = (const char*)part + 8 + rd32(el);
         uint32_t       mask = el[20], n = 0;
         while (mask & 1)
         {
            n++;
            mask >>= 1;
         }
         if (!strcmp(name, "SV_Position"))
            position = 1;
         else if (!strcmp(name, "TEXCOORD") && rd32(el + 4) < 17)
         {
            out_n[rd32(el + 4)]     = (uint8_t)n;
            out_float[rd32(el + 4)] = (uint8_t)(rd32(el + 12) == 3);
         }
      }
   }
   if (!position)
   {
      strcpy(why, "writes no position");
      return 0;
   }

   /* The position, then each location's sixteen bytes: what it writes of
    * them, the rest left as it was */
   memset(decl, 0, sizeof(decl));
   decl[ndecl].SemanticName   = "SV_Position";
   decl[ndecl].ComponentCount = 4;
   ndecl++;
   for (i = 0; i < 4; i++)
      written[i] = 1;
   for (loc = 0; loc < 17; loc++)
   {
      if (out_n[loc])
      {
         decl[ndecl].SemanticName   = "TEXCOORD";
         decl[ndecl].SemanticIndex  = loc;
         decl[ndecl].ComponentCount = out_n[loc];
         ndecl++;
         for (i = 0; i < out_n[loc]; i++)
            written[4 + loc * 4 + i] = (uint8_t)(out_float[loc] ? 1 : 2);
      }
      if (out_n[loc] < 4)
      {
         decl[ndecl].SemanticName   = NULL;
         decl[ndecl].ComponentCount = (BYTE)(4 - out_n[loc]);
         ndecl++;
      }
   }

   if (FAILED(ID3D11Device_CreateVertexShader(s_device, code, code_len, NULL, &vertex)))
   {
      strcpy(why, "Direct3D does not take the program");
      return 0;
   }
   if (FAILED(ID3D11Device_CreateGeometryShaderWithStreamOutput(s_device, code, code_len, decl, ndecl,
               &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &stream)))
   {
      strcpy(why, "Direct3D does not capture the program's outputs");
      ID3D11VertexShader_Release(vertex);
      return 0;
   }

   make_samplers(&plain, &compare);
   push = bind_resources(&m, res, nresources, has_push, 1, plain, compare);

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = CAPTURE_STRIDE * CAPTURE_VERTICES;
   desc.BindFlags = D3D11_BIND_STREAM_OUTPUT;
   must(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &desc, NULL, &captured)), "a capture buffer");
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   must(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &desc, NULL, &staging)), "a staging buffer");

   ID3D11DeviceContext_IASetPrimitiveTopology(s_context, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
   ID3D11DeviceContext_IASetInputLayout(s_context, NULL);
   ID3D11DeviceContext_VSSetShader(s_context, vertex, NULL, 0);
   ID3D11DeviceContext_GSSetShader(s_context, stream, NULL, 0);
   ID3D11DeviceContext_PSSetShader(s_context, NULL, NULL, 0);

   for (seed = 0; seed < SHADER_RUN_CASE_SEEDS && result; seed++)
   {
      const uint8_t *blocks   = seeds + seed_len * seed;
      const uint8_t *push_now = blocks + (size_t)nblocks * SHADER_RUN_CASE_BLOCK;
      const uint8_t *expected = push_now + 128;
      D3D11_MAPPED_SUBRESOURCE map;
      uint32_t vtx, k;

      for (i = 0; i < nblocks; i++)
         if (m.blocks[i])
            ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)m.blocks[i], 0, NULL,
                  blocks + (size_t)i * SHADER_RUN_CASE_BLOCK, 0, 0);
      if (push)
         ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)push, 0, NULL, push_now, 0, 0);
      ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)captured, 0, NULL, untouched, 0, 0);

      ID3D11DeviceContext_SOSetTargets(s_context, 1, &captured, &zero);
      ID3D11DeviceContext_Draw(s_context, CAPTURE_VERTICES, 0);
      ID3D11DeviceContext_SOSetTargets(s_context, 0, NULL, NULL);

      ID3D11DeviceContext_CopyResource(s_context, (ID3D11Resource*)staging, (ID3D11Resource*)captured);
      must(SUCCEEDED(ID3D11DeviceContext_Map(s_context, (ID3D11Resource*)staging, 0, D3D11_MAP_READ, 0, &map)), "the capture's map");
      for (vtx = 0; vtx < CAPTURE_VERTICES && result; vtx++)
         for (k = 0; k < CAPTURE_STRIDE / 4; k++)
         {
            const uint8_t *mine   = (const uint8_t*)map.pData + vtx * CAPTURE_STRIDE + k * 4;
            const uint8_t *theirs = expected + vtx * CAPTURE_STRIDE + k * 4;
            /* what this stage does not write, Vulkan's may still have
             * (a location with nothing in its signature here was not
             * captured): only what both wrote is held */
            if (!written[k])
               continue;
            if (written[k] == 1 ? floats_differ(mine, theirs) : memcmp(mine, theirs, 4))
            {
               float a, b;
               memcpy(&a, mine, 4);
               memcpy(&b, theirs, 4);
               if (k < 4)
                  sprintf(why, "data set %u, vertex %u, position component %u: %g (%08x) here, %g (%08x) on Vulkan",
                        (unsigned)seed, (unsigned)vtx, (unsigned)k, a, (unsigned)rd32(mine), b, (unsigned)rd32(theirs));
               else
                  sprintf(why, "data set %u, vertex %u, location %u component %u: %g (%08x) here, %g (%08x) on Vulkan",
                        (unsigned)seed, (unsigned)vtx, (unsigned)(k / 4 - 1), (unsigned)(k & 3),
                        a, (unsigned)rd32(mine), b, (unsigned)rd32(theirs));
               result = 0;
               break;
            }
         }
      /* and every location Vulkan captured is one this stage writes */
      for (k = 4; k < CAPTURE_STRIDE / 4 && result; k++)
         if (!written[k] && rd32(expected + k * 4) != 0xeeeeeeeeu)
         {
            sprintf(why, "location %u component %u is written on Vulkan and is not in the signature here",
                  (unsigned)(k / 4 - 1), (unsigned)(k & 3));
            result = 0;
         }
      ID3D11DeviceContext_Unmap(s_context, (ID3D11Resource*)staging, 0);
   }

   ID3D11DeviceContext_ClearState(s_context);
   ID3D11Buffer_Release(captured);
   ID3D11Buffer_Release(staging);
   ID3D11SamplerState_Release(plain);
   ID3D11SamplerState_Release(compare);
   ID3D11GeometryShader_Release(stream);
   ID3D11VertexShader_Release(vertex);
   made_free(&m);
   return result;
}

/* ---- a case ---- */

static int run_case(const char *name, const uint8_t *file, size_t len, char *why)
{
   static struct made m;
   struct shader_run_case_resource res[SHADER_RUN_CASE_RESOURCES];
   uint32_t fs_len, vs_len, color_count, nresources, nblocks, has_push, drawn_len;
   const uint8_t *out_kind, *seeds, *fs, *vs;
   size_t seed_len, at;
   ID3D11VertexShader *vertex = NULL;
   ID3D11PixelShader  *pixel  = NULL;
   ID3D11Texture2D *targets[TARGETS], *staging[TARGETS], *ds = NULL, *ds_staging = NULL;
   ID3D11RenderTargetView *rtvs[TARGETS];
   ID3D11DepthStencilView *dsv = NULL;
   ID3D11SamplerState *plain = NULL, *compare = NULL;
   ID3D11DepthStencilState *depth_state = NULL;
   ID3D11RasterizerState *raster = NULL;
   ID3D11Buffer *push = NULL;
   D3D11_DEPTH_STENCIL_DESC depth;
   D3D11_RASTERIZER_DESC raster_desc;
   D3D11_TEXTURE2D_DESC desc;
   D3D11_VIEWPORT viewport;
   uint32_t i, seed;
   int result = 1;
   (void)name;

   memset(&m, 0, sizeof(m));
   memset(targets, 0, sizeof(targets));
   memset(staging, 0, sizeof(staging));
   memset(rtvs, 0, sizeof(rtvs));

   if (len < 48 || memcmp(file, "RSXD3DC1", 8))
   {
      strcpy(why, "is not a case");
      return 0;
   }
   fs_len      = rd32(file + 8);
   vs_len      = rd32(file + 12);
   color_count = rd32(file + 16);
   nresources  = rd32(file + 20);
   nblocks     = rd32(file + 24);
   has_push    = rd32(file + 28);
   drawn_len   = rd32(file + 32);
   /* a program that rounds through half floats: see where the case is
    * written (test_shader_corpus.cpp) */
   s_tolerance = (rd32(file + 36) & 1) ? 1.0f / 1024.0f : 1.0e-4f;
   s_halves   += rd32(file + 36) & 1;
   out_kind    = file + 40;
   at          = 52;
   must(nresources <= SHADER_RUN_CASE_RESOURCES && color_count <= TARGETS, "the case's counts");
   memcpy(res, file + at, nresources * sizeof(res[0]));
   at         += nresources * sizeof(res[0]);
   seeds       = file + at;
   seed_len    = (size_t)nblocks * SHADER_RUN_CASE_BLOCK + 128 + drawn_len;
   at         += seed_len * SHADER_RUN_CASE_SEEDS;
   fs          = file + at;
   vs          = fs + fs_len;
   must(at + fs_len + vs_len == len, "the case's length");

   if (rd32(file + 36) & 2)
   {
      s_vertex_cases++;
      return run_vertex_case(fs, fs_len, res, nresources, nblocks, has_push, seeds, seed_len, why);
   }

   if (FAILED(ID3D11Device_CreateVertexShader(s_device, vs, vs_len, NULL, &vertex)))
   {
      strcpy(why, "Direct3D does not take its vertex stage");
      return 0;
   }
   if (FAILED(ID3D11Device_CreatePixelShader(s_device, fs, fs_len, NULL, &pixel)))
   {
      strcpy(why, "Direct3D does not take the program");
      ID3D11VertexShader_Release(vertex);
      return 0;
   }

   make_samplers(&plain, &compare);
   push = bind_resources(&m, res, nresources, has_push, 0, plain, compare);

   /* A target for each output, and depth with stencil */
   memset(&desc, 0, sizeof(desc));
   desc.Width            = SIDE;
   desc.Height           = SIDE;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.SampleDesc.Count = 1;
   for (i = 0; i < color_count; i++)
   {
      desc.Format = out_kind[i] == 2 ? DXGI_FORMAT_R32G32B32A32_SINT
         : out_kind[i] == 3 ? DXGI_FORMAT_R32G32B32A32_UINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
      desc.Usage          = D3D11_USAGE_DEFAULT;
      desc.BindFlags      = D3D11_BIND_RENDER_TARGET;
      desc.CPUAccessFlags = 0;
      must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &targets[i])), "a target");
      must(SUCCEEDED(ID3D11Device_CreateRenderTargetView(s_device, (ID3D11Resource*)targets[i], NULL, &rtvs[i])), "a target view");
      desc.Usage          = D3D11_USAGE_STAGING;
      desc.BindFlags      = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &staging[i])), "a staging texture");
   }
   desc.Format         = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
   desc.Usage          = D3D11_USAGE_DEFAULT;
   desc.BindFlags      = D3D11_BIND_DEPTH_STENCIL;
   desc.CPUAccessFlags = 0;
   must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &ds)), "depth");
   must(SUCCEEDED(ID3D11Device_CreateDepthStencilView(s_device, (ID3D11Resource*)ds, NULL, &dsv)), "a depth view");
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   must(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &ds_staging)), "a staging texture");

   /* Depth always written, stencil always replaced with 0x5a */
   memset(&depth, 0, sizeof(depth));
   depth.DepthEnable                  = TRUE;
   depth.DepthWriteMask               = D3D11_DEPTH_WRITE_MASK_ALL;
   depth.DepthFunc                    = D3D11_COMPARISON_ALWAYS;
   depth.StencilEnable                = TRUE;
   depth.StencilReadMask              = 0xff;
   depth.StencilWriteMask             = 0xff;
   depth.FrontFace.StencilFunc        = D3D11_COMPARISON_ALWAYS;
   depth.FrontFace.StencilPassOp      = D3D11_STENCIL_OP_REPLACE;
   depth.FrontFace.StencilFailOp      = D3D11_STENCIL_OP_REPLACE;
   depth.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_REPLACE;
   depth.BackFace                     = depth.FrontFace;
   must(SUCCEEDED(ID3D11Device_CreateDepthStencilState(s_device, &depth, &depth_state)), "a depth state");

   /* The triangle faces away on Vulkan (its front is counter-clockwise by
    * the sign Vulkan gives areas): the same here */
   memset(&raster_desc, 0, sizeof(raster_desc));
   raster_desc.FillMode              = D3D11_FILL_SOLID;
   raster_desc.CullMode              = D3D11_CULL_NONE;
   raster_desc.FrontCounterClockwise = TRUE;
   raster_desc.DepthClipEnable       = TRUE;
   must(SUCCEEDED(ID3D11Device_CreateRasterizerState(s_device, &raster_desc, &raster)), "a rasterizer state");

   memset(&viewport, 0, sizeof(viewport));
   viewport.Width    = (FLOAT)SIDE;
   viewport.Height   = (FLOAT)SIDE;
   viewport.MaxDepth = 1.0f;

   ID3D11DeviceContext_IASetPrimitiveTopology(s_context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   ID3D11DeviceContext_IASetInputLayout(s_context, NULL);
   ID3D11DeviceContext_VSSetShader(s_context, vertex, NULL, 0);
   ID3D11DeviceContext_PSSetShader(s_context, pixel, NULL, 0);
   ID3D11DeviceContext_RSSetState(s_context, raster);
   ID3D11DeviceContext_RSSetViewports(s_context, 1, &viewport);
   ID3D11DeviceContext_OMSetDepthStencilState(s_context, depth_state, 0x5a);
   ID3D11DeviceContext_OMSetBlendState(s_context, NULL, NULL, 0xffffffffu);

   for (seed = 0; seed < SHADER_RUN_CASE_SEEDS && result; seed++)
   {
      static const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
      const uint8_t *blocks   = seeds + seed_len * seed;
      const uint8_t *push_now = blocks + (size_t)nblocks * SHADER_RUN_CASE_BLOCK;
      const uint8_t *expected = push_now + 128;
      D3D11_MAPPED_SUBRESOURCE map;
      size_t expected_at = 0;

      for (i = 0; i < nblocks; i++)
         if (m.blocks[i])
            ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)m.blocks[i], 0, NULL,
                  blocks + (size_t)i * SHADER_RUN_CASE_BLOCK, 0, 0);
      if (push)
         ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)push, 0, NULL, push_now, 0, 0);

      for (i = 0; i < color_count; i++)
         ID3D11DeviceContext_ClearRenderTargetView(s_context, rtvs[i], zero);
      ID3D11DeviceContext_ClearDepthStencilView(s_context, dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
      ID3D11DeviceContext_OMSetRenderTargets(s_context, color_count, rtvs, dsv);
      ID3D11DeviceContext_Draw(s_context, 3, 0);
      ID3D11DeviceContext_OMSetRenderTargets(s_context, 0, NULL, NULL);

      for (i = 0; i < color_count && result; i++)
      {
         uint32_t x, y, k;
         if (!out_kind[i])
            continue;
         ID3D11DeviceContext_CopyResource(s_context, (ID3D11Resource*)staging[i], (ID3D11Resource*)targets[i]);
         must(SUCCEEDED(ID3D11DeviceContext_Map(s_context, (ID3D11Resource*)staging[i], 0, D3D11_MAP_READ, 0, &map)), "a target's map");
         for (y = 0; y < SIDE && result; y++)
            for (x = 0; x < SIDE && result; x++)
               for (k = 0; k < 4; k++)
               {
                  const uint8_t *mine   = (const uint8_t*)map.pData + (size_t)y * map.RowPitch + x * 16 + k * 4;
                  const uint8_t *theirs = expected + expected_at + ((size_t)y * SIDE + x) * 16 + k * 4;
                  if (out_kind[i] == 1 ? floats_differ(mine, theirs) : memcmp(mine, theirs, 4))
                  {
                     float a, b;
                     memcpy(&a, mine, 4);
                     memcpy(&b, theirs, 4);
                     sprintf(why, "data set %u, target %u, pixel %u,%u, component %u: %g (%08x) here, %g (%08x) on Vulkan",
                           (unsigned)seed, (unsigned)i, (unsigned)x, (unsigned)y, (unsigned)k,
                           a, (unsigned)rd32(mine), b, (unsigned)rd32(theirs));
                     result = 0;
                     break;
                  }
               }
         ID3D11DeviceContext_Unmap(s_context, (ID3D11Resource*)staging[i], 0);
         expected_at += (size_t)SIDE * SIDE * 16;
      }

      if (result)
      {
         uint32_t x, y;
         ID3D11DeviceContext_CopyResource(s_context, (ID3D11Resource*)ds_staging, (ID3D11Resource*)ds);
         must(SUCCEEDED(ID3D11DeviceContext_Map(s_context, (ID3D11Resource*)ds_staging, 0, D3D11_MAP_READ, 0, &map)), "depth's map");
         for (y = 0; y < SIDE && result; y++)
            for (x = 0; x < SIDE; x++)
            {
               const uint8_t *mine    = (const uint8_t*)map.pData + (size_t)y * map.RowPitch + x * 8;
               const uint8_t *depth_v = expected + expected_at + ((size_t)y * SIDE + x) * 4;
               const uint8_t *stencil = expected + expected_at + (size_t)SIDE * SIDE * 4 + (size_t)y * SIDE + x;
               if (floats_differ(mine, depth_v) || mine[4] != *stencil)
               {
                  float a, b;
                  memcpy(&a, mine, 4);
                  memcpy(&b, depth_v, 4);
                  sprintf(why, "data set %u, pixel %u,%u: depth %g and stencil %02x here, %g and %02x on Vulkan",
                        (unsigned)seed, (unsigned)x, (unsigned)y, a, mine[4], b, *stencil);
                  result = 0;
                  break;
               }
            }
         ID3D11DeviceContext_Unmap(s_context, (ID3D11Resource*)ds_staging, 0);
      }
   }

   ID3D11DeviceContext_ClearState(s_context);
   for (i = 0; i < color_count; i++)
   {
      ID3D11RenderTargetView_Release(rtvs[i]);
      ID3D11Texture2D_Release(targets[i]);
      ID3D11Texture2D_Release(staging[i]);
   }
   ID3D11DepthStencilView_Release(dsv);
   ID3D11Texture2D_Release(ds);
   ID3D11Texture2D_Release(ds_staging);
   ID3D11DepthStencilState_Release(depth_state);
   ID3D11RasterizerState_Release(raster);
   ID3D11SamplerState_Release(plain);
   ID3D11SamplerState_Release(compare);
   ID3D11PixelShader_Release(pixel);
   ID3D11VertexShader_Release(vertex);
   made_free(&m);
   return result;
}

int main(int argc, char **argv)
{
   static const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
   char pattern[600], path[900], why[400];
   WIN32_FIND_DATAA found;
   HANDLE search;
   unsigned same = 0, differ = 0, print = argc > 2 ? (unsigned)atoi(argv[2]) : 10u;

   if (argc < 2)
   {
      fprintf(stderr, "usage: shader_runner_d3d11 <directory of cases> [failures to print]\n");
      return 2;
   }
   if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1,
               D3D11_SDK_VERSION, &s_device, NULL, &s_context)))
   {
      printf("shader_runner_d3d11: no Direct3D 11 device here: nothing run\n");
      return 0;
   }

   sprintf(pattern, "%.500s\\*.d3dcase", argv[1]);
   search = FindFirstFileA(pattern, &found);
   if (search == INVALID_HANDLE_VALUE)
   {
      fprintf(stderr, "shader_runner_d3d11: no cases in %s\n", argv[1]);
      return 2;
   }
   do
   {
      FILE *f;
      uint8_t *file;
      long len;
      sprintf(path, "%.500s\\%.300s", argv[1], found.cFileName);
      f = fopen(path, "rb");
      must(f != NULL, "opening a case");
      fseek(f, 0, SEEK_END);
      len = ftell(f);
      fseek(f, 0, SEEK_SET);
      file = (uint8_t*)malloc((size_t)len + 1);
      must(file && fread(file, 1, (size_t)len, f) == (size_t)len, "reading a case");
      fclose(f);
      why[0] = 0;
      if (run_case(found.cFileName, file, (size_t)len, why))
         same++;
      else
      {
         differ++;
         if (differ <= print)
            printf("shader_runner_d3d11: %s: %s\n", found.cFileName, why);
      }
      free(file);
   } while (FindNextFileA(search, &found));
   FindClose(search);

   printf("shader_runner_d3d11: %u programs (%u of them vertex programs) made on Direct3D 11 what they made on Vulkan (%u, which round through half floats, held to a half float's step), %u did not: %s\n",
         same, s_vertex_cases, s_halves, differ, differ ? "FAIL" : "ok");
   ID3D11DeviceContext_Release(s_context);
   ID3D11Device_Release(s_device);
   return differ ? 1 : 0;
}
