/* The Direct3D 11 renderer's state objects: see d3d11_state.h. Windows only.
 * C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <stdlib.h>
#include <string.h>

#include "d3d11_state.h"

/* The console's values (OpenGL's) */
#define GCM_ZERO                     0x0000
#define GCM_ONE                      0x0001
#define GCM_SRC_COLOR                0x0300
#define GCM_ONE_MINUS_SRC_COLOR      0x0301
#define GCM_SRC_ALPHA                0x0302
#define GCM_ONE_MINUS_SRC_ALPHA      0x0303
#define GCM_DST_ALPHA                0x0304
#define GCM_ONE_MINUS_DST_ALPHA      0x0305
#define GCM_DST_COLOR                0x0306
#define GCM_ONE_MINUS_DST_COLOR      0x0307
#define GCM_SRC_ALPHA_SATURATE       0x0308
#define GCM_CONSTANT_COLOR           0x8001
#define GCM_ONE_MINUS_CONSTANT_COLOR 0x8002
#define GCM_CONSTANT_ALPHA           0x8003
#define GCM_ONE_MINUS_CONSTANT_ALPHA 0x8004
#define GCM_FUNC_ADD                 0x8006
#define GCM_MIN                      0x8007
#define GCM_MAX                      0x8008
#define GCM_FUNC_SUBTRACT            0x800A
#define GCM_FUNC_REVERSE_SUBTRACT    0x800B
#define GCM_FUNC_REVERSE_SUBTRACT_SIGNED 0xF005
#define GCM_FUNC_ADD_SIGNED          0xF006
#define GCM_FUNC_REVERSE_ADD_SIGNED  0xF007
#define GCM_KEEP                     0x1E00
#define GCM_REPLACE                  0x1E01
#define GCM_INCR                     0x1E02
#define GCM_DECR                     0x1E03
#define GCM_INVERT                   0x150A
#define GCM_INCR_WRAP                0x8507
#define GCM_DECR_WRAP                0x8508
#define GCM_FRONT                    0x0404
#define GCM_BACK                     0x0405
#define GCM_FRONT_AND_BACK           0x0408

/* --- a table ----------------------------------------------------------- */

static bool rsx_d3d11_table_make(struct rsx_d3d11_state_table *t, uint32_t slots, uint32_t key_size)
{
   memset(t, 0, sizeof(*t));
   t->table_keys    = (uint8_t (*)[RSX_D3D11_STATE_KEY_MAX])calloc(slots, RSX_D3D11_STATE_KEY_MAX);
   t->table_objects = (IUnknown**)calloc(slots, sizeof(IUnknown*));
   if (!t->table_keys || !t->table_objects)
   {
      free(t->table_keys);
      free(t->table_objects);
      memset(t, 0, sizeof(*t));
      return false;
   }
   t->table_slots    = slots;
   t->table_key_size = key_size;
   return true;
}

static void rsx_d3d11_table_empty(struct rsx_d3d11_state_table *t)
{
   uint32_t i;
   for (i = 0; i < t->table_slots; i++)
      if (t->table_objects[i])
      {
         IUnknown_Release(t->table_objects[i]);
         t->table_objects[i] = NULL;
      }
   t->table_used = 0;
}

static void rsx_d3d11_table_free(struct rsx_d3d11_state_table *t)
{
   if (t->table_objects)
      rsx_d3d11_table_empty(t);
   free(t->table_keys);
   free(t->table_objects);
   memset(t, 0, sizeof(*t));
}

/* Where the key is, or the free slot where it goes */
static uint32_t rsx_d3d11_table_slot(const struct rsx_d3d11_state_table *t, const void *key)
{
   const uint8_t *bytes = (const uint8_t*)key;
   uint32_t hash = 2166136261u, i;
   for (i = 0; i < t->table_key_size; i++)
      hash = (hash ^ bytes[i]) * 16777619u;
   i = hash & (t->table_slots - 1);
   while (t->table_objects[i] && memcmp(t->table_keys[i], key, t->table_key_size))
      i = (i + 1) & (t->table_slots - 1);
   return i;
}

/* The slot to make the key's object in: the table emptied first when it is
 * three quarters full, so that a search always ends */
static uint32_t rsx_d3d11_table_room(struct rsx_d3d11_states *states, struct rsx_d3d11_state_table *t,
      const void *key, uint32_t slot)
{
   if (t->table_used >= t->table_slots - t->table_slots / 4)
   {
      rsx_d3d11_table_empty(t);
      states->states_emptied++;
      slot = rsx_d3d11_table_slot(t, key);
   }
   return slot;
}

