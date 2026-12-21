/* The Direct3D 11 renderer's state objects (Emu/RSX/D3D11/d3d11_state.c) on a
 * Direct3D 11 driver: each kind of state made from the console's own values
 * and a draw made with it, held to what the console's value means.
 *
 * - blending: source and destination factors, subtracting both ways, the
 *   least and the greatest, a constant colour and a constant alpha as a
 *   colour's factor, the write mask;
 * - depth: the comparison both ways, and writing off;
 * - stencil: replacing, comparing with the reference, the back face's own
 *   operation;
 * - the rasterizer: which face is the front and which is culled;
 * - samplers: repeating, clamping, mirroring, the border colour, nearest and
 *   linear;
 * - the tables: a state asked for again is the same object and nothing is
 *   made, and a table that fills is emptied and goes on.
 *
 * The stages are compiled here by libretro-common's rslc.
 *
 * Windows only (built and run there, or under wine):
 *   test_d3d11_state.exe */

#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>

#include <gfx/shaders/rslc.h>

#include "../../Emu/RSX/D3D11/d3d11_state.h"
#include "test_common.h"

#define SIDE 4

static const char vs_source[] =
   "#version 450\n"
   "layout(push_constant) uniform push_block { float z; float flip; };\n"
   "void main()\n"
   "{\n"
   "   int i = flip > 0.5 ? 2 - gl_VertexIndex : gl_VertexIndex;\n"
   "   vec2 p = vec2((i << 1) & 2, i & 2);\n"
   "   gl_Position = vec4(p * 2.0 - 1.0, z, 1.0);\n"
   "}\n";

static const char fs_source[] =
   "#version 450\n"
   "layout(std430, set=1, binding=0) uniform Fragment { vec4 colour; vec4 coord; };\n"
   "layout(set=2, binding=0) uniform sampler2D tex;\n"
   "layout(location=0) out vec4 o;\n"
   "void main() { o = coord.z > 0.5 ? textureLod(tex, coord.xy, 0.0) : colour; }\n";

static ID3D11Device            *s_device;
static ID3D11DeviceContext     *s_context;
static ID3D11Texture2D         *s_target, *s_staging;
static ID3D11RenderTargetView  *s_rtv;
static ID3D11DepthStencilView  *s_dsv;
static ID3D11Buffer            *s_vs_constants, *s_fs_constants;
static struct rsx_d3d11_states  s_states;

/* the console's values used here */
enum
{
   ZERO = 0, ONE = 1, SRC_ALPHA = 0x0302, ONE_MINUS_SRC_ALPHA = 0x0303, DST_COLOR = 0x0306,
   CONSTANT_COLOR = 0x8001, CONSTANT_ALPHA = 0x8003,
   FUNC_ADD = 0x8006, FUNC_MIN = 0x8007, FUNC_MAX = 0x8008, FUNC_SUBTRACT = 0x800A, FUNC_REVERSE_SUBTRACT = 0x800B,
   NEVER = 0x0200, LESS = 0x0201, EQUAL = 0x0202, GREATER = 0x0204, ALWAYS = 0x0207,
   KEEP = 0x1E00, REPLACE = 0x1E01, INCR = 0x1E02,
   FRONT = 0x0404, BACK = 0x0405,
   WRAP = 1, MIRROR = 2, CLAMP_TO_EDGE = 3, BORDER = 4, NEAREST = 1, LINEAR = 2
};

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
      fprintf(stderr, "test_d3d11_state: %s\n", err);
      return false;
   }
   return true;
}

/* The keys as a plain draw has them */
static struct rsx_d3d11_blend_key  s_blend;
static struct rsx_d3d11_depth_key  s_depth;
static struct rsx_d3d11_raster_key s_raster;
static float s_blend_colour[4];
static unsigned s_stencil_ref;

