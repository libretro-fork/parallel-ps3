/* The console's libraries in C that do something (Emu/Cell/Modules), called
 * as a game would, the emulator's part (hle_module.h) being played here:
 * its callbacks run when this says so, its time is a number. C89. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/Cell/hle_module.h"
#include "test_common.h"

extern const struct hle_module_info hle_cellKey2char;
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

static void run_callback(void)
{
   hle_callback_t run = s_callback;
   s_callback = NULL;
   s_calls    = 0;
   TEST_CHECK(run != NULL);
   if (run)
      run(NULL, s_callback_args);
}

static uint64_t call(const struct hle_module_info *library, const char *name, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e)
{
   uint64_t gpr[8];
   struct hle_caller caller;
   uint32_t i;

   memset(gpr, 0, sizeof(gpr));
   gpr[0] = a; gpr[1] = b; gpr[2] = c; gpr[3] = d; gpr[4] = e;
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