static void rsx_d3d11_table_put(struct rsx_d3d11_states *states, struct rsx_d3d11_state_table *t,
      uint32_t slot, const void *key, IUnknown *object)
{
   memcpy(t->table_keys[slot], key, t->table_key_size);
   t->table_objects[slot] = object;
   t->table_used++;
   states->states_made++;
}

bool rsx_d3d11_states_make(struct rsx_d3d11_states *states, ID3D11Device *device)
{
   memset(states, 0, sizeof(*states));
   if (     !rsx_d3d11_table_make(&states->states_blend, 256, sizeof(struct rsx_d3d11_blend_key))
         || !rsx_d3d11_table_make(&states->states_depth, 256, sizeof(struct rsx_d3d11_depth_key))
         || !rsx_d3d11_table_make(&states->states_raster, 256, sizeof(struct rsx_d3d11_raster_key))
         || !rsx_d3d11_table_make(&states->states_sampler, 1024, sizeof(struct rsx_d3d11_sampler_key)))
   {
      rsx_d3d11_states_free(states);
      return false;
   }
   states->states_device = device;
   ID3D11Device_AddRef(device);
   return true;
}

void rsx_d3d11_states_free(struct rsx_d3d11_states *states)
{
   rsx_d3d11_table_free(&states->states_blend);
   rsx_d3d11_table_free(&states->states_depth);
   rsx_d3d11_table_free(&states->states_raster);
   rsx_d3d11_table_free(&states->states_sampler);
   if (states->states_device)
      ID3D11Device_Release(states->states_device);
   memset(states, 0, sizeof(*states));
}

/* --- blend --------------------------------------------------------------- */

static D3D11_BLEND rsx_d3d11_blend_factor(uint16_t factor, bool alpha)
{
   switch (factor)
   {
      case GCM_ZERO:                     return D3D11_BLEND_ZERO;
      case GCM_ONE:                      return D3D11_BLEND_ONE;
      /* an alpha's factor has no colour: a colour's alpha is what it means */
      case GCM_SRC_COLOR:                return alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_SRC_COLOR;
      case GCM_ONE_MINUS_SRC_COLOR:      return alpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
      case GCM_SRC_ALPHA:                return D3D11_BLEND_SRC_ALPHA;
      case GCM_ONE_MINUS_SRC_ALPHA:      return D3D11_BLEND_INV_SRC_ALPHA;
      case GCM_DST_ALPHA:                return D3D11_BLEND_DEST_ALPHA;
      case GCM_ONE_MINUS_DST_ALPHA:      return D3D11_BLEND_INV_DEST_ALPHA;
      case GCM_DST_COLOR:                return alpha ? D3D11_BLEND_DEST_ALPHA : D3D11_BLEND_DEST_COLOR;
      case GCM_ONE_MINUS_DST_COLOR:      return alpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
      /* min(source alpha, 1 - destination alpha) for a colour, 1 for an alpha */
      case GCM_SRC_ALPHA_SATURATE:       return alpha ? D3D11_BLEND_ONE : D3D11_BLEND_SRC_ALPHA_SAT;
      /* the one blend factor: see rsx_d3d11_state_blend_constant */
      case GCM_CONSTANT_COLOR:
      case GCM_CONSTANT_ALPHA:           return D3D11_BLEND_BLEND_FACTOR;
      case GCM_ONE_MINUS_CONSTANT_COLOR:
      case GCM_ONE_MINUS_CONSTANT_ALPHA: return D3D11_BLEND_INV_BLEND_FACTOR;
      default:                           return D3D11_BLEND_ONE;
   }
}

static D3D11_BLEND_OP rsx_d3d11_blend_op(uint16_t equation)
{
   switch (equation)
   {
      case GCM_MIN:                          return D3D11_BLEND_OP_MIN;
      case GCM_MAX:                          return D3D11_BLEND_OP_MAX;
      /* source minus destination, as OpenGL's; reversed, the other way */
      case GCM_FUNC_SUBTRACT:                return D3D11_BLEND_OP_SUBTRACT;
      case GCM_FUNC_REVERSE_SUBTRACT:
      case GCM_FUNC_REVERSE_SUBTRACT_SIGNED: return D3D11_BLEND_OP_REV_SUBTRACT;
      case GCM_FUNC_ADD:
      case GCM_FUNC_ADD_SIGNED:
      case GCM_FUNC_REVERSE_ADD_SIGNED:
      default:                               return D3D11_BLEND_OP_ADD;
   }
}

