/* How far the Direct3D 11 renderer runs ahead of the GPU, and how early the
 * GPU starts on a frame.
 *
 * Direct3D 11 holds draws back until it has many, and nothing but a swap
 * chain - of which the renderer has none - limits how many frames can wait.
 * So: a frame is started while the one three before it is done at the
 * latest, and within a frame what was drawn so far is sent off when the GPU
 * has nothing to do, or when there is much of it.
 *
 * The wait is the driver's own, for a copy the GPU makes at the end of each
 * frame. The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_PACE_H
#define RSX_D3D11_PACE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11.h>

#include <boolean.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D11_PACE_FRAMES     3u
#define RSX_D3D11_PACE_DRAWS_IDLE 64u  /* sent when the GPU has none: asked every so many */
#define RSX_D3D11_PACE_DRAWS      256u /* sent in any case */

struct rsx_d3d11_pace
{
   ID3D11Buffer *pace_mark;                       /* copied from at the end of a frame */
   ID3D11Buffer *pace_done[RSX_D3D11_PACE_FRAMES]; /* into the frame's own */
   ID3D11Query  *pace_sent;                       /* the end of what was sent last */
   uint32_t      pace_frame;
   uint32_t      pace_draws;                      /* since then */
};

/* False when it could not be made; the calls below then do nothing. */
bool rsx_d3d11_pace_make(struct rsx_d3d11_pace *pace, ID3D11Device *device);
void rsx_d3d11_pace_free(struct rsx_d3d11_pace *pace);

/* After each draw. True when what was drawn so far was sent. */
bool rsx_d3d11_pace_draw(struct rsx_d3d11_pace *pace, ID3D11DeviceContext *context);

/* After a frame's last command: sends it, and waits for the GPU while it is
 * three frames behind. */
void rsx_d3d11_pace_frame(struct rsx_d3d11_pace *pace, ID3D11DeviceContext *context);

#ifdef __cplusplus
}
#endif

#endif