static void plain(void)
{
   memset(&s_blend, 0, sizeof(s_blend));
   s_blend.blend_targets  = 1;
   s_blend.blend_write[0] = 15;
   s_blend.blend_sfactor_rgb = s_blend.blend_sfactor_a = ONE;
   s_blend.blend_dfactor_rgb = s_blend.blend_dfactor_a = ZERO;
   s_blend.blend_equation_rgb = s_blend.blend_equation_a = FUNC_ADD;
   memset(&s_depth, 0, sizeof(s_depth));
   s_depth.depth_func = ALWAYS;
   s_depth.depth_stencil_read = s_depth.depth_stencil_write = 0xff;
   s_depth.depth_front.stencil_func = s_depth.depth_back.stencil_func = ALWAYS;
   s_depth.depth_front.stencil_fail = s_depth.depth_front.stencil_zfail = s_depth.depth_front.stencil_zpass = KEEP;
   s_depth.depth_back = s_depth.depth_front;
   memset(&s_raster, 0, sizeof(s_raster));
   s_raster.raster_front_ccw  = 1;
   s_raster.raster_depth_clip = 1;
   s_blend_colour[0] = s_blend_colour[1] = s_blend_colour[2] = s_blend_colour[3] = 0.0f;
   s_stencil_ref = 0;
}

static void clear(void)
{
   static const FLOAT ground[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
   ID3D11DeviceContext_ClearRenderTargetView(s_context, s_rtv, ground);
   ID3D11DeviceContext_ClearDepthStencilView(s_context, s_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5f, 0);
}

/* A draw over the whole target, at depth z, with the keys as they stand */
static void draw(float r, float g, float b, float a, float z, int flip, const float *uv)
{
   float vs_data[4], fs_data[8], factor[4];
   ID3D11BlendState *blend = rsx_d3d11_state_blend(&s_states, &s_blend);
   ID3D11DepthStencilState *depth = rsx_d3d11_state_depth(&s_states, &s_depth);
   ID3D11RasterizerState *raster = rsx_d3d11_state_raster(&s_states, &s_raster);
   D3D11_RECT scissor;

   TEST_CHECK(blend && depth && raster);
   vs_data[0] = z; vs_data[1] = flip ? 1.0f : 0.0f; vs_data[2] = vs_data[3] = 0.0f;
   fs_data[0] = r; fs_data[1] = g; fs_data[2] = b; fs_data[3] = a;
   fs_data[4] = uv ? uv[0] : 0.0f; fs_data[5] = uv ? uv[1] : 0.0f; fs_data[6] = uv ? 1.0f : 0.0f; fs_data[7] = 0.0f;
   ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)s_vs_constants, 0, NULL, vs_data, 0, 0);
   ID3D11DeviceContext_UpdateSubresource(s_context, (ID3D11Resource*)s_fs_constants, 0, NULL, fs_data, 0, 0);

   rsx_d3d11_state_blend_constant(&s_blend, s_blend_colour, factor);
   ID3D11DeviceContext_OMSetBlendState(s_context, blend, factor, 0xffffffffu);
   ID3D11DeviceContext_OMSetDepthStencilState(s_context, depth, s_stencil_ref);
   ID3D11DeviceContext_RSSetState(s_context, raster);
   scissor.left = scissor.top = 0;
   scissor.right = scissor.bottom = SIDE;
   ID3D11DeviceContext_RSSetScissorRects(s_context, 1, &scissor);
   ID3D11DeviceContext_Draw(s_context, 3, 0);
}

/* What is in the target now */
static void read_pixel(uint8_t px[4])
{
   D3D11_MAPPED_SUBRESOURCE map;
   memset(px, 0, 4);
   ID3D11DeviceContext_CopyResource(s_context, (ID3D11Resource*)s_staging, (ID3D11Resource*)s_target);
   if (SUCCEEDED(ID3D11DeviceContext_Map(s_context, (ID3D11Resource*)s_staging, 0, D3D11_MAP_READ, 0, &map)))
   {
      memcpy(px, (const uint8_t*)map.pData + map.RowPitch + 4, 4);
      ID3D11DeviceContext_Unmap(s_context, (ID3D11Resource*)s_staging, 0);
   }
}