void rsx_d3d11_state_blend_constant(const struct rsx_d3d11_blend_key *key, const float colour[4], float factor[4])
{
   bool alpha_as_colour =
         (key->blend_sfactor_rgb == GCM_CONSTANT_ALPHA || key->blend_sfactor_rgb == GCM_ONE_MINUS_CONSTANT_ALPHA
       || key->blend_dfactor_rgb == GCM_CONSTANT_ALPHA || key->blend_dfactor_rgb == GCM_ONE_MINUS_CONSTANT_ALPHA)
      && key->blend_sfactor_rgb != GCM_CONSTANT_COLOR && key->blend_sfactor_rgb != GCM_ONE_MINUS_CONSTANT_COLOR
      && key->blend_dfactor_rgb != GCM_CONSTANT_COLOR && key->blend_dfactor_rgb != GCM_ONE_MINUS_CONSTANT_COLOR;
   factor[0] = alpha_as_colour ? colour[3] : colour[0];
   factor[1] = alpha_as_colour ? colour[3] : colour[1];
   factor[2] = alpha_as_colour ? colour[3] : colour[2];
   factor[3] = colour[3];
}

void rsx_d3d11_state_blend_desc(const struct rsx_d3d11_blend_key *key, D3D11_BLEND_DESC *out)
{
   uint32_t i;
   /* A logic operation has no form here: Direct3D 11.1 has them for
    * targets of unsigned integers only, which the console's are not. The
    * renderer has the fragment program make it. */
   memset(out, 0, sizeof(*out));
   out->AlphaToCoverageEnable  = key->blend_alpha_to_coverage != 0;
   out->IndependentBlendEnable = TRUE;
   for (i = 0; i < 8; i++)
   {
      D3D11_RENDER_TARGET_BLEND_DESC *rt = &out->RenderTarget[i];
      bool on = i < 4 && i < key->blend_targets && (key->blend_enabled & (1u << i)) && !key->blend_logic;
      rt->BlendEnable           = on;
      rt->SrcBlend              = on ? rsx_d3d11_blend_factor(key->blend_sfactor_rgb, false) : D3D11_BLEND_ONE;
      rt->DestBlend             = on ? rsx_d3d11_blend_factor(key->blend_dfactor_rgb, false) : D3D11_BLEND_ZERO;
      rt->BlendOp               = on ? rsx_d3d11_blend_op(key->blend_equation_rgb) : D3D11_BLEND_OP_ADD;
      rt->SrcBlendAlpha         = on ? rsx_d3d11_blend_factor(key->blend_sfactor_a, true) : D3D11_BLEND_ONE;
      rt->DestBlendAlpha        = on ? rsx_d3d11_blend_factor(key->blend_dfactor_a, true) : D3D11_BLEND_ZERO;
      rt->BlendOpAlpha          = on ? rsx_d3d11_blend_op(key->blend_equation_a) : D3D11_BLEND_OP_ADD;
      rt->RenderTargetWriteMask = i < 4 && i < key->blend_targets ? key->blend_write[i] & 15 : 0;
   }
}

ID3D11BlendState *rsx_d3d11_state_blend(struct rsx_d3d11_states *states, const struct rsx_d3d11_blend_key *key)
{
   struct rsx_d3d11_state_table *t = &states->states_blend;
   uint32_t slot = rsx_d3d11_table_slot(t, key);
   D3D11_BLEND_DESC desc;
   ID3D11BlendState *state = NULL;

   if (t->table_objects[slot])
      return (ID3D11BlendState*)t->table_objects[slot];
   slot = rsx_d3d11_table_room(states, t, key, slot);

   rsx_d3d11_state_blend_desc(key, &desc);
   if (FAILED(ID3D11Device_CreateBlendState(states->states_device, &desc, &state)))
      return NULL;

   rsx_d3d11_table_put(states, t, slot, key, (IUnknown*)state);
   return state;
}

/* --- depth and stencil ---------------------------------------------------- */

/* CELL_GCM_NEVER (0x200) to CELL_GCM_ALWAYS (0x207), in Direct3D's order
 * from 1 */
static D3D11_COMPARISON_FUNC rsx_d3d11_compare(uint16_t func)
{
   return (D3D11_COMPARISON_FUNC)((func & 7) + 1);
}

