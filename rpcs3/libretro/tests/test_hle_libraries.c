/* The console's libraries in C that do something (Emu/Cell/Modules), called
 * as a game would, the emulator's part (hle_module.h) being played here:
 * its callbacks run when this says so, its time is a number. C89. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/Cell/hle_module.h"
#include "test_common.h"

extern const struct hle_module_info hle_cellAtrac;
extern const struct hle_module_info hle_cellAtracMulti;
extern const struct hle_module_info hle_cellAuthDialogUtility;
extern const struct hle_module_info hle_cellDaisy;
extern const struct hle_module_info hle_cellKey2char;
extern const struct hle_module_info hle_cellPngEnc;
extern const struct hle_module_info hle_cellPrintUtility;
extern const struct hle_module_info hle_cellRudp;
extern const struct hle_module_info hle_cellSailRec;
extern const struct hle_module_info hle_cellStorage;
extern const struct hle_module_info hle_cellSysconfExtUtility;
extern const struct hle_module_info hle_cellSysconfOpen;
extern const struct hle_module_info hle_cellSysutilMisc;
extern const struct hle_module_info hle_cellSysutilNpEula;
extern const struct hle_module_info hle_cellUsbd;
extern const struct hle_module_info hle_cellVideoUpload;
extern const struct hle_module_info hle_sceNpUtil;
extern const struct hle_module_info hle_sys_crashdump;

static uint8_t s_memory[4096];
static uint64_t s_time;

static struct
{
   uint32_t func;
   uint64_t args[HLE_CALL_ARGS];
   unsigned count;
} s_called[8];
static unsigned s_calls;
static int s_pushed;

static hle_callback_t s_callback;
static uint64_t s_callback_args[HLE_CALL_ARGS];

uint64_t hle_guest_call(struct ppu_thread *thread, uint32_t func, const uint64_t *args, unsigned count)
{
   (void)thread;
   s_called[s_calls].func  = func;
   s_called[s_calls].count = count;
   memcpy(s_called[s_calls++].args, args, count * sizeof(*args));
   return 0;
}

uint32_t hle_stack_push(uint32_t size, uint32_t align, uint32_t *taken)
{
   (void)align;
   s_pushed += (int)size;
   *taken    = size;
   return 0xc00;
}

void hle_stack_pop(uint32_t addr, uint32_t taken)
{
   TEST_CHECK(addr == 0xc00);
   s_pushed -= (int)taken;
}

void hle_sysutil_callback(hle_callback_t run, const uint64_t *args, unsigned count)
{
   TEST_CHECK(!s_callback && count <= HLE_CALL_ARGS);
   s_callback = run;
   memcpy(s_callback_args, args, count * sizeof(*args));
}

uint64_t hle_guest_time(void)
{
   return s_time;
}

int32_t hle_license_area(void)
{
   return 2;
}

static void run_callback(void)
{
   hle_callback_t run = s_callback;
   s_callback = NULL;
   s_calls    = 0;
   TEST_CHECK(run != NULL);
   if (run)
      run(NULL, s_callback_args);
}

static uint64_t call7(const struct hle_module_info *library, const char *name, const uint64_t *args)
{
   uint64_t gpr[8];
   struct hle_caller caller;
   uint32_t i;

   memset(gpr, 0, sizeof(gpr));
   memcpy(gpr, args, 7 * sizeof(*args));
   caller.hle_thread = NULL;
   caller.hle_gpr    = gpr;
   caller.hle_fpr    = NULL;
   caller.hle_memory = s_memory;
   for (i = 0; i < library->hle_count; i++)
      if (!strcmp(library->hle_functions[i].hle_name, name))
         return library->hle_functions[i].hle_code ? library->hle_functions[i].hle_code(&caller)
            : HLE_RESULT(library->hle_functions[i].hle_result);
   TEST_CHECK(!"no such function");
   return 0;
}

static uint64_t call(const struct hle_module_info *library, const char *name, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e)
{
   uint64_t args[7];
   args[0] = a; args[1] = b; args[2] = c; args[3] = d; args[4] = e; args[5] = args[6] = 0;
   return call7(library, name, args);
}

static void put32(uint32_t addr, uint32_t value)
{
   s_memory[addr]     = (uint8_t)(value >> 24);
   s_memory[addr + 1] = (uint8_t)(value >> 16);
   s_memory[addr + 2] = (uint8_t)(value >> 8);
   s_memory[addr + 3] = (uint8_t)value;
}

static uint32_t get32(uint32_t addr)
{
   return ((uint32_t)s_memory[addr] << 24) | ((uint32_t)s_memory[addr + 1] << 16) | ((uint32_t)s_memory[addr + 2] << 8) | s_memory[addr + 3];
}

static void atrac(const struct hle_module_info *a, int multi)
{
   char name[64];
   uint64_t args[7];
   uint32_t i;
#define ATRAC(f) (sprintf(name, "cellAtrac%s%s", multi ? "Multi" : "", f), name)

   memset(s_memory, 0xee, sizeof(s_memory));
   memset(args, 0, sizeof(args));
   args[0] = 0x100;
   args[multi ? 6 : 4] = 0x40;
   TEST_CHECK(call7(a, ATRAC("SetDataAndGetMemSize"), args) == 0 && get32(0x40) == 0x1000);
   for (i = 0; i < 512; i++)
      s_memory[0x800 + i] = (uint8_t)(i * 7);
   TEST_CHECK(call(a, ATRAC("CreateDecoder"), 0x100, 0x800, 1000, 50, 0) == 0);
   TEST_CHECK(!memcmp(s_memory + 0x100, s_memory + 0x800, 512) && s_memory[0x300] == 0xee);
   memset(s_memory + 0x100, 0, 512);
   TEST_CHECK(call(a, ATRAC("CreateDecoderExt"), 0x100, 0x800, 1000, 0x900, 0) == 0);
   TEST_CHECK(!memcmp(s_memory + 0x100, s_memory + 0x800, 512));
   TEST_CHECK(call(a, ATRAC("Decode"), 0x100, 0x400, 0x40, 0x44, 0x48) == 0);
   TEST_CHECK(get32(0x40) == 0 && get32(0x44) == 1 && get32(0x48) == 0xffffffffu);
   TEST_CHECK(call(a, ATRAC("GetStreamDataInfo"), 0x100, 0x40, 0x44, 0x48, 0) == 0);
   TEST_CHECK(get32(0x40) == 0x100 && get32(0x44) == 0x1000 && get32(0x48) == 0);
   TEST_CHECK(call(a, ATRAC("GetNextDecodePosition"), 0x100, 0x40, 0, 0, 0) == HLE_RESULT(multi ? 0x80610b31u : 0x80610331u) && get32(0x40) == 0);
   TEST_CHECK(call(a, ATRAC("GetMaxSample"), 0x100, 0x40, 0, 0, 0) == 0 && get32(0x40) == 512);
   TEST_CHECK(call(a, ATRAC("GetBufferInfoForResetting"), 0x100, 5, 0x40, 0, 0) == 0);
   TEST_CHECK(get32(0x40) == 0x100 && get32(0x44) == 0x1000 && !get32(0x48) && !get32(0x4c) && get32(0x50) == 0xeeeeeeeeu);
   TEST_CHECK(call(a, ATRAC("IsSecondBufferNeeded"), 0x100, 0, 0, 0, 0) == 0);
}

/* A config at 0x100, a resource at 0x200, a picture at 0x300 */
static void pngenc(void)
{
   const struct hle_module_info *p = &hle_cellPngEnc;
   const uint64_t wrong = HLE_RESULT(0x80611291u);

   memset(s_memory, 0, sizeof(s_memory));
   p->hle_reset();
   put32(0x100, 1280); put32(0x104, 720); put32(0x108, 8); s_memory[0x10c] = 1; put32(0x110, 0x100);
   TEST_CHECK(call(p, "cellPngEncQueryAttr", 0x100, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(p, "cellPngEncQueryAttr", 0x100, 0x40, 0, 0, 0) == 0);
   TEST_CHECK(get32(0x40) == 0x100 + 0x78200 + 4 * 1280 * 7 + 0x1780 && s_memory[0x44] == 4 && get32(0x48) == 0x270000);
   put32(0x200, 0x900); put32(0x204, get32(0x40)); put32(0x208, 200); put32(0x20c, 100);
   put32(0x300, 1280); put32(0x304, 720); put32(0x30c, 20); put32(0x310, 8); put32(0x318, 0x900);
   /* none is open: no picture is small enough */
   TEST_CHECK(call(p, "cellPngEncEncodePicture", 1, 0x300, 0x400, 0x500, 0) == wrong);
   TEST_CHECK(call(p, "cellPngEncOpen", 0x100, 0x200, 0, 0, 0) == wrong);
   TEST_CHECK(call(p, "cellPngEncOpen", 0x100, 0x200, 0x60, 0, 0) == 0);
   TEST_CHECK(call(p, "cellPngEncEncodePicture", 1, 0x300, 0x400, 0x500, 0) == 0);
   put32(0x300, 1281);
   TEST_CHECK(call(p, "cellPngEncEncodePicture", 1, 0x300, 0x400, 0x500, 0) == wrong);
   put32(0x300, 1280); s_memory[0x314] = 1;
   TEST_CHECK(call(p, "cellPngEncEncodePicture", 1, 0x300, 0x400, 0x500, 0) == wrong);
   put32(0x208, 0x100);
   TEST_CHECK(call(p, "cellPngEncOpen", 0x100, 0x200, 0x60, 0, 0) == wrong);
   /* as a resource with the SPUs' priorities, where that is none */
   TEST_CHECK(call(p, "cellPngEncOpenEx", 0x100, 0x200, 0x60, 0, 0) == 0);
   s_memory[0x217] = 16;
   TEST_CHECK(call(p, "cellPngEncOpenEx", 0x100, 0x200, 0x60, 0, 0) == wrong);
   s_memory[0x217] = 15; put32(0x204, get32(0x40) - 1);
   TEST_CHECK(call(p, "cellPngEncOpenEx", 0x100, 0x200, 0x60, 0, 0) == wrong);
   put32(0x110, 0x80000000u);
   TEST_CHECK(call(p, "cellPngEncQueryAttr", 0x100, 0x40, 0, 0, 0) == wrong);
   TEST_CHECK(call(p, "cellPngEncClose", 0, 0, 0, 0, 0) == wrong && call(p, "cellPngEncClose", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(p, "cellPngEncWaitForOutput", 1, 0, 0, 0, 0) == wrong && call(p, "cellPngEncWaitForOutput", 1, 0x40, 0, 0, 0) == 0);
}

/* Those that tell the game it is done: its function, and its userdata */
static void finished(const struct hle_module_info *library, const char *name, unsigned func, unsigned userdata)
{
   uint64_t args[7];
   unsigned i;
   for (i = 0; i < 7; i++)
      args[i] = 0x10 + i;
   args[func]     = 0x700;
   args[userdata] = 0x123;
   TEST_CHECK(call7(library, name, args) == 0);
   run_callback();
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x700 && s_called[0].count == 2 && !s_called[0].args[0] && s_called[0].args[1] == 0x123);
}

static void keys(void)
{
   const struct hle_module_info *k = &hle_cellKey2char;
   TEST_CHECK(call(k, "cellKey2CharOpen", 0, 0, 0, 0, 0) == HLE_RESULT(0x80121302u));
   TEST_CHECK(call(k, "cellKey2CharOpen", 0x100, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(k, "cellKey2CharClose", 0x100, 0, 0, 0, 0) == HLE_RESULT(0x80121305u));
   s_memory[0x108] = 1;
   TEST_CHECK(call(k, "cellKey2CharOpen", 0x100, 0, 0, 0, 0) == HLE_RESULT(0x80121304u));
   TEST_CHECK(call(k, "cellKey2CharClose", 0x100, 0, 0, 0, 0) == 0);
   /* no key pressed, then one; nowhere for the character */
   TEST_CHECK(call(k, "cellKey2CharGetChar", 0x100, 0x200, 0x300, 0, 0) == HLE_RESULT(0x80121303u));
   s_memory[0x209] = 4;
   TEST_CHECK(call(k, "cellKey2CharGetChar", 0x100, 0x200, 0x300, 0, 0) == 0);
   TEST_CHECK(call(k, "cellKey2CharGetChar", 0x100, 0x200, 0, 0, 0) == HLE_RESULT(0x80121303u));
   TEST_CHECK(call(k, "cellKey2CharSetMode", 0x100, 2, 0, 0, 0) == 0);
   TEST_CHECK(call(k, "cellKey2CharSetMode", 0x100, 3, 0, 0, 0) == HLE_RESULT(0x80121303u));
   TEST_CHECK(call(k, "cellKey2CharSetMode", 0x100, 0xffffffffu, 0, 0, 0) == 0);
   s_memory[0x100] = 255;
   TEST_CHECK(call(k, "cellKey2CharSetMode", 0x100, 2, 0, 0, 0) == HLE_RESULT(0x80121306u));
   TEST_CHECK(call(k, "cellKey2CharSetArrangement", 0x100, 24, 0, 0, 0) == 0);
   TEST_CHECK(call(k, "cellKey2CharSetArrangement", 0x100, 25, 0, 0, 0) == HLE_RESULT(0x80121303u));
   TEST_CHECK(call(k, "cellKey2CharSetArrangement", 0x100, 0xffffffffu, 0, 0, 0) == HLE_RESULT(0x80121303u));
}

static void eula(void)
{
   const struct hle_module_info *e = &hle_cellSysutilNpEula;
   e->hle_reset();
   TEST_CHECK(call(e, "sceNpEulaAbort", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002e502u));
   TEST_CHECK(call(e, "sceNpEulaCheckEulaStatus", 0, 0, 0, 0x500, 7) == HLE_RESULT(0x8002e501u));
   TEST_CHECK(call(e, "sceNpEulaCheckEulaStatus", 0x10, 0, 0, 0x500, 7) == 0);
   TEST_CHECK(call(e, "sceNpEulaCheckEulaStatus", 0x10, 0, 0, 0x500, 7) == HLE_RESULT(0x8002e503u));
   TEST_CHECK(call(e, "sceNpEulaShowCurrentEula", 0x10, 0, 0x500, 7, 0) == HLE_RESULT(0x8002e503u));
   run_callback();
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x500 && s_called[0].count == 4);
   TEST_CHECK(s_called[0].args[0] == 2 && s_called[0].args[1] == 0 && s_called[0].args[2] == 1 && s_called[0].args[3] == 7);
   /* told: it can be asked again, and given up before the answer */
   TEST_CHECK(call(e, "sceNpEulaCheckEulaStatus", 0x10, 0, 0, 0x500, 7) == 0);
   TEST_CHECK(call(e, "sceNpEulaAbort", 0, 0, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(s_called[0].args[0] == 4);
   TEST_CHECK(call(e, "sceNpEulaShowCurrentEula", 0x10, 0, 0x500, 7, 0) == 0);
   /* a game that ends in between leaves nothing to the next */
   TEST_CHECK(call(e, "sceNpEulaCheckEulaStatus", 0x10, 0, 0, 0x500, 7) == 0);
   s_callback = NULL;
   e->hle_reset();
   TEST_CHECK(call(e, "sceNpEulaAbort", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002e502u));
}

static void bandwidth(void)
{
   static const uint8_t speed[8] = { 0x41, 0x97, 0xd7, 0x84, 0, 0, 0, 0 };
   const struct hle_module_info *u = &hle_sceNpUtil;
   u->hle_reset();
   s_time = 0;
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestGetStatus", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002aa01u));
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestAbort", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002aa01u));
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestShutdown", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002aa01u));
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestInitStart", 1000, 4096, 0, 0, 0) == 0);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestInitStart", 1000, 4096, 0, 0, 0) == HLE_RESULT(0x8002aa02u));
   s_time = 100001;
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestGetStatus", 0, 0, 0, 0, 0) == 1);
   s_time = 100002;
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestGetStatus", 0, 0, 0, 0, 0) == 2);
   memset(s_memory + 0x400, 0xee, 32);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestShutdown", 0x400, 0, 0, 0, 0) == 0);
   TEST_CHECK(!memcmp(s_memory + 0x400, speed, 8) && !memcmp(s_memory + 0x408, speed, 8));
   TEST_CHECK(!s_memory[0x410] && !s_memory[0x417] && s_memory[0x418] == 0xee);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestInitStart", 1000, 4096, 0, 0, 0) == 0);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestGetStatus", 0, 0, 0, 0, 0) == 1);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestAbort", 0, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(u, "sceNpUtilBandwidthTestGetStatus", 0, 0, 0, 0, 0) == 2);
}