static int s_line;
static void expect_at(int line, int r, int g, int b, int a)
{
   uint8_t px[4];
   int ok;
   read_pixel(px);
   ok = abs(px[0] - r) <= 1 && abs(px[1] - g) <= 1 && abs(px[2] - b) <= 1 && (a < 0 || abs(px[3] - a) <= 1);
   if (!ok)
   {
      fprintf(stderr, "test_d3d11_state.c:%d: %u %u %u %u, not %d %d %d %d\n", line, px[0], px[1], px[2], px[3], r, g, b, a);
      test_failures++;
   }
   s_line++;
}
#define EXPECT(r, g, b, a) expect_at(__LINE__, r, g, b, a)


static void blending(void)
{
   /* source alpha over the ground */
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_sfactor_rgb = SRC_ALPHA; s_blend.blend_dfactor_rgb = ONE_MINUS_SRC_ALPHA;
   draw(1.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0, NULL);
   EXPECT(153, 51, 77, 128);

   /* source minus destination, and the other way */
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_dfactor_rgb = ONE; s_blend.blend_equation_rgb = FUNC_SUBTRACT;
   draw(0.5f, 0.5f, 0.5f, 1.0f, 0.5f, 0, NULL);
   EXPECT(77, 26, 0, 255);
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_dfactor_rgb = ONE; s_blend.blend_equation_rgb = FUNC_REVERSE_SUBTRACT;
   draw(0.5f, 0.5f, 0.5f, 1.0f, 0.5f, 0, NULL);
   EXPECT(0, 0, 26, 255);

   /* the least and the greatest */
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_dfactor_rgb = ONE; s_blend.blend_equation_rgb = FUNC_MIN;
   draw(0.4f, 0.4f, 0.4f, 1.0f, 0.5f, 0, NULL);
   EXPECT(51, 102, 102, 255);
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_dfactor_rgb = ONE; s_blend.blend_equation_rgb = FUNC_MAX;
   draw(0.4f, 0.4f, 0.4f, 1.0f, 0.5f, 0, NULL);
   EXPECT(102, 102, 153, 255);

   /* the destination's colour as the source's factor */
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_sfactor_rgb = DST_COLOR;
   draw(1.0f, 0.5f, 0.5f, 1.0f, 0.5f, 0, NULL);
   EXPECT(51, 51, 77, 255);

   /* a constant colour, and a constant alpha, as a colour's factor */
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_sfactor_rgb = CONSTANT_COLOR;
   s_blend_colour[0] = 0.5f; s_blend_colour[1] = 1.0f; s_blend_colour[2] = 0.0f; s_blend_colour[3] = 1.0f;
   draw(0.8f, 0.4f, 1.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(102, 102, 0, 255);
   plain(); clear();
   s_blend.blend_enabled = 1;
   s_blend.blend_sfactor_rgb = CONSTANT_ALPHA;
   s_blend_colour[0] = 1.0f; s_blend_colour[1] = 1.0f; s_blend_colour[2] = 1.0f; s_blend_colour[3] = 0.25f;
   draw(0.8f, 0.4f, 0.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(51, 26, 0, 255);

   /* only green written */
   plain(); clear();
   s_blend.blend_write[0] = 2;
   draw(1.0f, 1.0f, 1.0f, 0.0f, 0.5f, 0, NULL);
   EXPECT(51, 255, 153, 255);

   /* blending off for the target writes the source as it is */
   plain(); clear();
   s_blend.blend_sfactor_rgb = ZERO;
   draw(1.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(255, 0, 255, 255);
}

static void depth_and_stencil(void)
{
   /* nearer than what is there passes LESS and fails GREATER; the depth
    * cleared to is 0.5 */
   plain(); clear();
   s_depth.depth_test = 1; s_depth.depth_write = 1; s_depth.depth_func = LESS;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.25f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   /* it wrote its depth: what is behind it now fails */
   draw(0.0f, 1.0f, 0.0f, 1.0f, 0.4f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   plain(); clear();
   s_depth.depth_test = 1; s_depth.depth_write = 1; s_depth.depth_func = GREATER;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.25f, 0, NULL);
   EXPECT(51, 102, 153, 255);   /* the ground: nothing drawn */
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.75f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   /* writing off: the next draw is tested against the cleared depth still */
   plain(); clear();
   s_depth.depth_test = 1; s_depth.depth_write = 0; s_depth.depth_func = LESS;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.25f, 0, NULL);
   draw(0.0f, 1.0f, 0.0f, 1.0f, 0.4f, 0, NULL);
   EXPECT(0, 255, 0, 255);
   /* the test off: everything passes and nothing is written */
   plain(); clear();
   s_depth.depth_write = 1; s_depth.depth_func = NEVER;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.9f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   s_depth.depth_test = 1; s_depth.depth_func = LESS;
   draw(0.0f, 0.0f, 1.0f, 1.0f, 0.45f, 0, NULL);
   EXPECT(0, 0, 255, 255);

   /* stencil: replaced with the reference, then compared with it */
   plain(); clear();
   s_depth.depth_stencil_test = 1;
   s_depth.depth_front.stencil_zpass = s_depth.depth_back.stencil_zpass = REPLACE;
   s_stencil_ref = 5;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0, NULL);
   plain();
   s_depth.depth_stencil_test = 1;
   s_depth.depth_front.stencil_func = s_depth.depth_back.stencil_func = EQUAL;
   s_stencil_ref = 6;
   draw(0.0f, 1.0f, 0.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   s_stencil_ref = 5;
   draw(0.0f, 1.0f, 0.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(0, 255, 0, 255);
   /* the read mask: 5 and 7 are the same under 5 */
   s_depth.depth_stencil_read = 5;
   s_stencil_ref = 7;
   draw(0.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(0, 0, 255, 255);

   /* the back face's own operation: a triangle facing away counts up where
    * one facing here keeps */
   plain(); clear();
   s_depth.depth_stencil_test = 1;
   s_depth.depth_back.stencil_zpass = INCR;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0, NULL);  /* the front: kept at 0 */
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1, NULL);  /* the back: 1 */
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1, NULL);  /* 2 */
   plain();
   s_depth.depth_stencil_test = 1;
   s_depth.depth_front.stencil_func = s_depth.depth_back.stencil_func = EQUAL;
   s_stencil_ref = 2;
   draw(0.0f, 1.0f, 1.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(0, 255, 255, 255);
}

static void rasterizer(void)
{
   /* The triangle as it comes is counter-clockwise on the screen. With the
    * front counter-clockwise it faces here: culling the back draws it,
    * culling the front does not. */
   plain(); clear();
   s_raster.raster_cull = BACK;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(255, 0, 0, 255);
   plain(); clear();
   s_raster.raster_cull = FRONT;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0, NULL);
   EXPECT(51, 102, 153, 255);   /* the ground: nothing drawn */
   /* turned round, the other way */
   plain(); clear();
   s_raster.raster_cull = BACK;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1, NULL);
   EXPECT(51, 102, 153, 255);   /* the ground: nothing drawn */
   /* and with the front clockwise */
   plain(); clear();
   s_raster.raster_cull = BACK; s_raster.raster_front_ccw = 0;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1, NULL);
   EXPECT(255, 0, 0, 255);
   /* no culling draws both */
   plain(); clear();
   draw(1.0f, 0.0f, 0.0f, 1.0f, 0.5f, 1, NULL);
   EXPECT(255, 0, 0, 255);
   /* depth clipping: past the far plane is clipped away, or not */
   plain(); clear();
   draw(1.0f, 0.0f, 0.0f, 1.0f, 1.5f, 0, NULL);
   EXPECT(51, 102, 153, 255);   /* the ground: nothing drawn */
   plain(); clear();
   s_raster.raster_depth_clip = 0;
   draw(1.0f, 0.0f, 0.0f, 1.0f, 1.5f, 0, NULL);
   EXPECT(255, 0, 0, 255);
}

