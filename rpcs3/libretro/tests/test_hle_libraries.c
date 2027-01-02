/* The console's libraries in C that do something (Emu/Cell/Modules), called
 * as a game would, the emulator's part (hle_module.h) being played here:
 * its callbacks run when this says so, its time is a number. C89. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/Cell/hle_module.h"
#include "../../Emu/Cell/Modules/cellSysutilAvc.h"
#include "../../Emu/Cell/Modules/cellVpost_conv.h"

int cell_ssl_is_initd(void);
#include "test_common.h"

extern const struct hle_module_info hle_cellAtrac;
extern const struct hle_module_info hle_cellAtracMulti;
extern const struct hle_module_info hle_cellAuthDialogUtility;
extern const struct hle_module_info hle_cellDaisy;
extern const struct hle_module_info hle_cellFiber;
extern const struct hle_module_info hle_cellFontFT;
extern const struct hle_module_info hle_cellGameExec;
extern const struct hle_module_info hle_cellKey2char;
extern const struct hle_module_info hle_cellMusicExportUtility;
extern const struct hle_module_info hle_cellPhotoDecodeUtil;
extern const struct hle_module_info hle_cellPhotoUtility;
extern const struct hle_module_info hle_cellPngEnc;
extern const struct hle_module_info hle_cellPrintUtility;
extern const struct hle_module_info hle_cellResc;
extern const struct hle_module_info hle_cellRudp;
extern const struct hle_module_info hle_cellSail;
extern const struct hle_module_info hle_cellSailRec;
extern const struct hle_module_info hle_cellScreenShotUtility;
extern const struct hle_module_info hle_cellSsl;
extern const struct hle_module_info hle_cellStorage;
extern const struct hle_module_info hle_cellSubDisplay;
extern const struct hle_module_info hle_cellSync2;
extern const struct hle_module_info hle_cellSysconfExtUtility;
extern const struct hle_module_info hle_cellSysconfOpen;
extern const struct hle_module_info hle_cellSysutilAvc;
extern const struct hle_module_info hle_cellSysutilAvcExt;
extern const struct hle_module_info hle_cellSysutilMisc;
extern const struct hle_module_info hle_cellSysutilNpEula;
extern const struct hle_module_info hle_cellUsbd;
extern const struct hle_module_info hle_cellVideoExportUtility;
extern const struct hle_module_info hle_cellVideoUpload;
extern const struct hle_module_info hle_cellVpost;
extern const struct hle_module_info hle_cellWebBrowser;
extern const struct hle_module_info hle_sceNpUtil;
extern const struct hle_module_info hle_sceNpSns;
extern const struct hle_module_info hle_sys_crashdump;
extern const struct hle_module_info hle_sys_heap;
extern const struct hle_module_info hle_sys_libc;
extern const struct hle_module_info hle_sys_net;
extern const struct hle_module_info hle_sys_rsxaudio;
extern const struct hle_module_info hle_sys_spinlock;

static uint8_t s_memory[4096];
static uint64_t s_time;
static double s_fpr[13];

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
static hle_callback_text_t s_callback_text;
static char s_callback_said[2048];

/* The files there are, and what was asked of them */
static const char *s_files[4];
static char s_copied_from[2048];
static char s_copied_to[2048];
static char s_removed[2048];
static int s_copy_fails;

static uint32_t s_boot_type;
static const char *s_boot_name;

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

void hle_sysutil_callback_text(hle_callback_text_t run, const uint64_t *args, unsigned count, const char *text)
{
   TEST_CHECK(!s_callback_text && count <= HLE_CALL_ARGS && strlen(text) < sizeof(s_callback_said));
   s_callback_text = run;
   memcpy(s_callback_args, args, count * sizeof(*args));
   strcpy(s_callback_said, text);
}

static uint32_t s_allocated, s_aligned, s_freed;

/* Always at 0xa00, or one after the other from there */
static uint32_t s_alloc_next = 0xa00;
static int s_alloc_bump;

uint32_t hle_memory_alloc(uint32_t size, uint32_t align)
{
   const uint32_t addr = s_alloc_next;
   s_allocated = size;
   s_aligned   = align;
   if (!s_alloc_bump)
      return 0xa00;
   s_alloc_next += (size + 15) & ~15u;
   return addr;
}

void hle_memory_free(uint32_t addr)
{
   s_freed = addr;
}

static unsigned s_sns_handles;
static int s_online;

uint32_t hle_sns_handle_new(void)
{
   return s_sns_handles < 4 ? ++s_sns_handles : 0;
}

int hle_sns_handle_there(uint32_t handle)
{
   return handle <= s_sns_handles;
}

int hle_sns_handle_remove(uint32_t handle)
{
   return handle == s_sns_handles ? (int)s_sns_handles-- : 0;
}

int hle_np_online(void)
{
   return s_online;
}

static struct avc_state s_avc;

struct avc_state *hle_avc_state(void)
{
   return &s_avc;
}

/* cellVpost's conversion: who has one, and what the last was asked */
struct vpost_conv
{
   int conv_there;
};

static struct vpost_conv s_conv[8];
static unsigned s_converted[4];
static const uint8_t *s_converted_from;
static uint8_t *s_converted_to;
static int s_converted_how;

static int convs(void)
{
   int n = 0;
   unsigned i;
   for (i = 0; i < 8; i++)
      n += s_conv[i].conv_there;
   return n;
}

struct vpost_conv *vpost_conv_new(void)
{
   unsigned i;
   for (i = 0; i < 8; i++)
      if (!s_conv[i].conv_there)
      {
         s_conv[i].conv_there = 1;
         return &s_conv[i];
      }
   return NULL;
}

void vpost_conv_free(struct vpost_conv *c)
{
   if (c)
   {
      TEST_CHECK(c->conv_there);
      c->conv_there = 0;
   }
}

bool vpost_conv_exec(struct vpost_conv *c, uint8_t *out, unsigned out_w, unsigned out_h,
      const uint8_t *in, unsigned in_w, unsigned in_h, bool full_range, bool bt709, uint8_t alpha)
{
   TEST_CHECK(c->conv_there);
   s_converted[0] = out_w; s_converted[1] = out_h; s_converted[2] = in_w; s_converted[3] = in_h;
   s_converted_from = in;
   s_converted_to   = out;
   s_converted_how  = (full_range ? 1 : 0) | (bt709 ? 2 : 0) | (alpha << 8);
   return true;
}

int hle_file_exists(const char *path)
{
   unsigned i;
   for (i = 0; i < sizeof(s_files) / sizeof(s_files[0]); i++)
      if (s_files[i] && !strcmp(s_files[i], path))
         return 1;
   return 0;
}

/* A file's size is the length of its path, and its bytes the path's */
int64_t hle_file_size(const char *path)
{
   return hle_file_exists(path) ? (int64_t)strlen(path) : -1;
}

size_t hle_file_read(const char *path, void *to, size_t room)
{
   const size_t size = strlen(path) < room ? strlen(path) : room;
   memcpy(to, path, size);
   return size;
}

static int s_errors_logged;
static int s_warnings_logged;

void hle_log_warning(const char *text)
{
   (void)text;
   s_warnings_logged++;
}

static uint32_t s_pamf_opened[3];

void hle_pamf_reader_open(uint32_t reader, uint32_t pamf, uint64_t size)
{
   s_pamf_opened[0] = reader;
   s_pamf_opened[1] = pamf;
   s_pamf_opened[2] = (uint32_t)size;
}

void hle_log_error(const char *text)
{
   (void)text;
   s_errors_logged++;
}

int hle_file_copy(const char *from, const char *to)
{
   strcpy(s_copied_from, from);
   strcpy(s_copied_to, to);
   return !s_copy_fails;
}

int hle_file_copy_to_photos(const char *from, const char *extension)
{
   return hle_file_copy(from, extension);
}

int hle_file_remove(const char *path)
{
   strcpy(s_removed, path);
   return 1;
}

int hle_image_decode(const char *path, uint32_t width, uint32_t height, uint8_t *to, uint32_t *wide, uint32_t *high)
{
   if (!hle_file_exists(path))
      return 0;
   if (!strstr(path, ".png"))
      return -1;
   TEST_CHECK(width == 640 && height == 480 && to == s_memory + 0xb00);
   *wide = 320;
   *high = 240;
   return 1;
}

uint32_t hle_boot_type(void)
{
   return s_boot_type;
}

size_t hle_boot_directory(char *out, size_t size)
{
   strncpy(out, s_boot_name, size - 1);
   out[size - 1] = 0;
   return strlen(s_boot_name);
}

/* Stopped at the n-th time it is asked */
static int s_stop_at, s_stop_asked;

int hle_thread_stopped(struct ppu_thread *thread)
{
   (void)thread;
   return ++s_stop_asked == s_stop_at;
}

