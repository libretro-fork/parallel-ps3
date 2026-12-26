/* The Direct3D 11 renderer's pace: see d3d11_pace.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <string.h>

#include "d3d11_pace.h"

bool rsx_d3d11_pace_make(struct rsx_d3d11_pace *pace, ID3D11Device *device)
{
   D3D11_BUFFER_DESC desc;
   D3D11_QUERY_DESC query;
   bool made;
   unsigned i;

   memset(pace, 0, sizeof(*pace));

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth = 16;
   desc.Usage     = D3D11_USAGE_DEFAULT;
   desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
   made = SUCCEEDED(ID3D11Device_CreateBuffer(device, &desc, NULL, &pace->pace_mark));

   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   for (i = 0; made && i < RSX_D3D11_PACE_FRAMES; i++)
      made = SUCCEEDED(ID3D11Device_CreateBuffer(device, &desc, NULL, &pace->pace_done[i]));

   query.Query     = D3D11_QUERY_EVENT;
   query.MiscFlags = 0;
   made = made && SUCCEEDED(ID3D11Device_CreateQuery(device, &query, &pace->pace_sent));

   if (!made)
      rsx_d3d11_pace_free(pace);
   return made;
}

void rsx_d3d11_pace_free(struct rsx_d3d11_pace *pace)
{
   unsigned i;

   if (pace->pace_mark)
      ID3D11Buffer_Release(pace->pace_mark);
   for (i = 0; i < RSX_D3D11_PACE_FRAMES; i++)
      if (pace->pace_done[i])
         ID3D11Buffer_Release(pace->pace_done[i]);
   if (pace->pace_sent)
      ID3D11Query_Release(pace->pace_sent);
   memset(pace, 0, sizeof(*pace));
}

static void rsx_d3d11_pace_send(struct rsx_d3d11_pace *pace, ID3D11DeviceContext *context)
{
   ID3D11DeviceContext_End(context, (ID3D11Asynchronous*)pace->pace_sent);
   ID3D11DeviceContext_Flush(context);
   pace->pace_draws = 0;
}

bool rsx_d3d11_pace_draw(struct rsx_d3d11_pace *pace, ID3D11DeviceContext *context)
{
   if (!pace->pace_sent || ++pace->pace_draws % RSX_D3D11_PACE_DRAWS_IDLE)
      return false;

   /* (S_FALSE: the GPU is still at it. Nothing was sent before the first
    * frame's end, and is then not asked about) */
   if (pace->pace_draws < RSX_D3D11_PACE_DRAWS &&
         (!pace->pace_frame || ID3D11DeviceContext_GetData(context, (ID3D11Asynchronous*)pace->pace_sent,
            NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK))
      return false;

   rsx_d3d11_pace_send(pace, context);
   return true;
}

void rsx_d3d11_pace_frame(struct rsx_d3d11_pace *pace, ID3D11DeviceContext *context)
{
   ID3D11Buffer *done;

   if (!pace->pace_sent)
      return;

   done = pace->pace_done[pace->pace_frame % RSX_D3D11_PACE_FRAMES];
   ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)done, (ID3D11Resource*)pace->pace_mark);
   rsx_d3d11_pace_send(pace, context);

   /* The oldest frame's, which the next one's end is copied into */
   if (++pace->pace_frame >= RSX_D3D11_PACE_FRAMES)
   {
      D3D11_MAPPED_SUBRESOURCE map;

      done = pace->pace_done[pace->pace_frame % RSX_D3D11_PACE_FRAMES];
      if (SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource*)done, 0, D3D11_MAP_READ, 0, &map)))
         ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)done, 0);
   }
}

#endif