static D3D11_STENCIL_OP rsx_d3d11_stencil_op(uint16_t op)
{
   switch (op)
   {
      case GCM_ZERO:      return D3D11_STENCIL_OP_ZERO;
      case GCM_REPLACE:   return D3D11_STENCIL_OP_REPLACE;
      case GCM_INCR:      return D3D11_STENCIL_OP_INCR_SAT;
      case GCM_DECR:      return D3D11_STENCIL_OP_DECR_SAT;
      case GCM_INVERT:    return D3D11_STENCIL_OP_INVERT;
      case GCM_INCR_WRAP: return D3D11_STENCIL_OP_INCR;
      case GCM_DECR_WRAP: return D3D11_STENCIL_OP_DECR;
      case GCM_KEEP:
      default:            return D3D11_STENCIL_OP_KEEP;
   }
}

static void rsx_d3d11_stencil_face_of(D3D11_DEPTH_STENCILOP_DESC *out, const struct rsx_d3d11_stencil_face *face)
{
   out->StencilFunc        = rsx_d3d11_compare(face->stencil_func);
   out->StencilFailOp      = rsx_d3d11_stencil_op(face->stencil_fail);
   out->StencilDepthFailOp = rsx_d3d11_stencil_op(face->stencil_zfail);
   out->StencilPassOp      = rsx_d3d11_stencil_op(face->stencil_zpass);
}

void rsx_d3d11_state_depth_desc(const struct rsx_d3d11_depth_key *key, D3D11_DEPTH_STENCIL_DESC *out)
{
   memset(out, 0, sizeof(*out));
   out->DepthEnable      = key->depth_test != 0;
   out->DepthWriteMask   = key->depth_test && key->depth_write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
   out->DepthFunc        = key->depth_test ? rsx_d3d11_compare(key->depth_func) : D3D11_COMPARISON_ALWAYS;
   out->StencilEnable    = key->depth_stencil_test != 0;
   out->StencilReadMask  = key->depth_stencil_read;
   out->StencilWriteMask = key->depth_stencil_write;
   rsx_d3d11_stencil_face_of(&out->FrontFace, &key->depth_front);
   rsx_d3d11_stencil_face_of(&out->BackFace, &key->depth_back);
   if (!key->depth_stencil_test)
   {
      out->FrontFace.StencilFunc = out->BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
      out->FrontFace.StencilFailOp = out->FrontFace.StencilDepthFailOp = out->FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
      out->BackFace = out->FrontFace;
   }
}

ID3D11DepthStencilState *rsx_d3d11_state_depth(struct rsx_d3d11_states *states, const struct rsx_d3d11_depth_key *key)
{
   struct rsx_d3d11_state_table *t = &states->states_depth;
   uint32_t slot = rsx_d3d11_table_slot(t, key);
   D3D11_DEPTH_STENCIL_DESC desc;
   ID3D11DepthStencilState *state = NULL;

   if (t->table_objects[slot])
      return (ID3D11DepthStencilState*)t->table_objects[slot];
   slot = rsx_d3d11_table_room(states, t, key, slot);

   rsx_d3d11_state_depth_desc(key, &desc);
   if (FAILED(ID3D11Device_CreateDepthStencilState(states->states_device, &desc, &state)))
      return NULL;

   rsx_d3d11_table_put(states, t, slot, key, (IUnknown*)state);
   return state;
}

/* --- rasterizer ----------------------------------------------------------- */

void rsx_d3d11_state_raster_desc(const struct rsx_d3d11_raster_key *key, D3D11_RASTERIZER_DESC *out)
{
   memset(out, 0, sizeof(*out));
   out->FillMode              = key->raster_wireframe ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
   /* both faces culled is no state of the rasterizer's: the draw is left
    * out by its caller */
   out->CullMode              = key->raster_cull == GCM_FRONT ? D3D11_CULL_FRONT
                              : key->raster_cull == GCM_BACK ? D3D11_CULL_BACK : D3D11_CULL_NONE;
   out->FrontCounterClockwise = key->raster_front_ccw != 0;
   out->DepthBias             = key->raster_depth_bias;
   out->SlopeScaledDepthBias  = key->raster_slope_bias;
   out->DepthClipEnable       = key->raster_depth_clip != 0;
   out->ScissorEnable         = TRUE;
   out->MultisampleEnable     = key->raster_multisample != 0;
}

ID3D11RasterizerState *rsx_d3d11_state_raster(struct rsx_d3d11_states *states, const struct rsx_d3d11_raster_key *key)
{
   struct rsx_d3d11_state_table *t = &states->states_raster;
   uint32_t slot = rsx_d3d11_table_slot(t, key);
   D3D11_RASTERIZER_DESC desc;
   ID3D11RasterizerState *state = NULL;

   if (t->table_objects[slot])
      return (ID3D11RasterizerState*)t->table_objects[slot];
   slot = rsx_d3d11_table_room(states, t, key, slot);

   rsx_d3d11_state_raster_desc(key, &desc);
   if (FAILED(ID3D11Device_CreateRasterizerState(states->states_device, &desc, &state)))
      return NULL;

   rsx_d3d11_table_put(states, t, slot, key, (IUnknown*)state);
   return state;
}