int main(void)
{
   keys();
   eula();
   bandwidth();

   atrac(&hle_cellAtrac, 0);
   atrac(&hle_cellAtracMulti, 1);
   pngenc();

   finished(&hle_cellSysconfOpen, "cellSysconfOpen", 1, 2);
   finished(&hle_cellStorage, "cellStorageDataImportMove", 4, 6);
   finished(&hle_cellStorage, "cellStorageDataImport", 4, 6);
   finished(&hle_cellStorage, "cellStorageDataExport", 4, 6);
   finished(&hle_cellPrintUtility, "cellPrintLoadAsync", 0, 1);
   finished(&hle_cellPrintUtility, "cellPrintLoadAsync2", 0, 1);
   finished(&hle_cellPrintUtility, "cellPrintUnloadAsync", 0, 1);
   finished(&hle_cellPrintUtility, "cellPrintOpenConfig", 0, 1);
   TEST_CHECK(!strcmp(hle_cellStorage.hle_module_name, "cellSysutil") && !strcmp(hle_cellSysconfOpen.hle_module_name, "cellSysutil"));
   TEST_CHECK(call(&hle_cellSysconfExtUtility, "cellSysconfBtGetDeviceList", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002bb01u));
   TEST_CHECK(call(&hle_cellAuthDialogUtility, "cellAuthDialogOpen", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002d202u));
   TEST_CHECK(call(&hle_cellAuthDialogUtility, "cellAuthDialogOpen", (uint64_t)1 << 32, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(&hle_cellSysutilMisc, "cellSysutilGetLicenseArea", 0, 0, 0, 0, 0) == 2);
   TEST_CHECK(hle_cellDaisy.hle_count == 52 && hle_cellSailRec.hle_count == 58);

   hle_cellRudp.hle_reset();
   TEST_CHECK(call(&hle_cellRudp, "cellRudpEnd", 0, 0, 0, 0, 0) == HLE_RESULT(0x80770001u));
   TEST_CHECK(call(&hle_cellRudp, "cellRudpInit", 0, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(&hle_cellRudp, "cellRudpInit", 0, 0, 0, 0, 0) == HLE_RESULT(0x80770002u));
   TEST_CHECK(call(&hle_cellRudp, "cellRudpSetEventHandler", 0x700, 1, 0, 0, 0) == 0);
   TEST_CHECK(call(&hle_cellRudp, "cellRudpEnd", 0, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(&hle_cellRudp, "cellRudpSetEventHandler", 0x700, 1, 0, 0, 0) == HLE_RESULT(0x80770001u));

   TEST_CHECK(call(&hle_cellVideoUpload, "cellVideoUploadInitialize", 0x10, 0x600, 9, 0, 0) == 0);
   run_callback();
   TEST_CHECK(s_calls == 2 && s_called[0].func == 0x600 && s_called[1].func == 0x600 && !s_pushed);
   TEST_CHECK(s_called[0].args[0] == 1 && s_called[1].args[0] == 2);
   TEST_CHECK(s_called[1].args[1] == 0 && s_called[1].args[2] == 0xc00 && s_called[1].args[3] == 9);

   TEST_CHECK(call(&hle_sys_crashdump, "sys_crash_dump_get_user_log_area", 127, 0x10, 0, 0, 0) == 0);
   TEST_CHECK(call(&hle_sys_crashdump, "sys_crash_dump_get_user_log_area", 128, 0x10, 0, 0, 0) == HLE_RESULT(0x80010002u));
   TEST_CHECK(call(&hle_sys_crashdump, "sys_crash_dump_set_user_log_area", 0, 0, 0, 0, 0) == HLE_RESULT(0x80010002u));
   TEST_CHECK(call(&hle_cellUsbd, "cellUsbdInit", 0, 0, 0, 0, 0) == 0);

   printf("test_hle_libraries: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