uint32_t hle_thread_tls(struct ppu_thread *thread)
{
   (void)thread;
   return 0x10007030u;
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

static void run_callback_text(void)
{
   hle_callback_text_t run = s_callback_text;
   s_callback_text  = NULL;
   s_calls          = 0;
   s_copied_from[0] = s_copied_to[0] = s_removed[0] = 0;
   TEST_CHECK(run != NULL);
   if (run)
      run(NULL, s_callback_args, s_callback_said);
}

static uint64_t call8(const struct hle_module_info *library, const char *name, const uint64_t *args, uint64_t last)
{
   uint64_t gpr[8];
   struct hle_caller caller;
   uint32_t i;

   memset(gpr, 0, sizeof(gpr));
   memcpy(gpr, args, 7 * sizeof(*args));
   gpr[7] = last;
   caller.hle_thread = NULL;
   caller.hle_gpr    = gpr;
   caller.hle_fpr    = s_fpr;
   caller.hle_memory = s_memory;
   for (i = 0; i < library->hle_count; i++)
      if (!strcmp(library->hle_functions[i].hle_name, name))
      {
         caller.hle_line = &library->hle_functions[i];
         return library->hle_functions[i].hle_code ? library->hle_functions[i].hle_code(&caller)
            : HLE_RESULT(library->hle_functions[i].hle_result);
      }
   TEST_CHECK(!"no such function");
   return 0;
}

static uint64_t call7(const struct hle_module_info *library, const char *name, const uint64_t *args)
{
   return call8(library, name, args, 0);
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

static void put_text(uint32_t addr, const char *text)
{
   strcpy((char*)s_memory + addr, text);
}

/* What the game was told: one number, and its userdata 9 */
static int told(uint64_t what)
{
   return s_calls == 1 && s_called[0].func == 0x700 && s_called[0].count == 2 && s_called[0].args[0] == what && s_called[0].args[1] == 9;
}

/* The directory at 0x100, the file at 0x200 */
static uint64_t export_it(const struct hle_module_info *library, const char *name, const char *directory, const char *file)
{
   put_text(0x100, directory);
   put_text(0x200, file);
   return call(library, name, 0x100, 0x200, 0x300, 0x700, 9);
}

static void exports(void)
{
   static const char *const wrong[][2] = {
      { "/dev_usb000/x", "a.mp3" }, { "/dev_hdd0/../x", "a.mp3" }, { "/dev_hdd0/x", "a b.mp3" }, { "/dev_hdd0/x", "" }, { "", "a.mp3" }
   };
   const struct hle_module_info *m = &hle_cellMusicExportUtility;
   const struct hle_module_info *v = &hle_cellVideoExportUtility;
   const struct hle_module_info *p = &hle_cellPhotoUtility;
   const uint64_t param = HLE_RESULT(0x8002c603u);
   unsigned i;

   m->hle_reset(); v->hle_reset(); p->hle_reset();
   TEST_CHECK(call(m, "cellMusicExportInitialize", 1, 0, 0x700, 9, 0) == param);
   TEST_CHECK(call(m, "cellMusicExportInitialize", 0, 0, 0, 9, 0) == param);
   TEST_CHECK(call(m, "cellMusicExportInitialize", 0, 0, 0x700, 9, 0) == 0);
   run_callback();
   TEST_CHECK(told(0));
   TEST_CHECK(call(m, "cellMusicExportFinalize", 0x700, 9, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(told(0));
   TEST_CHECK(call(m, "cellMusicExportProgress", 0, 9, 0, 0, 0) == param);

   for (i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
      TEST_CHECK(export_it(m, "cellMusicExportFromFile", wrong[i][0], wrong[i][1]) == param && !s_callback_text);
   TEST_CHECK(call(m, "cellMusicExportFromFile", 0x100, 0x200, 0, 0x700, 9) == param);
   TEST_CHECK(call(m, "cellMusicExportFromFile", 0x100, 0x200, 0x300, 0, 9) == param);

   /* to a name that is free, and no longer where it was */
   TEST_CHECK(export_it(m, "cellMusicExportFromFile", "/dev_hdd0/game/X", "a.b.mp3") == 0);
   s_files[0] = "/dev_hdd0/music/a.b.mp3";
   s_files[1] = "/dev_hdd0/music/a.b_0.mp3";
   run_callback_text();
   TEST_CHECK(told(0) && !strcmp(s_copied_from, "/dev_hdd0/game/X/a.b.mp3") && !strcmp(s_copied_to, "/dev_hdd0/music/a.b_1.mp3"));
   TEST_CHECK(!strcmp(s_removed, "/dev_hdd0/game/X/a.b.mp3"));
   TEST_CHECK(call(m, "cellMusicExportProgress", 0x700, 9, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(told(0xffff));

   /* the disc's stays; a name with nothing after a dot */
   s_files[0] = "/dev_hdd0/video/movie";
   s_files[1] = NULL;
   TEST_CHECK(export_it(v, "cellVideoExportFromFile", "/dev_bdvd/PS3_GAME", "movie") == 0);
   run_callback_text();
   TEST_CHECK(told(0) && !strcmp(s_copied_to, "/dev_hdd0/video/movie_0") && !s_removed[0]);
   TEST_CHECK(export_it(v, "cellVideoExportFromFileWithCopy", "/dev_hdd0", "m.mp4") == 0);
   run_callback_text();
   TEST_CHECK(told(0) && !strcmp(s_copied_to, "/dev_hdd0/video/m.mp4") && !s_removed[0]);

   /* one that cannot be copied stays too, and is not done */
   s_copy_fails = 1;
   TEST_CHECK(export_it(v, "cellVideoExportFromFile", "/dev_hdd0", "m.mp4") == 0);
   run_callback_text();
   TEST_CHECK(told(HLE_RESULT(0x8002ca09u)) && !s_removed[0]);
   s_copy_fails = 0;
   TEST_CHECK(call(v, "cellVideoExportProgress", 0x700, 9, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(told(0));

   TEST_CHECK(export_it(p, "cellPhotoExportFromFile", "/dev_hdd1", "p.jpg") == 0);
   run_callback_text();
   TEST_CHECK(told(0) && !strcmp(s_copied_to, ".jpg") && !s_removed[0]);
   TEST_CHECK(export_it(p, "cellPhotoExportFromFileWithCopy", "/dev_hdd0", "p") == 0);
   run_callback_text();
   TEST_CHECK(told(0) && !strcmp(s_copied_to, ".png") && !s_removed[0]);
   /* by its whole path */
   put_text(0x100, "/dev_hdd0/a.b/p");
   {
      uint64_t args[7];
      memset(args, 0, sizeof(args));
      args[0] = 0x100; args[4] = 0x700; args[5] = 9;
      TEST_CHECK(call7(p, "cellPhotoRegistFromFile", args) == 0);
      run_callback_text();
      TEST_CHECK(told(0) && !strcmp(s_copied_to, ".png") && !strcmp(s_removed, "/dev_hdd0/a.b/p"));
      put_text(0x100, "/dev_hdd0/a/");
      TEST_CHECK(call7(p, "cellPhotoRegistFromFile", args) == HLE_RESULT(0x8002c203u));
   }

   /* the longest path there is, and one more */
   memset(s_memory + 0x200, 'a', 1054 - 10);
   put_text(0x100, "/dev_hdd0");
   s_memory[0x200 + 1054 - 10] = 0;
   TEST_CHECK(call(m, "cellMusicExportFromFile", 0x100, 0x200, 0x300, 0x700, 9) == 0);
   run_callback_text();
   TEST_CHECK(told(0) && strlen(s_copied_from) == 1054 && strlen(s_copied_to) == 16 + 1044);
   memset(s_memory + 0x200, 'a', 1055 - 10);
   s_memory[0x200 + 1055 - 10] = 0;
   TEST_CHECK(call(m, "cellMusicExportFromFile", 0x100, 0x200, 0x300, 0x700, 9) == param);
   s_files[0] = NULL;
}

static void photo_decode(void)
{
   const struct hle_module_info *p = &hle_cellPhotoDecodeUtil;

   memset(s_memory, 0, sizeof(s_memory));
   TEST_CHECK(call(p, "cellPhotoDecodeInitialize", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002c903u));
   put_text(0x100, "/dev_hdd0/p"); put_text(0x200, "a.png");
   put32(0x300, 0xb00); put32(0x304, (640u << 16) | 480);
   memset(s_memory + 0x400, 0xee, 16);
   TEST_CHECK(call(p, "cellPhotoDecodeFromFile", 0x100, 0x200, 0x300, 0, 0) == HLE_RESULT(0x8002c903u));
   TEST_CHECK(call(p, "cellPhotoDecodeFromFile", 0x100, 0x200, 0x300, 0x400, 0) == HLE_RESULT(0x8002c904u));
   TEST_CHECK(!get32(0x400) && !get32(0x408) && s_memory[0x40c] == 0xee);
   s_files[0] = "/dev_hdd0/p/a.png";
   s_files[1] = "/dev_hdd0/p/a.txt";
   TEST_CHECK(call(p, "cellPhotoDecodeFromFile", 0x100, 0x200, 0x300, 0x400, 0) == 0 && get32(0x400) == ((320u << 16) | 240));
   put_text(0x200, "a.txt");
   TEST_CHECK(call(p, "cellPhotoDecodeFromFile", 0x100, 0x200, 0x300, 0x400, 0) == HLE_RESULT(0x8002c906u) && !get32(0x400));
   put_text(0x100, "/dev_usb0");
   TEST_CHECK(call(p, "cellPhotoDecodeFromFile", 0x100, 0x200, 0x300, 0x400, 0) == HLE_RESULT(0x8002c904u));
   s_files[0] = s_files[1] = NULL;
}

static void game_exec(void)
{
   const struct hle_module_info *g = &hle_cellGameExec;

   g->hle_reset();
   memset(s_memory, 0xee, sizeof(s_memory));
   s_boot_type = 1;
   TEST_CHECK(call(g, "cellGameSetExitParam", 0x12345678, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(g, "cellGameGetBootGameInfo", 0x40, 0, 0x44, 0, 0) == HLE_RESULT(0x8002cb07u));
   TEST_CHECK(call(g, "cellGameGetBootGameInfo", 0x40, 0x100, 0x44, 0, 0) == 0);
   TEST_CHECK(get32(0x40) == 1 && get32(0x44) == 0x12345678 && s_memory[0x100] == 0xee);
   s_boot_type = 2;
   s_boot_name = "NPUB30000";
   TEST_CHECK(call(g, "cellGameGetBootGameInfo", 0x40, 0x100, 0, 0, 0) == 0);
   TEST_CHECK(get32(0x40) == 2 && !strcmp((char*)s_memory + 0x100, s_boot_name) && s_memory[0x10a] == 0xee);
   s_boot_name = "0123456789012345678901234567890";
   TEST_CHECK(call(g, "cellGameGetBootGameInfo", 0x40, 0x100, 0, 0, 0) == 0 && !s_memory[0x11f] && s_memory[0x120] == 0xee);
   s_boot_name = "01234567890123456789012345678901";
   TEST_CHECK(call(g, "cellGameGetBootGameInfo", 0x40, 0x100, 0, 0, 0) == HLE_RESULT(0x8002ba03u));
   TEST_CHECK(call(g, "cellGameGetHomePath", 0, 0, 0, 0, 0) == HLE_RESULT(0x8002cb07u) && call(g, "cellGameGetHomePath", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(g, "cellGameGetHomeDataImportPath", 1, 0, 0, 0, 0) == HLE_RESULT(0x8002cb08u));
   TEST_CHECK(call(g, "cellGameGetHomeLaunchOptionPath", 1, 0, 0, 0, 0) == HLE_RESULT(0x8002cb07u));
}

static void fonts_and_chat(void)
{
   const struct hle_module_info *f = &hle_cellFontFT;
   const struct hle_module_info *a = &hle_cellSysutilAvcExt;
   const uint64_t wrong = HLE_RESULT(0x8002b705u);
   uint64_t args[7];

   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(f, "cellFontInitLibraryFreeType", 0, 0x40, 0, 0, 0) == HLE_RESULT(0x80540002u) && !get32(0x40));
   TEST_CHECK(call(f, "cellFontInitLibraryFreeType", 1, 0x40, 0, 0, 0) == 0 && get32(0x40) == 0xa00);
   TEST_CHECK(call(f, "cellFontInitLibraryFreeTypeWithRevision", 0, 1, 0x44, 0, 0) == 0 && get32(0x44) == 0xa00);
   call(f, "cellFontFTGetRevisionFlags", 0x48, 0, 0, 0, 0);
   TEST_CHECK(!get32(0x48) && get32(0x4c) == 0x43);

   TEST_CHECK(call(a, "cellSysutilAvcExtInitOptionParam", 100, 0x40, 0, 0, 0) == 0 && get32(0x40) == 100 && !s_memory[0x44] && get32(0x48) == 0);
   TEST_CHECK(call(a, "cellSysutilAvcExtInitOptionParam", 180, 0x40, 0, 0, 0) == 0 && get32(0x48) == 16);
   TEST_CHECK(call(a, "cellSysutilAvcExtInitOptionParam", 99, 0x40, 0, 0, 0) == HLE_RESULT(0x8002b701u));
   memset(args, 0, sizeof(args));
   args[0] = 0x700; args[1] = 9; args[3] = 1; args[4] = args[5] = 1;
   memset(&s_avc, 0, sizeof(s_avc));
   TEST_CHECK(call8(a, "cellSysutilAvcExtLoadAsyncEx", args, 0x60) == wrong);
   args[6] = 0x40;
   TEST_CHECK(call8(a, "cellSysutilAvcExtLoadAsyncEx", args, 0x60) == HLE_RESULT(0x8002b701u));
   put32(0x40, 180);
   s_memory[0x44] = 1;
   TEST_CHECK(call8(a, "cellSysutilAvcExtLoadAsyncEx", args, 0x60) == wrong);
   args[3] = 2;
   TEST_CHECK(call8(a, "cellSysutilAvcExtLoadAsyncEx", args, 0x60) == 0 && get32(0x60) == 0);
   run_callback();
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x700 && s_called[0].args[1] == 1 && s_called[0].args[3] == 9);
   TEST_CHECK(call8(a, "cellSysutilAvcExtLoadAsyncEx", args, 0x60) == HLE_RESULT(0x8002b704u));
   TEST_CHECK(call(a, "cellSysutilAvcExtSetWindowSize", 1, 9, 9, 4, 0) == 0 && call(a, "cellSysutilAvcExtSetWindowSize", 1, 0, 0, 5, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcExtHideWindow", 1, 4, 0, 0, 0) == 0 && call(a, "cellSysutilAvcExtHideWindow", 0, 4, 0, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcExtSetWindowZorder", 1, 3, 0, 0, 0) == 0 && call(a, "cellSysutilAvcExtSetWindowZorder", 1, 4, 0, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcExtGetSurfacePointer", 1, 1, 1, 1, 1) == 0 && call(a, "cellSysutilAvcExtGetSurfacePointer", 1, 1, 1, 1, 0) == wrong);
}

static void sub_display(void)
{
   static const uint32_t psp[12]  = { 1, 1, 1, 1, 1, 480, 272, 2048, 1, 1, 2, 1 };
   static const uint32_t vita[12] = { 3, 1, 1, 1, 3, 864, 480, 864, 0, 0, 2, 0 };
   const struct hle_module_info *d = &hle_cellSubDisplay;
   const uint64_t wrong = HLE_RESULT(0x80029854u);
   const uint64_t none  = HLE_RESULT(0x80029855u);
   unsigned i;

   d->hle_reset();
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(d, "cellSubDisplayGetRequiredMemory", 0, 0, 0, 0, 0) == wrong);
   for (i = 0; i < 12; i++)
      put32(0x100 + i * 4, psp[i]);
   TEST_CHECK(call(d, "cellSubDisplayGetRequiredMemory", 0x100, 0, 0, 0, 0) == 8 << 20);
   put32(0x100, 2);
   TEST_CHECK(call(d, "cellSubDisplayGetRequiredMemory", 0x100, 0, 0, 0, 0) == 10 << 20);
   /* each of them off by some */
   for (i = 0; i < 12; i++)
   {
      put32(0x100 + i * 4, i == 4 ? 3 : 0xffffffffu);
      TEST_CHECK(call(d, "cellSubDisplayGetRequiredMemory", 0x100, 0, 0, 0, 0) == wrong);
      put32(0x100 + i * 4, psp[i]);
   }
   for (i = 0; i < 12; i++)
      put32(0x100 + i * 4, vita[i]);
   TEST_CHECK(call(d, "cellSubDisplayGetRequiredMemory", 0x100, 0, 0, 0, 0) == 10 << 20);
   TEST_CHECK(call(d, "cellSubDisplayGetTouchInfo", 0, 0x200, 0x40, 0, 0) == HLE_RESULT(0x80029856u));
   TEST_CHECK(call(d, "cellSubDisplayEnd", 0, 0, 0, 0, 0) == none);
   TEST_CHECK(call(d, "cellSubDisplayInit", 0x100, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(d, "cellSubDisplayInit", 0x100, 0x700, 0, 0, 0) == HLE_RESULT(0x80029813u));
   TEST_CHECK(call(d, "cellSubDisplayInit", 0x100, 0x700, 0, 0, 0) == none);
   TEST_CHECK(call(d, "cellSubDisplayStart", 0, 0, 0, 0, 0) == none);
   put32(0x40, 7);
   TEST_CHECK(call(d, "cellSubDisplayGetTouchInfo", 0, 0x200, 0x40, 0, 0) == 0 && get32(0x40) == 6 && !s_memory[0x223] && s_memory[0x224] == 0xee);
   put32(0x40, 0xffffffffu);
   TEST_CHECK(call(d, "cellSubDisplayGetTouchInfo", 0, 0x300, 0x40, 0, 0) == 0 && s_memory[0x300] == 0xee);
   TEST_CHECK(call(d, "cellSubDisplayEnd", 0, 0, 0, 0, 0) == 0 && call(d, "cellSubDisplayEnd", 0, 0, 0, 0, 0) == none);
}

static void browser(void)
{
   const struct hle_module_info *b = &hle_cellWebBrowser;

   b->hle_reset();
   TEST_CHECK(b->hle_count == 47 && !strcmp(b->hle_module_name, "cellSysutil"));
   /* ended without having been started: there is nobody to tell */
   call(b, "cellWebBrowserShutdown", 0, 0, 0, 0, 0);
   run_callback();
   TEST_CHECK(!s_calls);
   TEST_CHECK(call(b, "cellWebBrowserInitialize", 0x700, 0, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x700 && s_called[0].args[0] == 1 && !s_called[0].args[1]);
   call(b, "cellWebBrowserShutdown", 0, 0, 0, 0, 0);
   run_callback();
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x700 && s_called[0].args[0] == 4);
   TEST_CHECK(call(b, "cellWebBrowserEstimate2", 1, 0x40, 0, 0, 0) == 0 && get32(0x40) == 1 << 20);
}

static void resc(void)
{
   const struct hle_module_info *r = &hle_cellResc;
   const uint64_t none  = HLE_RESULT(0x80210301u);
   const uint64_t again = HLE_RESULT(0x80210302u);
   const uint64_t wrong = HLE_RESULT(0x80210304u);
   const uint64_t mixed = HLE_RESULT(0x80210307u);

   r->hle_reset();
   memset(s_memory, 0, sizeof(s_memory));
   s_fpr[0] = 1.0; s_fpr[1] = 1.0;
   TEST_CHECK(call(r, "cellRescSetDisplayMode", 1, 0, 0, 0, 0) == none && call(r, "cellRescAdjustAspectRatio", 0, 0, 0, 0, 0) == none);
   TEST_CHECK(call(r, "cellRescCreateInterlaceTable", 1, 0, 1, 1, 0) == mixed);
   put32(0x100, 29); put32(0x108, 6); put32(0x110, 3); put32(0x118, 1);
   TEST_CHECK(call(r, "cellRescInit", 0, 0, 0, 0, 0) == wrong && call(r, "cellRescInit", 0x100, 0, 0, 0, 0) == wrong);
   put32(0x100, 28);
   TEST_CHECK(call(r, "cellRescInit", 0x100, 0, 0, 0, 0) == 0 && call(r, "cellRescInit", 0x100, 0, 0, 0, 0) == again);
   TEST_CHECK(call(r, "cellRescSetDisplayMode", 1, 0, 0, 0, 0) == wrong && call(r, "cellRescSetDisplayMode", 2, 0, 0, 0, 0) == mixed);
   TEST_CHECK(call(r, "cellRescSetDisplayMode", 4, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(r, "cellRescCreateInterlaceTable", 1, 0, 1, 1, 0) == 0 && call(r, "cellRescCreateInterlaceTable", 1, 0, 2, 1, 0) == wrong);
   TEST_CHECK(call(r, "cellRescCreateInterlaceTable", 1, 0, 1, 0, 0) == wrong);
   TEST_CHECK(call(r, "cellRescAdjustAspectRatio", 0, 0, 0, 0, 0) == 0 && call(r, "cellRescSetPalInterpolateDropFlexRatio", 0, 0, 0, 0, 0) == 0);
   s_fpr[0] = 2.5;
   TEST_CHECK(call(r, "cellRescAdjustAspectRatio", 0, 0, 0, 0, 0) == wrong && call(r, "cellRescSetPalInterpolateDropFlexRatio", 0, 0, 0, 0, 0) == wrong);
   s_fpr[0] = 0.0;
   TEST_CHECK(call(r, "cellRescCreateInterlaceTable", 1, 0, 1, 1, 0) == wrong);
   TEST_CHECK(call(r, "cellRescGetNumColorBuffers", 2, 4, 0, 0, 0) == 6 && call(r, "cellRescGetNumColorBuffers", 2, 5, 0, 0, 0) == 2);
   TEST_CHECK(call(r, "cellRescGetNumColorBuffers", 2, 1, 0, 0, 0) == 3 && call(r, "cellRescGetNumColorBuffers", 1, 2, 0, 0, 0) == 2);
   TEST_CHECK(call(r, "cellRescGetNumColorBuffers", 2, 0, 1, 0, 0) == wrong && call(r, "cellRescGetNumColorBuffers", 2, 0, 0, 0, 0) == 2);
   put32(0x208, (1280u << 16) | 4096);
   TEST_CHECK(call(r, "cellRescSetSrc", 7, 0x200, 0, 0, 0) == 0 && call(r, "cellRescSetSrc", 8, 0x200, 0, 0, 0) == wrong);
   put32(0x208, (1280u << 16) | 4097);
   TEST_CHECK(call(r, "cellRescSetSrc", 7, 0x200, 0, 0, 0) == wrong);
   TEST_CHECK(call(r, "cellRescSetConvertAndFlip", 0, 7, 0, 0, 0) == 0 && call(r, "cellRescSetConvertAndFlip", 0, 8, 0, 0, 0) == wrong);
   TEST_CHECK(call(r, "cellRescSetBufferAddress", 0x80, 4, 0x40, 0, 0) == 0 && call(r, "cellRescSetBufferAddress", 0x80, 4, 0x20, 0, 0) == HLE_RESULT(0x80210303u));
   call(r, "cellRescExit", 0, 0, 0, 0, 0);
   TEST_CHECK(call(r, "cellRescGetBufferSize", 0, 0, 0, 0, 0) == none);
   /* PAL at the television's own pace, and then not */
   put32(0x110, 5);
   TEST_CHECK(call(r, "cellRescInit", 0x100, 0, 0, 0, 0) == 0 && call(r, "cellRescSetDisplayMode", 2, 0, 0, 0, 0) == 0);
   call(r, "cellRescExit", 0, 0, 0, 0, 0);
   put32(0x118, 0);
   TEST_CHECK(call(r, "cellRescInit", 0x100, 0, 0, 0, 0) == 0 && call(r, "cellRescSetDisplayMode", 2, 0, 0, 0, 0) == mixed);
}

/* What the game was told of a request */
static int chatted(uint32_t request, uint32_t done)
{
   return s_calls == 1 && s_called[0].func == 0x700 && s_called[0].count == 4 && s_called[0].args[0] == request
      && s_called[0].args[1] == done && !s_called[0].args[2] && s_called[0].args[3] == 9;
}

static void chat(void)
{
   const struct hle_module_info *a = &hle_cellSysutilAvc;
   const uint64_t wrong = HLE_RESULT(0x8002b705u);
   uint64_t args[7];

   memset(&s_avc, 0, sizeof(s_avc));
   memset(args, 0, sizeof(args));
   TEST_CHECK(!strcmp(a->hle_module_name, "cellSysutil") && a->hle_count == 20);
   args[0] = 0x700; args[1] = 9; args[3] = 1; args[4] = 1; args[5] = 1; args[6] = 0x40;
   args[3] = 3;
   TEST_CHECK(call7(a, "cellSysutilAvcLoadAsync", args) == wrong);
   args[3] = 1; args[5] = 2;
   TEST_CHECK(call7(a, "cellSysutilAvcLoadAsync", args) == wrong);
   args[5] = 1;
   /* asked before it is there: the request has its number, and nobody is told */
   TEST_CHECK(call(a, "cellSysutilAvcByeRequest", 0x44, 0, 0, 0, 0) == 0 && get32(0x44) == 0);
   run_callback();
   TEST_CHECK(!s_calls);
   TEST_CHECK(call7(a, "cellSysutilAvcLoadAsync", args) == 0 && get32(0x40) == 1);
   run_callback();
   TEST_CHECK(chatted(1, 1));
   TEST_CHECK(call7(a, "cellSysutilAvcLoadAsync", args) == HLE_RESULT(0x8002b704u));
   TEST_CHECK(call(a, "cellSysutilAvcJoinRequest", 1, 0, 0x44, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcJoinRequest", 1, 2, 0x44, 0, 0) == 0 && get32(0x44) == 2);
   run_callback();
   TEST_CHECK(chatted(2, 5));
   put32(0x48, 5);
   TEST_CHECK(call(a, "cellSysutilAvcEnumPlayers", 1, 0x48, 0, 0, 0) == 0 && get32(0x48) == 5);
   TEST_CHECK(call(a, "cellSysutilAvcEnumPlayers", 0, 0x48, 0, 0, 0) == 0 && get32(0x48) == 0);
   TEST_CHECK(call(a, "cellSysutilAvcEnumPlayers", 1, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcSetSpeakerVolumeLevel", 10, 0, 0, 0, 0) == 0 && call(a, "cellSysutilAvcSetSpeakerVolumeLevel", 0xffffffffu, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcSetLayoutMode", 3, 0, 0, 0, 0) == 0 && call(a, "cellSysutilAvcSetLayoutMode", 4, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(a, "cellSysutilAvcGetAttribute", 1, 0, 0, 0, 0) == wrong && call(a, "cellSysutilAvcGetShowStatus", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(a, "cellSysutilAvcUnloadAsync", 0x44, 0, 0, 0, 0) == 0);
   run_callback();
   TEST_CHECK(chatted(3, 3));
   /* and is gone */
   TEST_CHECK(call7(a, "cellSysutilAvcLoadAsync", args) == 0);
   run_callback();
   TEST_CHECK(chatted(4, 1));
}

static void vpost(void)
{
   const struct hle_module_info *v = &hle_cellVpost;
   unsigned i;

   v->hle_reset();
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(v, "cellVpostQueryAttr", 1, 0x40, 0, 0, 0) == 0);
   TEST_CHECK(get32(0x40) == 4 << 20 && get32(0x44) == 0x00eeeeeeu && get32(0x48) == 0x260000 && get32(0x4c) == 0x280000);
   TEST_CHECK(call(v, "cellVpostExec", 1, 0x800, 0x100, 0x900, 0x200) == HLE_RESULT(0x806104a1u));
   TEST_CHECK(call(v, "cellVpostOpen", 1, 1, 0x40, 0, 0) == 0 && get32(0x40) == 1 && convs() == 1);
   TEST_CHECK(call(v, "cellVpostOpenEx", 1, 1, 0x40, 0, 0) == 0 && get32(0x40) == 2 && convs() == 2);
   for (i = 0; i < 24; i++)
      put32(0x100 + i * 4, 100 + i);
   put32(0x100 + 24, 1); put32(0x100 + 28, 1); s_memory[0x100 + 72] = 0x80;
   TEST_CHECK(call(v, "cellVpostExec", 1, 0x800, 0x100, 0x900, 0x200) == 0);
   TEST_CHECK(s_converted[2] == 103 && s_converted[3] == 104 && s_converted[0] == 112 && s_converted[1] == 113);
   TEST_CHECK(s_converted_from == s_memory + 0x800 && s_converted_to == s_memory + 0x900 && s_converted_how == (2 | (0x80 << 8)));
   {
      static const uint32_t info[22] = { 103, 104, 0, 0, 0, 105, 0, 1, 1, 112, 113, 0, 0, 0, 105, 0, 1, 1, 120, 121, 0, 0 };
      for (i = 0; i < 22; i++)
         TEST_CHECK(get32(0x200 + i * 4) == info[i]);
      TEST_CHECK(get32(0x258) == 0xeeeeeeeeu);
   }
   TEST_CHECK(call(v, "cellVpostClose", 1, 0, 0, 0, 0) == 0 && convs() == 1);
   TEST_CHECK(call(v, "cellVpostClose", 1, 0, 0, 0, 0) == HLE_RESULT(0x80610471u) && call(v, "cellVpostClose", 1024, 0, 0, 0, 0) == HLE_RESULT(0x80610471u));
   /* not the number that was just closed */
   TEST_CHECK(call(v, "cellVpostOpen", 1, 1, 0x40, 0, 0) == 0 && get32(0x40) == 3);
   /* a game that ends with them open */
   v->hle_reset();
   TEST_CHECK(convs() == 0);
   TEST_CHECK(call(v, "cellVpostOpen", 1, 1, 0x40, 0, 0) == 0 && get32(0x40) == 1);
   v->hle_reset();
}

static void heaps(void)
{
   const struct hle_module_info *h = &hle_sys_heap;
   unsigned i;

   h->hle_reset();
   TEST_CHECK(!strcmp(h->hle_module_name, "sysPrxForUser"));
   for (i = 1; i <= 1023; i++)
      TEST_CHECK(call(h, "_sys_heap_create_heap", 0, 0, 0, 0, 0) == i);
   TEST_CHECK(call(h, "_sys_heap_create_heap", 0, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(h, "_sys_heap_delete_heap", 77, 0, 0, 0, 0) == 0 && call(h, "_sys_heap_delete_heap", 77, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(h, "_sys_heap_create_heap", 0, 0, 0, 0, 0) == 77);
   TEST_CHECK(call(h, "_sys_heap_malloc", 1, 100, 0, 0, 0) == 0xa00 && s_allocated == 100 && s_aligned == 0x10000);
   TEST_CHECK(call(h, "_sys_heap_memalign", 1, 0x100000, 200, 0, 0) == 0xa00 && s_allocated == 200 && s_aligned == 0x100000);
   TEST_CHECK(call(h, "_sys_heap_memalign", 1, 16, 200, 0, 0) == 0xa00 && s_aligned == 0x10000);
   TEST_CHECK(call(h, "_sys_heap_free", 1, 0xa00, 0, 0, 0) == 0 && s_freed == 0xa00);
}

static void facebook(void)
{
   const struct hle_module_info *f = &hle_sceNpSns;
   const uint64_t none    = HLE_RESULT(0x80024512u);
   const uint64_t wrong   = HLE_RESULT(0x80024503u);
   const uint64_t unknown = HLE_RESULT(0x80024514u);
   unsigned i;

   f->hle_reset();
   memset(s_memory, 0, sizeof(s_memory));
   TEST_CHECK(call(f, "sceNpSnsFbTerm", 0, 0, 0, 0, 0) == none && call(f, "sceNpSnsFbCreateHandle", 0x40, 0, 0, 0, 0) == none);
   TEST_CHECK(call(f, "sceNpSnsFbInit", 0, 0, 0, 0, 0) == wrong && call(f, "sceNpSnsFbInit", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(f, "sceNpSnsFbInit", 1, 0, 0, 0, 0) == HLE_RESULT(0x80024511u));
   for (i = 1; i <= 4; i++)
      TEST_CHECK(call(f, "sceNpSnsFbCreateHandle", 0x40, 0, 0, 0, 0) == 0 && get32(0x40) == i);
   TEST_CHECK(call(f, "sceNpSnsFbCreateHandle", 0x40, 0, 0, 0, 0) == HLE_RESULT(0x80024513u) && get32(0x40) == 0);
   TEST_CHECK(call(f, "sceNpSnsFbDestroyHandle", 4, 0, 0, 0, 0) == 0 && call(f, "sceNpSnsFbDestroyHandle", 4, 0, 0, 0, 0) == unknown);
   TEST_CHECK(call(f, "sceNpSnsFbDestroyHandle", 5, 0, 0, 0, 0) == wrong && call(f, "sceNpSnsFbAbortHandle", 0, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(f, "sceNpSnsFbStreamPublish", 4, 0, 0, 0, 0) == unknown && call(f, "sceNpSnsFbLoadThrottle", 3, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(f, "sceNpSnsFbGetAccessToken", 1, 0x100, 0x200, 0, 0) == wrong);
   s_memory[0x107] = 1;
   TEST_CHECK(call(f, "sceNpSnsFbGetAccessToken", 1, 0x100, 0x200, 0, 0) == HLE_RESULT(0x80024502u));
   s_online = 1;
   TEST_CHECK(call(f, "sceNpSnsFbGetLongAccessToken", 1, 0x100, 0x200, 0, 0) == 0 && call(f, "sceNpSnsFbGetLongAccessToken", 4, 0x100, 0x200, 0, 0) == unknown);
   TEST_CHECK(call(f, "sceNpSnsFbTerm", 0, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(f, "sceNpSnsFbCheckConfig", 0, 0, 0, 0, 0) == none && call(f, "sceNpSnsFbCheckThrottle", 0, 0, 0, 0, 0) == wrong);
}

static void small_ones(void)
{
   const struct hle_module_info *c = &hle_sys_libc;
   const struct hle_module_info *l = &hle_sys_spinlock;
   const struct hle_module_info *s = &hle_cellScreenShotUtility;
   const uint64_t wrong = HLE_RESULT(0x8002d102u);

   memset(s_memory, 0, sizeof(s_memory));
   strcpy((char*)s_memory + 0x100, "abcdefgh");
   TEST_CHECK(call(c, "memcpy", 0x200, 0x100, 9, 0, 0) == 0x200 && !strcmp((char*)s_memory + 0x200, "abcdefgh"));
   TEST_CHECK(call(c, "memmove", 0x102, 0x100, 6, 0, 0) == 0x102 && !strcmp((char*)s_memory + 0x100, "ababcdef"));
   TEST_CHECK(call(c, "memset", 0x200, 0x17a, 4, 0, 0) == 0x200 && !strcmp((char*)s_memory + 0x200, "zzzzefgh"));
   TEST_CHECK(call(c, "memcmp", 0x100, 0x100, 8, 0, 0) == 0 && call(c, "memcmp", 0x100, 0x200, 8, 0, 0) >> 31 == 1);
   TEST_CHECK(call(c, "memcmp", 0x200, 0x100, 8, 0, 0) - 1 < 0x7fffffffu);

   TEST_CHECK(hle_sys_rsxaudio.hle_count == 9 && !strcmp(hle_sys_rsxaudio.hle_module_name, "sysPrxForUser"));

   put32(0x300, 5);
   call(l, "sys_spinlock_initialize", 0x300, 0, 0, 0, 0);
   TEST_CHECK(get32(0x300) == 0);
   TEST_CHECK(call(l, "sys_spinlock_trylock", 0x300, 0, 0, 0, 0) == 0 && get32(0x300) == 0xabadcafeu);
   TEST_CHECK(call(l, "sys_spinlock_trylock", 0x300, 0, 0, 0, 0) == HLE_RESULT(0x8001000au));
   /* held by another: round until the thread is stopped, the word as it was */
   s_stop_asked = 0; s_stop_at = 1000;
   call(l, "sys_spinlock_lock", 0x300, 0, 0, 0, 0);
   TEST_CHECK(s_stop_asked == 1000 && get32(0x300) == 0xabadcafeu);
   call(l, "sys_spinlock_unlock", 0x300, 0, 0, 0, 0);
   TEST_CHECK(get32(0x300) == 0);
   s_stop_asked = 0;
   TEST_CHECK(call(l, "sys_spinlock_lock", 0x300, 0, 0, 0, 0) == 0 && !s_stop_asked && get32(0x300) == 0xabadcafeu);
   /* a game's own way of holding it counts */
   put32(0x300, 1);
   TEST_CHECK(call(l, "sys_spinlock_trylock", 0x300, 0, 0, 0, 0) == HLE_RESULT(0x8001000au) && get32(0x300) == 1);

   memset(s_memory, 'x', sizeof(s_memory));
   TEST_CHECK(call(s, "cellScreenShotSetParameter", 0, 0, 0, 0, 0) == wrong);
   put32(0x100, 0x200); put32(0x104, 0); put32(0x108, 0x400);
   s_memory[0x200 + 64] = 0; s_memory[0x400 + 1023] = 0;
   TEST_CHECK(call(s, "cellScreenShotSetParameter", 0x100, 0, 0, 0, 0) == wrong);
   s_memory[0x200 + 63] = 0;
   TEST_CHECK(call(s, "cellScreenShotSetParameter", 0x100, 0, 0, 0, 0) == 0);
   s_memory[0x400 + 1023] = 'x';
   TEST_CHECK(call(s, "cellScreenShotSetParameter", 0x100, 0, 0, 0, 0) == wrong);
   put_text(0x200, "/dev_hdd0/game");
   TEST_CHECK(call(s, "cellScreenShotSetOverlayImage", 0x200, 0x400, 0, 0, 0) == 0 && call(s, "cellScreenShotSetOverlayImage", 0x200, 0, 0, 0, 0) == wrong);
   put_text(0x200, "/host_root/x");
   TEST_CHECK(call(s, "cellScreenShotSetOverlayImage", 0x200, 0x400, 0, 0, 0) == 0);
   put_text(0x200, "/dev_usb000");
   TEST_CHECK(call(s, "cellScreenShotSetOverlayImage", 0x200, 0x400, 0, 0, 0) == wrong);
   TEST_CHECK(call(s, "cellScreenShotEnable", 0, 0, 0, 0, 0) == 0 && call(s, "cellScreenShotDisable", 0, 0, 0, 0, 0) == 0);
}

static void fibers(void)
{
   const struct hle_module_info *f = &hle_cellFiber;
   const uint64_t none    = HLE_RESULT(0x80760011u);
   const uint64_t crooked = HLE_RESULT(0x80760010u);
   const uint64_t wrong   = HLE_RESULT(0x80760002u);
   uint64_t args[7];

   TEST_CHECK(f->hle_count == 47);
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(f, "_cellFiberPpuSchedulerAttributeInitialize", 0, 1, 0, 0, 0) == none);
   TEST_CHECK(call(f, "_cellFiberPpuSchedulerAttributeInitialize", 0x104, 1, 0, 0, 0) == crooked && s_memory[0x104] == 0xee);
   TEST_CHECK(call(f, "_cellFiberPpuSchedulerAttributeInitialize", 0x108, 1, 0, 0, 0) == 0);
   TEST_CHECK(!s_memory[0x108] && !s_memory[0x108 + 255] && s_memory[0x107] == 0xee && s_memory[0x108 + 256] == 0xee);
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(f, "_cellFiberPpuContextAttributeInitialize", 0x108, 1, 0, 0, 0) == 0 && !s_memory[0x108 + 127] && s_memory[0x108 + 128] == 0xee);
   TEST_CHECK(call(f, "_cellFiberPpuUtilWorkerControlAttributeInitialize", 0x400, 1, 0, 0, 0) == 0 && !s_memory[0x400 + 383] && s_memory[0x400 + 384] == 0xee);
   TEST_CHECK(call(f, "cellFiberPpuInitializeScheduler", 0x100, 0, 0, 0, 0) == 0 && call(f, "cellFiberPpuInitializeScheduler", 0x140, 0, 0, 0, 0) == crooked);
   TEST_CHECK(call(f, "cellFiberPpuContextFinalize", 0x110, 0, 0, 0, 0) == 0 && call(f, "cellFiberPpuContextFinalize", 0x108, 0, 0, 0, 0) == crooked);
   /* what is missing is said before what is crooked */
   TEST_CHECK(call(f, "cellFiberPpuHasRunnableFiber", 0x140, 0, 0, 0, 0) == none && call(f, "cellFiberPpuHasRunnableFiber", 0x140, 1, 0, 0, 0) == crooked);
   TEST_CHECK(call(f, "cellFiberPpuSelf", 0, 0, 0, 0, 0) == 0 && call(f, "cellFiberPpuSetPriority", 3, 0, 0, 0, 0) == 0 && call(f, "cellFiberPpuSetPriority", 4, 0, 0, 0, 0) == wrong);
   TEST_CHECK(call(f, "cellFiberPpuContextRunScheduler", 1, 0, 0, 0, 0) == none && call(f, "cellFiberPpuContextRunScheduler", 1, 0, 0, 1, 0) == 0);
   /* scheduler, fiber, entry, its argument, priority, stack */
   args[0] = 0x100; args[1] = 0x180; args[2] = 1; args[3] = 0; args[4] = 3; args[5] = 1; args[6] = 0;
   TEST_CHECK(call7(f, "cellFiberPpuCreateFiber", args) == 0);
   args[4] = 4;
   TEST_CHECK(call7(f, "cellFiberPpuCreateFiber", args) == wrong);
   args[1] = 0x1c0;
   TEST_CHECK(call7(f, "cellFiberPpuCreateFiber", args) == crooked);
   args[5] = 0;
   TEST_CHECK(call7(f, "cellFiberPpuCreateFiber", args) == none);
   args[5] = 1; args[3] = 0; args[1] = 0x180; args[4] = 0; args[2] = 0;
   TEST_CHECK(call7(f, "cellFiberPpuCreateFiber", args) == none);
}

static void sync2(void)
{
   const struct hle_module_info *y = &hle_cellSync2;
   const uint64_t none  = HLE_RESULT(0x80410c11u);
   const uint64_t wrong = HLE_RESULT(0x80410c02u);

   TEST_CHECK(y->hle_count == 32);
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(y, "_cellSync2MutexAttributeInitialize", 0, 7, 0, 0, 0) == none);
   TEST_CHECK(call(y, "_cellSync2MutexAttributeInitialize", 0x100, 7, 0, 0, 0) == 0);
   TEST_CHECK(get32(0x100) == 7 && get32(0x104) == 0x010f000fu && !s_memory[0x108] && s_memory[0x109] == 0xee);
   TEST_CHECK(!strcmp((char*)s_memory + 0x10a, "CellSync2Mutex") && !s_memory[0x10a + 31] && s_memory[0x10a + 32] == 0xee);
   TEST_CHECK(call(y, "cellSync2MutexEstimateBufferSize", 0x100, 0, 0, 0, 0) == none && call(y, "cellSync2MutexEstimateBufferSize", 0x100, 1, 0, 0, 0) == 0);
   TEST_CHECK(call(y, "cellSync2MutexInitialize", 0x80, 0, 0x100, 0, 0) == none && call(y, "cellSync2MutexInitialize", 0x80, 1, 0x100, 0, 0) == 0);
   s_memory[0x106] = 0x80; s_memory[0x107] = 1;
   TEST_CHECK(call(y, "cellSync2MutexInitialize", 0x80, 1, 0x100, 0, 0) == wrong && call(y, "cellSync2MutexEstimateBufferSize", 0x100, 1, 0, 0, 0) == wrong);
   s_memory[0x106] = 0; s_memory[0x107] = 0;
   TEST_CHECK(call(y, "cellSync2MutexInitialize", 0x80, 0, 0x100, 0, 0) == 0);

   TEST_CHECK(call(y, "_cellSync2CondAttributeInitialize", 0x200, 7, 0, 0, 0) == 0 && get32(0x204) == 0x000f4365u && !strcmp((char*)s_memory + 0x206, "CellSync2Cond"));
   TEST_CHECK(call(y, "cellSync2CondInitialize", 1, 1, 1, 0x200, 0) == 0 && call(y, "cellSync2CondInitialize", 1, 1, 0, 0x200, 0) == none);
   s_memory[0x205] = 0;
   TEST_CHECK(call(y, "cellSync2CondInitialize", 1, 1, 1, 0x200, 0) == wrong && call(y, "cellSync2CondEstimateBufferSize", 0x200, 1, 0, 0, 0) == wrong);

   TEST_CHECK(call(y, "_cellSync2SemaphoreAttributeInitialize", 0x300, 7, 0, 0, 0) == 0 && get32(0x304) == 0x010f0001u && !strcmp((char*)s_memory + 0x308, "CellSync2Semaphore"));
   /* one can wait: no buffer; two: a buffer */
   TEST_CHECK(call(y, "cellSync2SemaphoreInitialize", 1, 0, 5, 0x300, 0) == 0 && call(y, "cellSync2SemaphoreInitialize", 1, 1, 5, 0x300, 0) == wrong);
   TEST_CHECK(call(y, "cellSync2SemaphoreInitialize", 1, 0, 0x800000, 0x300, 0) == wrong && call(y, "cellSync2SemaphoreInitialize", 1, 0, 0xff800000u, 0x300, 0) == 0);
   TEST_CHECK(call(y, "cellSync2SemaphoreInitialize", 1, 0, 0xff7fffffu, 0x300, 0) == wrong);
   s_memory[0x307] = 2;
   TEST_CHECK(call(y, "cellSync2SemaphoreInitialize", 1, 0, 5, 0x300, 0) == none && call(y, "cellSync2SemaphoreInitialize", 1, 1, 5, 0x300, 0) == 0);
   TEST_CHECK(call(y, "cellSync2SemaphoreAcquire", 1, 0x7fffff, 0, 0, 0) == 0 && call(y, "cellSync2SemaphoreRelease", 1, 0x800000, 0, 0, 0) == wrong);
   TEST_CHECK(call(y, "cellSync2SemaphoreTryAcquire", 0, 0x800000, 0, 0, 0) == none && call(y, "cellSync2SemaphoreGetCount", 1, 0, 0, 0, 0) == none);

   TEST_CHECK(call(y, "_cellSync2QueueAttributeInitialize", 0x400, 7, 0, 0, 0) == 0);
   TEST_CHECK(get32(0x404) == 0x10f && get32(0x408) == 16 && get32(0x40c) == 1024 && get32(0x410) == 0x000f000fu && !strcmp((char*)s_memory + 0x414, "CellSync2Queue"));
   TEST_CHECK(call(y, "cellSync2QueueEstimateBufferSize", 0x400, 1, 0, 0, 0) == 0 && call(y, "cellSync2QueueInitialize", 1, 1, 0x400, 0, 0) == 0);
   put32(0x408, 24);
   TEST_CHECK(call(y, "cellSync2QueueEstimateBufferSize", 0x400, 1, 0, 0, 0) == wrong && call(y, "cellSync2QueueInitialize", 1, 1, 0x400, 0, 0) == wrong);
   put32(0x408, 0x4000); put32(0x40c, 0xfffffffcu);
   TEST_CHECK(call(y, "cellSync2QueueInitialize", 1, 1, 0x400, 0, 0) == 0);
   put32(0x40c, 0xfffffffdu);
   TEST_CHECK(call(y, "cellSync2QueueInitialize", 1, 1, 0x400, 0, 0) == wrong && call(y, "cellSync2QueueInitialize", 1, 0, 0x400, 0, 0) == none);
   TEST_CHECK(call(y, "cellSync2QueuePush", 1, 0, 0, 0, 0) == none && call(y, "cellSync2QueuePush", 1, 1, 0, 0, 0) == 0);
}

static void sockets(void)
{
   const struct hle_module_info *n = &hle_sys_net;

   TEST_CHECK(n->hle_count == 95);
   TEST_CHECK(call(n, "accept", 1, 2, 3, 0, 0) == 0 && call(n, "socketclose", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(n, "inet_addr", 0x100, 0, 0, 0, 0) == 0xffffffffu && call(n, "inet_ntoa", 1, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(n, "_sys_net_errno_loc", 0, 0, 0, 0, 0) == 0x1000002cu && call(n, "_sys_net_h_errno_loc", 0, 0, 0, 0, 0) == 0x10000028u);
}

static void ssl(void)
{
   const struct hle_module_info *l = &hle_cellSsl;
   const uint64_t closed = HLE_RESULT(0x80740001u);
   const uint64_t nobody = HLE_RESULT(0x80740005u);
   const uint64_t nowhere = HLE_RESULT(0x80740004u);
   uint64_t args[7];

   l->hle_reset();
   TEST_CHECK(l->hle_count == 99);
   TEST_CHECK(call(l, "cellSslEnd", 0, 0, 0, 0, 0) == closed && call(l, "cellSslCertGetSerialNumber", 1, 1, 1, 0, 0) == closed);
   TEST_CHECK(call(l, "cellSslInit", 0, 0, 0, 0, 0) == 0 && call(l, "cellSslInit", 0, 0, 0, 0, 0) == HLE_RESULT(0x80740002u));
   TEST_CHECK(call(l, "cellSslCertGetSerialNumber", 0, 0, 0, 0, 0) == nobody && call(l, "cellSslCertGetSerialNumber", 1, 1, 0, 0, 0) == nowhere);
   TEST_CHECK(call(l, "cellSslCertGetSerialNumber", 1, 1, 1, 0, 0) == 0 && call(l, "cellSslCertGetNotAfter", 1, 0, 0, 0, 0) == nowhere);
   memset(args, 0, sizeof(args));
   args[0] = 1; args[2] = 1; args[3] = 1; args[4] = 1;
   TEST_CHECK(call7(l, "cellSslCertGetNameEntryInfo", args) == 0);
   args[3] = 0;
   TEST_CHECK(call7(l, "cellSslCertGetNameEntryInfo", args) == nowhere);
   TEST_CHECK(call(l, "cellSslEnd", 0, 0, 0, 0, 0) == 0 && call(l, "_cellSslIsInitd", 0, 0, 0, 0, 0) == 0 && !cell_ssl_is_initd());

   /* numbers 1, 6 and 13: with 6 among them, 6 is in file 23 and 13 in file 6; 13's is not there */
   s_files[0] = "/dev_flash/data/cert/CA01.cer";
   s_files[1] = "/dev_flash/data/cert/CA23.cer";
   s_files[2] = "/dev_flash/data/cert/CA13.cer";
   s_errors_logged = 0;
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(l, "cellSslCertificateLoader", 0x1021, 0x100, 0, 0x40, 0) == 0);
   TEST_CHECK(get32(0x40) == 58 && s_errors_logged == 1 && s_memory[0x100] == 0xee);
   TEST_CHECK(call(l, "cellSslCertificateLoader", 0x1021, 0x100, 100, 0, 0) == 0);
   TEST_CHECK(!memcmp(s_memory + 0x100, "/dev_flash/data/cert/CA01.cer/dev_flash/data/cert/CA23.cer", 59) && !s_memory[0x100 + 98] && s_memory[0x100 + 99] == 0xee);
   /* without 6, each is in its own file; and no more than there is room for */
   memset(s_memory, 0xee, sizeof(s_memory));
   TEST_CHECK(call(l, "cellSslCertificateLoader", 0x1001, 0x100, 40, 0, 0) == 0);
   TEST_CHECK(!memcmp(s_memory + 0x100, "/dev_flash/data/cert/CA01.cer/dev_flash/", 40) && s_memory[0x100 + 40] == 0xee);
   TEST_CHECK(call(l, "cellSslCertificateLoader", 0x1001, 0x100, 0, 0, 0) == 0);
   s_files[0] = s_files[1] = s_files[2] = NULL;
}

static uint32_t native32(uint32_t addr)
{
   uint32_t v;
   memcpy(&v, s_memory + addr, 4);
   return v;
}

/* A player at 0x100, adapters at 0x200 and 0x280, descriptors from 0x300 */
static void sail(void)
{
   const struct hle_module_info *l = &hle_cellSail;
   const uint64_t state = HLE_RESULT(0x80610702u);
   const uint64_t wrong = HLE_RESULT(0x80610701u);
   uint64_t args[7];
   unsigned i;

   TEST_CHECK(l->hle_count == 124);
   memset(s_memory, 0, sizeof(s_memory));
   put32(0x40, 0x11); put32(0x44, 0x22);                     /* an allocator */
   for (i = 0; i < 8; i++) put32(0x50 + i * 4, i + 1);        /* attributes: 2 sounds, 3 pictures at most */
   for (i = 0; i < 4; i++) put32(0x70 + i * 4, 0x70 + i);     /* a resource */
   args[0] = 0x100; args[1] = 0x40; args[2] = 0x700; args[3] = 0x77; args[4] = 0x50; args[5] = 0x70; args[6] = 0;
   s_calls = 0;
   TEST_CHECK(call7(l, "cellSailPlayerInitialize2", args) == 0);
   TEST_CHECK(s_calls == 1 && s_called[0].func == 0x700 && s_called[0].count == 4 && s_called[0].args[0] == 0x77);
   TEST_CHECK(s_called[0].args[1] == (uint64_t)3 << 32 && !s_called[0].args[2] && !s_called[0].args[3]);
   TEST_CHECK(get32(0x100) == 0x11 && native32(0x108) == 0x700 && native32(0x10c) == 0x77 && get32(0x114) == 2 && get32(0x130) == 0x70);
   TEST_CHECK(s_memory[0x154] == 1 && s_memory[0x155] == 0 && call(l, "cellSailPlayerIsPaused", 0x100, 0, 0, 0, 0) == 1);
   s_calls = 0;
   TEST_CHECK(call(l, "cellSailPlayerBoot", 0x100, 0, 0, 0, 0) == 0 && s_calls == 2 && s_memory[0x155] == 1);
   TEST_CHECK(s_called[0].args[1] == (uint64_t)3 << 32 && s_called[0].args[2] == 1 && s_called[1].args[1] == (((uint64_t)2 << 32) | 1));

   /* a sound adapter: the game's three functions, its argument */
   put32(0x80, 0x801); put32(0x84, 0x802); put32(0x88, 0x803);
   TEST_CHECK(call(l, "cellSailSoundAdapterFinalize", 0x200, 0, 0, 0, 0) == state);
   TEST_CHECK(call(l, "cellSailSoundAdapterInitialize", 0x200, 0x80, 0x99, 0, 0) == 0 && call(l, "cellSailSoundAdapterInitialize", 0x200, 0x80, 0x99, 0, 0) == state);
   TEST_CHECK(native32(0x204) == 0x801 && native32(0x20c) == 0x803 && native32(0x210) == 0x99 && s_memory[0x200] == 1 && !s_memory[0x201]);
   for (i = 0; i < 24; i++) s_memory[0x90 + i] = (uint8_t)(i + 1);
   TEST_CHECK(call(l, "cellSailSoundAdapterSetPreferredFormat", 0x200, 0x90, 0, 0, 0) == 0 && !memcmp(s_memory + 0x218, s_memory + 0x90, 24) && !s_memory[0x230]);
   TEST_CHECK(call(l, "cellSailSoundAdapterGetFormat", 0x200, 0xc0, 0, 0, 0) == 0 && !memcmp(s_memory + 0xc0, s_memory + 0x90, 24) && !s_memory[0xd8]);
   TEST_CHECK(call(l, "cellSailSoundAdapterGetFrame", 0x200, 2048, 0, 0, 0) == 0 && call(l, "cellSailSoundAdapterGetFrame", 0x200, 2049, 0, 0, 0) == wrong);
   TEST_CHECK(call(l, "cellSailPlayerSetSoundAdapter", 0x100, 3, 0x200, 0, 0) == wrong);
   TEST_CHECK(call(l, "cellSailPlayerSetSoundAdapter", 0x100, 2, 0x200, 0, 0) == 0 && native32(0x158) == 0x200 && get32(0x214) == 2 && s_memory[0x201] == 1);
   TEST_CHECK(call(l, "cellSailSoundAdapterGetFrame", 0x200, 1, 0, 0, 0) == state && call(l, "cellSailSoundAdapterFinalize", 0x200, 0, 0, 0, 0) == state);

   /* one for pictures is a player's from the start, as it was */
   for (i = 0; i < 5; i++) put32(0x80 + i * 4, 0x811 + i);
   TEST_CHECK(call(l, "cellSailGraphicsAdapterInitialize", 0x280, 0x80, 0x98, 0, 0) == 0 && native32(0x284) == 0x811 && native32(0x294) == 0x815 && native32(0x298) == 0x98);
   TEST_CHECK(s_memory[0x281] == 1 && call(l, "cellSailGraphicsAdapterFinalize", 0x280, 0, 0, 0, 0) == state);
   TEST_CHECK(call(l, "cellSailPlayerSetGraphicsAdapter", 0x100, 4, 0x280, 0, 0) == wrong && call(l, "cellSailPlayerSetGraphicsAdapter", 0x100, 3, 0x280, 0, 0) == 0);
   TEST_CHECK(native32(0x15c) == 0x280 && get32(0x2c0) == 3);
   TEST_CHECK(call(l, "cellSailPlayerFinalize", 0x100, 0, 0, 0, 0) == 0 && !s_memory[0x201] && !s_memory[0x281]);
   TEST_CHECK(call(l, "cellSailSoundAdapterFinalize", 0x200, 0, 0, 0, 0) == 0);

   TEST_CHECK(call(l, "cellSailPlayerSetParameter", 0x100, 25, 1, 0x12345678, 0) == 0 && get32(0x1d0) == 0x12345678);
   TEST_CHECK(call(l, "cellSailPlayerSetParameter", 0x100, 29, 0x4000, 9, 0) == 0 && get32(0x164) == 0x4000);
   TEST_CHECK(call(l, "cellSailPlayerSetParameter", 0x100, 32, 0, 7, 0) == 0 && s_memory[0x1a0] == 1);
   s_errors_logged = 0;
   TEST_CHECK(call(l, "cellSailPlayerSetParameter", 0x100, 1, 0, 7, 0) == 0 && call(l, "cellSailPlayerGetParameter", 0x100, 1, 0, 0, 0) == 0 && s_errors_logged == 2);
   TEST_CHECK(call(l, "cellSailPlayerSetRepeatMode", 0x100, 0xfffffffeu, 0x66, 0, 0) == HLE_RESULT(0xfffffffeu) && native32(0x140) == 0x66);
   TEST_CHECK(call(l, "cellSailPlayerGetRepeatMode", 0x100, 0, 0, 0, 0) == HLE_RESULT(0xfffffffeu));

   /* descriptors: three at most, and nothing written past where two go */
   for (i = 1; i <= 3; i++)
   {
      TEST_CHECK(call(l, "cellSailPlayerAddDescriptor", 0x100, 0x300 + i * 16, 0, 0, 0) == 0 && s_memory[0x301 + i * 16] == 1);
      TEST_CHECK(call(l, "cellSailPlayerGetDescriptorCount", 0x100, 0, 0, 0, 0) == i);
   }
   TEST_CHECK(native32(0x150) == 0x310 && s_memory[0x154] == 1 && s_memory[0x155] == 1 && native32(0x158) == 0x200);
   s_errors_logged = 0;
   TEST_CHECK(call(l, "cellSailPlayerAddDescriptor", 0x100, 0x350, 0, 0, 0) == 0 && s_errors_logged == 1 && !s_memory[0x351]);
   TEST_CHECK(call(l, "cellSailPlayerDestroyDescriptor", 0x100, 0x310, 0, 0, 0) == state && call(l, "cellSailPlayerDestroyDescriptor", 0x100, 0x350, 0, 0, 0) == 0);
   TEST_CHECK(call(l, "cellSailPlayerRemoveDescriptor", 0x100, 0, 0, 0, 0) == 2 && call(l, "cellSailPlayerRemoveDescriptor", 0x100, 0, 0, 0, 0) == 1);
   TEST_CHECK(call(l, "cellSailPlayerRemoveDescriptor", 0x100, 0, 0, 0, 0) == 0 && call(l, "cellSailPlayerRemoveDescriptor", 0x100, 0, 0, 0, 0) == 0);
   TEST_CHECK(call(l, "cellSailDescriptorSetAutoSelection", 0x310, 5, 0, 0, 0) == 1 && call(l, "cellSailDescriptorIsAutoSelection", 0x310, 0, 0, 0, 0) == 1);
   TEST_CHECK(call(l, "cellSailDescriptorSetAutoSelection", 0, 5, 0, 0, 0) == 0 && call(l, "cellSailDescriptorIsAutoSelection", 0, 0, 0, 0, 0) == 0);

   /* one made for a PAMF file: the file and cellPamf's reader of it in the game's memory */
   put_text(0x400, "x-cell-fs:///dev_hdd0/game/movie.pam");
   s_files[0] = "/dev_hdd0/game/movie.pam";
   s_alloc_next = 0xa00; s_alloc_bump = 1; s_warnings_logged = 0; s_errors_logged = 0;
   TEST_CHECK(call(l, "cellSailPlayerCreateDescriptor", 0x100, 0, 0, 0x400, 0x48) == 0 && get32(0x48) == 0xa00 && !s_warnings_logged && !s_errors_logged);
   TEST_CHECK(get32(0xa04) == 0 && get32(0xa08) == 0xa10 && get32(0xa0c) == 0xa30 && native32(0x144) == 0);
   TEST_CHECK(s_pamf_opened[0] == 0xa30 && s_pamf_opened[1] == 0xa10 && s_pamf_opened[2] == 24 && !memcmp(s_memory + 0xa10, "/dev_hdd0", 9));
   put_text(0x400, "x-cell-fs:///dev_hdd0/game/other.pam");
   TEST_CHECK(call(l, "cellSailPlayerCreateDescriptor", 0x100, 0, 0, 0x400, 0x48) == 0 && s_warnings_logged == 1);
   put_text(0x400, "http://x");
   TEST_CHECK(call(l, "cellSailPlayerCreateDescriptor", 0x100, 0, 0, 0x400, 0x48) == 0 && s_warnings_logged == 2);
   TEST_CHECK(call(l, "cellSailPlayerCreateDescriptor", 0x100, 1, 0, 0x400, 0x48) == 0 && s_errors_logged == 1 && get32(get32(0x48) + 4) == 1 && get32(0x48) == 0xad0);
   /* what the reader knows, for the game */
   put32(0x318, 0); put32(0x314, 0); put32(0x31c, 0x500);
   memset(s_memory + 0x500, 0x5a, 128);
   TEST_CHECK(call(l, "cellSailDescriptorCreateDatabase", 0x310, 0x600, 0, 0, 0) == 0 && s_memory[0x600] == 0x5a && s_memory[0x67f] == 0x5a && !s_memory[0x680]);
   TEST_CHECK(call(l, "cellSailMemAllocatorInitialize", 0x40, 0x123, 0, 0, 0) == 0 && get32(0x40) == 0x123);
   s_files[0] = NULL;
   s_alloc_bump = 0;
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
   exports();
   photo_decode();
   game_exec();
   fonts_and_chat();
   sub_display();
   browser();
   resc();
   chat();
   vpost();
   heaps();
   facebook();
   small_ones();
   fibers();
   sync2();
   sockets();
   ssl();
   sail();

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