/* --- samplers ------------------------------------------------------------- */

static D3D11_TEXTURE_ADDRESS_MODE rsx_d3d11_address(uint8_t wrap)
{
   switch (wrap)
   {
      case 1:  return D3D11_TEXTURE_ADDRESS_WRAP;         /* WRAP */
      case 2:  return D3D11_TEXTURE_ADDRESS_MIRROR;       /* MIRROR */
      case 4:  return D3D11_TEXTURE_ADDRESS_BORDER;       /* BORDER */
      case 6:                                             /* MIRROR_ONCE_CLAMP_TO_EDGE */
      case 7:                                             /* MIRROR_ONCE_BORDER */
      case 8:  return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;  /* MIRROR_ONCE_CLAMP */
      case 3:                                             /* CLAMP_TO_EDGE */
      case 5:                                             /* CLAMP */
      default: return D3D11_TEXTURE_ADDRESS_CLAMP;
   }
}

void rsx_d3d11_state_sampler_desc(const struct rsx_d3d11_sampler_key *key, D3D11_SAMPLER_DESC *out)
{
   /* LINEAR, LINEAR_NEAREST, LINEAR_LINEAR and the convolution are linear
    * within a level; NEAREST_LINEAR, LINEAR_LINEAR and the convolution
    * between levels */
   bool min_linear = key->sampler_min == 2 || key->sampler_min == 4 || key->sampler_min >= 6;
   bool mip_linear = key->sampler_min >= 5;
   bool mag_linear = key->sampler_mag != 1;
   unsigned filter;

   /* D3D11_FILTER's bits: 0x10 minification linear, 0x04 magnification,
    * 0x01 between levels, 0x55 anisotropic, 0x80 comparing */
   if (key->sampler_anisotropy > 1)
      filter = 0x55;
   else
      filter = (min_linear ? 0x10u : 0u) | (mag_linear ? 0x04u : 0u) | (mip_linear ? 0x01u : 0u);
   if (key->sampler_compare)
      filter |= 0x80;

   memset(out, 0, sizeof(*out));
   out->Filter         = (D3D11_FILTER)filter;
   out->AddressU       = rsx_d3d11_address(key->sampler_wrap_s);
   out->AddressV       = rsx_d3d11_address(key->sampler_wrap_t);
   out->AddressW       = rsx_d3d11_address(key->sampler_wrap_r);
   out->MipLODBias     = key->sampler_lod_bias;
   out->MaxAnisotropy  = key->sampler_anisotropy > 16 ? 16 : key->sampler_anisotropy ? key->sampler_anisotropy : 1;
   out->ComparisonFunc = key->sampler_compare ? rsx_d3d11_compare(key->sampler_compare) : D3D11_COMPARISON_NEVER;
   out->BorderColor[0] = (float)(key->sampler_border & 255) / 255.0f;
   out->BorderColor[1] = (float)((key->sampler_border >> 8) & 255) / 255.0f;
   out->BorderColor[2] = (float)((key->sampler_border >> 16) & 255) / 255.0f;
   out->BorderColor[3] = (float)(key->sampler_border >> 24) / 255.0f;
   out->MinLOD         = key->sampler_min_lod;
   out->MaxLOD         = key->sampler_max_lod;
}

ID3D11SamplerState *rsx_d3d11_state_sampler(struct rsx_d3d11_states *states, const struct rsx_d3d11_sampler_key *key)
{
   struct rsx_d3d11_state_table *t = &states->states_sampler;
   uint32_t slot = rsx_d3d11_table_slot(t, key);
   D3D11_SAMPLER_DESC desc;
   ID3D11SamplerState *state = NULL;

   if (t->table_objects[slot])
      return (ID3D11SamplerState*)t->table_objects[slot];
   slot = rsx_d3d11_table_room(states, t, key, slot);

   rsx_d3d11_state_sampler_desc(key, &desc);
   if (FAILED(ID3D11Device_CreateSamplerState(states->states_device, &desc, &state)))
      return NULL;

   rsx_d3d11_table_put(states, t, slot, key, (IUnknown*)state);
   return state;
}

#endif /* _WIN32 */