static void samplers(void)
{
   /* two texels by two: red, green / blue, white */
   static const uint8_t texels[16] = { 255, 0, 0, 255,  0, 255, 0, 255,  0, 0, 255, 255,  255, 255, 255, 255 };
   D3D11_TEXTURE2D_DESC desc;
   D3D11_SUBRESOURCE_DATA data;
   ID3D11Texture2D *texture = NULL;
   ID3D11ShaderResourceView *view = NULL;
   struct rsx_d3d11_sampler_key key;
   ID3D11SamplerState *sampler;
   float uv[2];

   memset(&desc, 0, sizeof(desc));
   desc.Width = desc.Height = 2;
   desc.MipLevels = desc.ArraySize = 1;
   desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
   data.pSysMem = texels;
   data.SysMemPitch = 8;
   data.SysMemSlicePitch = 16;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, &data, &texture)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateShaderResourceView(s_device, (ID3D11Resource*)texture, NULL, &view)));
   if (!view)
      return;
   ID3D11DeviceContext_PSSetShaderResources(s_context, 0, 1, &view);

#define SAMPLER(wrap, filter) do { \
      memset(&key, 0, sizeof(key)); \
      key.sampler_wrap_s = key.sampler_wrap_t = key.sampler_wrap_r = (wrap); \
      key.sampler_min = key.sampler_mag = (filter); \
      key.sampler_anisotropy = 1; \
      key.sampler_max_lod = 12.0f; \
      key.sampler_border = 0x80402010u; \
      sampler = rsx_d3d11_state_sampler(&s_states, &key); \
      TEST_CHECK(sampler != NULL); \
      ID3D11DeviceContext_PSSetSamplers(s_context, 0, 1, &sampler); } while (0)

   /* a quarter past the right edge, in the upper row */
   uv[0] = 1.25f; uv[1] = 0.25f;
   plain(); clear();
   SAMPLER(WRAP, NEAREST);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(255, 0, 0, 255);             /* round again: the first texel */
   SAMPLER(CLAMP_TO_EDGE, NEAREST);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(0, 255, 0, 255);             /* the last texel of the row */
   SAMPLER(MIRROR, NEAREST);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(0, 255, 0, 255);             /* back from the edge: the last again */
   SAMPLER(BORDER, NEAREST);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(16, 32, 64, 128);            /* the border colour, red in the low byte */

   /* the middle: one texel nearest, all four linear */
   uv[0] = 0.5f; uv[1] = 0.5f;
   SAMPLER(CLAMP_TO_EDGE, LINEAR);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(128, 128, 128, 255);
   uv[0] = 0.75f; uv[1] = 0.75f;
   SAMPLER(CLAMP_TO_EDGE, NEAREST);
   draw(0, 0, 0, 0, 0.5f, 0, uv);
   EXPECT(255, 255, 255, 255);
