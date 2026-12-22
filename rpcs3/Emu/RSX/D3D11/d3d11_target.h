/* The Direct3D 11 renderer's draw target, as far as it goes: one colour
 * buffer and one depth and stencil buffer of the size the game draws at,
 * which every draw goes to whatever surface the game named. The game's
 * surfaces, each kept apart and read back as textures, come after.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_TARGET_H
#define RSX_D3D11_TARGET_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11_1.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_d3d11_target
{
   ID3D11Texture2D        *target_colour;
   ID3D11RenderTargetView *target_colour_view;
   ID3D11Texture2D        *target_depth;
   ID3D11DepthStencilView *target_depth_view;
   uint32_t                target_width;
   uint32_t                target_height;
};

/* The target at width by height: made, or made again when the size is
 * another (what it held is then gone, and it is cleared to black and the
 * farthest depth). False for a size no target has, which leaves the one
 * there as it is, and when it cannot be made; there is then none. */
bool rsx_d3d11_target_size(struct rsx_d3d11_target *target, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t width, uint32_t height);

void rsx_d3d11_target_free(struct rsx_d3d11_target *target);

/* Clears the rectangle x, y, width, height (clipped to the target). colour
 * is red, green, blue, alpha, or NULL to leave the colour buffer; depth and
 * stencil are cleared when their flag is set. A rectangle short of the whole
 * target needs Direct3D 11.1 (context1) for colour and for depth alone;
 * stencil is then left as it is, as is everything without 11.1. */
void rsx_d3d11_target_clear(const struct rsx_d3d11_target *target, ID3D11DeviceContext *context,
      ID3D11DeviceContext1 *context1, int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil);

/* Copies the colour buffer's top left corner into another texture of the
 * colour buffer's format (DXGI_FORMAT_B8G8R8A8_UNORM), as much as both
 * hold */
void rsx_d3d11_target_copy_out(const struct rsx_d3d11_target *target, ID3D11DeviceContext *context,
      ID3D11Texture2D *to, uint32_t to_width, uint32_t to_height);

#ifdef __cplusplus
}
#endif

#endif
