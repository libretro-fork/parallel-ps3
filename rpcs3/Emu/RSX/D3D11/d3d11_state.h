/* The Direct3D 11 renderer's state objects: the blend, depth-stencil,
 * rasterizer and sampler state of a draw, each made once from the console's
 * own values and found again by them.
 *
 * A key holds the console's state as the console names it (the GCM values,
 * which are OpenGL's); what Direct3D calls each is worked out here. The
 * objects are kept in tables of a fixed size made with the renderer: nothing
 * is allocated when a state is found or made, and a table that has filled
 * (a game would have to use hundreds of different states of one kind) is
 * emptied and starts again.
 *
 * What Direct3D 11 has no form of:
 * - the back face's own stencil reference and masks (it has one of each for
 *   both faces): the front face's are used;
 * - a constant alpha as a colour's blend factor together with a constant
 *   colour: rsx_d3d11_state_blend_constant gives the one the draw uses;
 * - a logic operation (Direct3D 11.1 has them for targets of unsigned
 *   integers only, which the console's are not): the fragment program makes
 *   it, and the state here is of a plain write.
 *
 * A key is zeroed whole (memset) before it is filled: it is compared and
 * hashed as bytes. The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_STATE_H
#define RSX_D3D11_STATE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11.h>

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_d3d11_blend_key
{
   uint16_t blend_sfactor_rgb;   /* CELL_GCM_ZERO ... CELL_GCM_ONE_MINUS_CONSTANT_ALPHA */
   uint16_t blend_sfactor_a;
   uint16_t blend_dfactor_rgb;
   uint16_t blend_dfactor_a;
   uint16_t blend_equation_rgb;  /* CELL_GCM_FUNC_ADD ... */
   uint16_t blend_equation_a;
   uint16_t blend_logic_op;      /* CELL_GCM_CLEAR ... CELL_GCM_SET, when blend_logic is set */
   uint8_t  blend_targets;       /* how many targets the draw writes, 1 to 4 */
   uint8_t  blend_enabled;       /* bit n: target n blends */
   uint8_t  blend_write[4];      /* per target: bit 0 red, 1 green, 2 blue, 3 alpha */
   uint8_t  blend_logic;
   uint8_t  blend_alpha_to_coverage;
};

struct rsx_d3d11_stencil_face
{
   uint16_t stencil_func;        /* CELL_GCM_NEVER ... CELL_GCM_ALWAYS */
   uint16_t stencil_fail;        /* CELL_GCM_KEEP ... */
   uint16_t stencil_zfail;
   uint16_t stencil_zpass;
};

struct rsx_d3d11_depth_key
{
   struct rsx_d3d11_stencil_face depth_front;
   struct rsx_d3d11_stencil_face depth_back;   /* the front's again when not two-sided */
   uint16_t depth_func;          /* CELL_GCM_NEVER ... */
   uint8_t  depth_test;
   uint8_t  depth_write;
   uint8_t  depth_stencil_test;
   uint8_t  depth_stencil_read;  /* the masks */
   uint8_t  depth_stencil_write;
   uint8_t  depth_unused;
};

struct rsx_d3d11_raster_key
{
   int32_t  raster_depth_bias;   /* in units of the depth buffer's smallest step */
   float    raster_slope_bias;
   uint16_t raster_cull;         /* 0 none, else CELL_GCM_FRONT / BACK / FRONT_AND_BACK */
   uint8_t  raster_front_ccw;    /* the front face is counter-clockwise, as Vulkan counts it */
   uint8_t  raster_wireframe;
   uint8_t  raster_depth_clip;
   uint8_t  raster_multisample;
   uint8_t  raster_unused[2];
};

struct rsx_d3d11_sampler_key
{
   float    sampler_lod_bias;
   float    sampler_min_lod;
   float    sampler_max_lod;
   uint32_t sampler_border;      /* red in the low byte, then green, blue, alpha */
   uint16_t sampler_compare;     /* 0 none, else CELL_GCM_NEVER ... (a shadow lookup) */
   uint8_t  sampler_wrap_s;      /* CELL_GCM_TEXTURE_WRAP ... MIRROR_ONCE_CLAMP */
   uint8_t  sampler_wrap_t;
   uint8_t  sampler_wrap_r;
   uint8_t  sampler_min;         /* CELL_GCM_TEXTURE_NEAREST ... CONVOLUTION_MIN */
   uint8_t  sampler_mag;         /* CELL_GCM_TEXTURE_NEAREST, LINEAR, CONVOLUTION_MAG */
   uint8_t  sampler_anisotropy;  /* 1 none, else how many taps, to 16 */
};

#define RSX_D3D11_STATE_KEY_MAX 32

struct rsx_d3d11_state_table
{
   uint8_t  (*table_keys)[RSX_D3D11_STATE_KEY_MAX];
   IUnknown **table_objects;
   uint32_t  table_slots;        /* a power of two */
   uint32_t  table_used;
   uint32_t  table_key_size;
};

struct rsx_d3d11_states
{
   ID3D11Device  *states_device;
   struct rsx_d3d11_state_table states_blend;
   struct rsx_d3d11_state_table states_depth;
   struct rsx_d3d11_state_table states_raster;
   struct rsx_d3d11_state_table states_sampler;
   /* how many objects were made, and how often a table was emptied */
   uint32_t states_made;
   uint32_t states_emptied;
};

/* The tables, made once with the renderer. False when there is no memory
 * for them. */
bool rsx_d3d11_states_make(struct rsx_d3d11_states *states, ID3D11Device *device);
void rsx_d3d11_states_free(struct rsx_d3d11_states *states);

/* The object for a key: found, or made. NULL when Direct3D makes none. It
 * is the table's; it stays good until the table is emptied, which only
 * another call for the same kind of state does. */
ID3D11BlendState        *rsx_d3d11_state_blend(struct rsx_d3d11_states *states, const struct rsx_d3d11_blend_key *key);
ID3D11DepthStencilState *rsx_d3d11_state_depth(struct rsx_d3d11_states *states, const struct rsx_d3d11_depth_key *key);
ID3D11RasterizerState   *rsx_d3d11_state_raster(struct rsx_d3d11_states *states, const struct rsx_d3d11_raster_key *key);
ID3D11SamplerState      *rsx_d3d11_state_sampler(struct rsx_d3d11_states *states, const struct rsx_d3d11_sampler_key *key);

/* What a key is as Direct3D has it, with no object made: the Direct3D 12
 * renderer puts the same into its pipelines and samplers, whose structures
 * are these under other names. */
void rsx_d3d11_state_blend_desc(const struct rsx_d3d11_blend_key *key, D3D11_BLEND_DESC *out);
void rsx_d3d11_state_depth_desc(const struct rsx_d3d11_depth_key *key, D3D11_DEPTH_STENCIL_DESC *out);
void rsx_d3d11_state_raster_desc(const struct rsx_d3d11_raster_key *key, D3D11_RASTERIZER_DESC *out);
void rsx_d3d11_state_sampler_desc(const struct rsx_d3d11_sampler_key *key, D3D11_SAMPLER_DESC *out);

/* What OMSetBlendState is given as the blend factor, from the console's
 * blend colour (red, green, blue, alpha): the colour, or its alpha in every
 * component where the draw's colour factors use the constant alpha */
void rsx_d3d11_state_blend_constant(const struct rsx_d3d11_blend_key *key, const float colour[4], float factor[4]);

#ifdef __cplusplus
}
#endif

#endif