#undef SAMPLER

   ID3D11ShaderResourceView_Release(view);
   ID3D11Texture2D_Release(texture);
}

static void tables(void)
{
   struct rsx_d3d11_raster_key key;
   ID3D11RasterizerState *first, *again;
   uint32_t made, emptied = s_states.states_emptied;
   int i;

   memset(&key, 0, sizeof(key));
   key.raster_depth_bias = 1000000;
   first = rsx_d3d11_state_raster(&s_states, &key);
   made  = s_states.states_made;
   again = rsx_d3d11_state_raster(&s_states, &key);
   TEST_CHECK(first && again == first && s_states.states_made == made);

   /* more different states than the table holds: it is emptied and goes on */
   for (i = 0; i < 300; i++)
   {
      key.raster_depth_bias = i;
      TEST_CHECK(rsx_d3d11_state_raster(&s_states, &key) != NULL);
   }
   TEST_CHECK(s_states.states_emptied == emptied + 1);
   /* and what is asked for after that is found again */
   key.raster_depth_bias = 299;
   made = s_states.states_made;
   TEST_CHECK(rsx_d3d11_state_raster(&s_states, &key) != NULL && s_states.states_made == made);
}

int main(void)
{
   static const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
   struct rslc_result vs, fs;
   D3D11_TEXTURE2D_DESC desc;
   D3D11_BUFFER_DESC buffer;
   D3D11_VIEWPORT viewport;
   ID3D11VertexShader *vertex = NULL;
   ID3D11PixelShader *pixel = NULL;
   ID3D11Texture2D *depth = NULL;

   if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &s_device, NULL, &s_context)))
   {
      printf("test_d3d11_state: no Direct3D 11 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(compiled(vs_source, RSLC_STAGE_VERTEX, &vs));
   TEST_CHECK(compiled(fs_source, RSLC_STAGE_FRAGMENT, &fs));
   if (test_failures)
      return 1;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateVertexShader(s_device, vs.spirv, vs.spirv_len * 4, NULL, &vertex)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreatePixelShader(s_device, fs.spirv, fs.spirv_len * 4, NULL, &pixel)));
   TEST_CHECK(rsx_d3d11_states_make(&s_states, s_device));
   if (test_failures)
      return 1;

   memset(&desc, 0, sizeof(desc));
   desc.Width = desc.Height = SIDE;
   desc.MipLevels = desc.ArraySize = 1;
   desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.BindFlags = D3D11_BIND_RENDER_TARGET;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &s_target)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateRenderTargetView(s_device, (ID3D11Resource*)s_target, NULL, &s_rtv)));
   desc.Usage = D3D11_USAGE_STAGING;
   desc.BindFlags = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &s_staging)));
   desc.Usage = D3D11_USAGE_DEFAULT;
   desc.CPUAccessFlags = 0;
   desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
   desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(s_device, &desc, NULL, &depth)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateDepthStencilView(s_device, (ID3D11Resource*)depth, NULL, &s_dsv)));
   memset(&buffer, 0, sizeof(buffer));
   buffer.ByteWidth = 16;
   buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &buffer, NULL, &s_vs_constants)));
   buffer.ByteWidth = 32;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(s_device, &buffer, NULL, &s_fs_constants)));
   if (test_failures)
      return 1;

   memset(&viewport, 0, sizeof(viewport));
   viewport.Width = viewport.Height = (FLOAT)SIDE;
   viewport.MaxDepth = 1.0f;
   ID3D11DeviceContext_IASetPrimitiveTopology(s_context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
   ID3D11DeviceContext_VSSetShader(s_context, vertex, NULL, 0);
   ID3D11DeviceContext_PSSetShader(s_context, pixel, NULL, 0);
   /* the push constants are the block in register 1 */
   ID3D11DeviceContext_VSSetConstantBuffers(s_context, 1, 1, &s_vs_constants);
   ID3D11DeviceContext_PSSetConstantBuffers(s_context, 0, 1, &s_fs_constants);
   ID3D11DeviceContext_RSSetViewports(s_context, 1, &viewport);
   ID3D11DeviceContext_OMSetRenderTargets(s_context, 1, &s_rtv, s_dsv);

   blending();
   depth_and_stencil();
   rasterizer();
   samplers();
   tables();

   printf("test_d3d11_state: %d draws read back, each as the console's state says; %u state objects made, a table emptied %u time(s): %s\n",
         s_line, (unsigned)s_states.states_made, (unsigned)s_states.states_emptied, test_failures ? "FAIL" : "ok");

   ID3D11DeviceContext_ClearState(s_context);
   rsx_d3d11_states_free(&s_states);
   TEST_CHECK(!s_states.states_device);
   ID3D11Buffer_Release(s_vs_constants);
   ID3D11Buffer_Release(s_fs_constants);
   ID3D11DepthStencilView_Release(s_dsv);
   ID3D11Texture2D_Release(depth);
   ID3D11RenderTargetView_Release(s_rtv);
   ID3D11Texture2D_Release(s_target);
   ID3D11Texture2D_Release(s_staging);
   ID3D11PixelShader_Release(pixel);
   ID3D11VertexShader_Release(vertex);
   ID3D11DeviceContext_Release(s_context);
   ID3D11Device_Release(s_device);
   return test_failures ? 1 : 0;
}
