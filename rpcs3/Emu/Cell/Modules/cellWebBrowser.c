/* cellWebBrowser, a part of cellSysutil: the console's web browser inside a
 * game, which is not there. It says it is started and ended. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define WEBBROWSER_INITIALIZED 1u
#define WEBBROWSER_SHUT_DOWN   4u

/* The game's function for what becomes of it */
static retro_atomic_int_t s_webbrowser_told;

static void webbrowser_reset(void)
{
   retro_atomic_store_release_int(&s_webbrowser_told, 0);
}

/* args: the game's function, 0 for the one there is then; and what it is
 * told. It has no userdata, which the game would set with
 * cellWebBrowserSetSystemCallbackUsrdata */
static int32_t webbrowser_tell(struct ppu_thread *thread, const uint64_t *args)
{
   uint32_t func = (uint32_t)args[0];
   uint64_t told[2];

   if (!func)
      func = (uint32_t)retro_atomic_load_acquire_int(&s_webbrowser_told);
   told[0] = args[1];
   told[1] = 0;
   if (func)
      hle_guest_call(thread, func, told, 2);
   return 0;
}

static uint64_t cellWebBrowserEstimate2(const struct hle_caller *call)
{
   /* 1 MiB, until there is one that needs it */
   hle_store32(call, HLE_ARG32(call, 1), 1024 * 1024);
   return 0;
}

static uint64_t cellWebBrowserInitialize(const struct hle_caller *call)
{
   uint64_t args[2];
   retro_atomic_store_release_int(&s_webbrowser_told, (int)HLE_ARG32(call, 0));
   args[0] = HLE_ARG32(call, 0);
   args[1] = WEBBROWSER_INITIALIZED;
   hle_sysutil_callback(webbrowser_tell, args, 2);
   return 0;
}

static uint64_t cellWebBrowserShutdown(const struct hle_caller *call)
{
   uint64_t args[2];
   (void)call;
   args[0] = 0;
   args[1] = WEBBROWSER_SHUT_DOWN;
   hle_sysutil_callback(webbrowser_tell, args, 2);
   return 0;
}

static const struct hle_function_info cellWebBrowser_functions[] =
{
   HLE_TODO(cellWebBrowserActivate, ""),
   HLE_TODO(cellWebBrowserConfig, ""),
   HLE_TODO(cellWebBrowserConfig2, "config=*0x%1x, version=%2d"),
   HLE_TODO(cellWebBrowserConfigGetHeapSize, ""),
   HLE_TODO(cellWebBrowserConfigGetHeapSize2, ""),
   HLE_TODO(cellWebBrowserConfigSetCustomExit, ""),
   HLE_TODO(cellWebBrowserConfigSetDisableTabs, ""),
   HLE_TODO(cellWebBrowserConfigSetErrorHook2, ""),
   HLE_TODO(cellWebBrowserConfigSetFullScreen2, "config=*0x%1x, full=%2d"),
   HLE_TODO(cellWebBrowserConfigSetFullVersion2, ""),
   HLE_TODO(cellWebBrowserConfigSetFunction, ""),
   HLE_TODO(cellWebBrowserConfigSetFunction2, "config=*0x%1x, funcset=0x%2x"),
   HLE_TODO(cellWebBrowserConfigSetHeapSize, ""),
   HLE_TODO(cellWebBrowserConfigSetHeapSize2, "config=*0x%1x, size=0x%2x"),
   HLE_TODO(cellWebBrowserConfigSetMimeSet, ""),
   HLE_TODO(cellWebBrowserConfigSetNotifyHook2, "config=*0x%1x, cb=*0x%2x, userdata=*0x%3x"),
   HLE_TODO(cellWebBrowserConfigSetRequestHook2, ""),
   HLE_TODO(cellWebBrowserConfigSetStatusHook2, ""),
   HLE_TODO(cellWebBrowserConfigSetTabCount2, "config=*0x%1x, tab_count=%2d"),
   HLE_TODO(cellWebBrowserConfigSetUnknownMIMETypeHook2, "config=*0x%1x, cb=*0x%2x, userdata=*0x%3x"),
   HLE_TODO(cellWebBrowserConfigSetVersion, ""),
   HLE_TODO(cellWebBrowserConfigSetViewCondition2, "config=*0x%1x, cond=0x%2x"),
   HLE_TODO(cellWebBrowserConfigSetViewRect2, ""),
   HLE_TODO(cellWebBrowserConfigWithVer, ""),
   HLE_TODO(cellWebBrowserCreate, ""),
   HLE_TODO(cellWebBrowserCreate2, ""),
   HLE_TODO(cellWebBrowserCreateRender2, ""),
   HLE_TODO(cellWebBrowserCreateRenderWithRect2, ""),
   HLE_TODO(cellWebBrowserCreateWithConfig, ""),
   HLE_TODO(cellWebBrowserCreateWithConfigFull, ""),
   HLE_TODO(cellWebBrowserCreateWithRect2, ""),
   HLE_TODO(cellWebBrowserDeactivate, ""),
   HLE_TODO(cellWebBrowserDestroy, ""),
   HLE_TODO(cellWebBrowserDestroy2, ""),
   HLE_TODO(cellWebBrowserEstimate, ""),
   HLE_FUNC(cellWebBrowserEstimate2, "config=*0x%1x, memSize=*0x%2x", HLE_LOG_WARNING),
   HLE_TODO(cellWebBrowserGetUsrdataOnGameExit, "ptr=*0x%1x"),
   HLE_FUNC(cellWebBrowserInitialize, "system_cb=*0x%1x, container=0x%2x", HLE_LOG_TODO),
   HLE_TODO(cellWebBrowserNavigate2, ""),
   HLE_TODO(cellWebBrowserSetLocalContentsAdditionalTitleID, ""),
   HLE_TODO(cellWebBrowserSetSystemCallbackUsrdata, ""),
   HLE_FUNC_VOID(cellWebBrowserShutdown, "", HLE_LOG_TODO),
   HLE_TODO(cellWebBrowserUpdatePointerDisplayPos2, ""),
   HLE_TODO(cellWebBrowserWakeupWithGameExit, ""),
   HLE_TODO(cellWebComponentCreate, ""),
   HLE_TODO(cellWebComponentCreateAsync, ""),
   HLE_TODO(cellWebComponentDestroy, "")
};

HLE_MODULE_PART_STATE(cellSysutil, cellWebBrowser, cellWebBrowser_functions, webbrowser_reset);
