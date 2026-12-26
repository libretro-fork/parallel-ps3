/* The Direct3D 11 renderer's pace (Emu/RSX/D3D11/d3d11_pace.c) on a Direct3D
 * 11 driver, with frames of work that keep the GPU busy longer than it takes
 * to ask for them:
 *
 * - as a frame starts, the one three before it is done: the GPU says so of a
 *   query put at that frame's end, with nothing more sent to it;
 * - what was drawn is sent when there are 256 draws of it at the latest, and
 *   is asked about every 64: never between;
 * - one that could not be made does nothing.
 *
 * Windows only (built and run there, or under wine):
 *   test_d3d11_pace.exe */

#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>

#include "../../Emu/RSX/D3D11/d3d11_pace.h"
#include "test_common.h"

#define FRAMES 40
#define DRAWS  600

int main(void)
{
   static struct rsx_d3d11_pace pace;
   ID3D11Device *device         = NULL;
   ID3D11DeviceContext *context = NULL;
   ID3D11Texture2D *from        = NULL;
   ID3D11Texture2D *to          = NULL;
   ID3D11Query *ends[FRAMES];
   D3D11_TEXTURE2D_DESC desc;
   D3D11_QUERY_DESC query;
   unsigned frame, draw, sent = 0, off_step = 0, longest = 0, since = 0, late = 0, behind = 0;

   if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context)))
   {
      printf("no Direct3D 11 device here\n");
      return 1;
   }

   /* None made: no call does anything */
   memset(&pace, 0, sizeof(pace));
   for (draw = 0; draw < 1000; draw++)
      sent += rsx_d3d11_pace_draw(&pace, context);
   rsx_d3d11_pace_frame(&pace, context);
   TEST_CHECK(!sent);

   memset(&desc, 0, sizeof(desc));
   desc.Width            = 512;
   desc.Height           = 512;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
   desc.SampleDesc.Count = 1;
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &from)));
   TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &to)));
   TEST_CHECK(rsx_d3d11_pace_make(&pace, device));

   query.Query     = D3D11_QUERY_EVENT;
   query.MiscFlags = 0;
   for (frame = 0; frame < FRAMES; frame++)
      TEST_CHECK(SUCCEEDED(ID3D11Device_CreateQuery(device, &query, &ends[frame])));

   for (frame = 0; frame < FRAMES; frame++)
   {
      since = 0;
      for (draw = 0; draw < DRAWS; draw++)
      {
         ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)(draw & 1 ? from : to), (ID3D11Resource*)(draw & 1 ? to : from));
         since++;
         if (rsx_d3d11_pace_draw(&pace, context))
         {
            sent++;
            if (since % RSX_D3D11_PACE_DRAWS_IDLE)
               off_step++;
            since = 0;
         }
         if (since > longest)
            longest = since;
      }

      ID3D11DeviceContext_End(context, (ID3D11Asynchronous*)ends[frame]);
      rsx_d3d11_pace_frame(&pace, context);

      /* (the next frame is frame + 1) */
      if (frame + 1 >= RSX_D3D11_PACE_FRAMES &&
            ID3D11DeviceContext_GetData(context, (ID3D11Asynchronous*)ends[frame + 1 - RSX_D3D11_PACE_FRAMES], NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
         late++;
      if (ID3D11DeviceContext_GetData(context, (ID3D11Asynchronous*)ends[frame], NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
         behind++;
   }

   TEST_CHECK(!late);
   TEST_CHECK(!off_step);
   TEST_CHECK(sent >= FRAMES * (DRAWS / RSX_D3D11_PACE_DRAWS));
   TEST_CHECK(longest < RSX_D3D11_PACE_DRAWS);
   printf("%u frames: sent early %u times, %u ended with the GPU still at it, none more than %u behind\n",
         FRAMES, sent, behind, RSX_D3D11_PACE_FRAMES);

   for (frame = 0; frame < FRAMES; frame++)
      ID3D11Query_Release(ends[frame]);
   rsx_d3d11_pace_free(&pace);
   ID3D11Texture2D_Release(from);
   ID3D11Texture2D_Release(to);
   ID3D11DeviceContext_Release(context);
   ID3D11Device_Release(device);
   if (test_failures)
      return 1;
   printf("PASS: test_d3d11_pace\n");
   return 0;
}
