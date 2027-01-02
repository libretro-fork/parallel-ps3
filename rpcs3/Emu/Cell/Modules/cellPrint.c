/* cellPrint: a printer on the console. There is none; a game is told that
 * all went well. C89. */

#include "../hle_module.h"

static uint64_t print_finish(const struct hle_caller *call)
{
   hle_sysutil_finish(HLE_ARG32(call, 0), HLE_ARG32(call, 1));
   return 0;
}

static const struct hle_function_info cellPrint_functions[] =
{
   HLE_TODO(cellSysutilPrintInit, ""),
   HLE_TODO(cellSysutilPrintShutdown, ""),
   { "cellPrintLoadAsync", "function=*0x%1x, userdata=*0x%2x, param=*0x%3x, container=0x%4x", print_finish, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellPrintLoadAsync2", "function=*0x%1x, userdata=*0x%2x, param=*0x%3x", print_finish, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellPrintUnloadAsync", "function=*0x%1x, userdata=*0x%2x", print_finish, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_TODO(cellPrintGetStatus, "status=*0x%1x"),
   { "cellPrintOpenConfig", "function=*0x%1x, userdata=*0x%2x", print_finish, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_TODO(cellPrintGetPrintableArea, "pixelWidth=*0x%1x, pixelHeight=*0x%2x"),
   HLE_TODO(cellPrintStartJob, "totalPage=0x%1x, colorFormat=0x%2x"),
   HLE_TODO(cellPrintEndJob, ""),
   HLE_TODO(cellPrintCancelJob, ""),
   HLE_TODO(cellPrintStartPage, ""),
   HLE_TODO(cellPrintEndPage, ""),
   HLE_TODO(cellPrintSendBand, "buff=*0x%1x, buffsize=0x%2x, sendsize=*0x%3x")
};

HLE_MODULE(cellPrintUtility, cellPrint_functions);
