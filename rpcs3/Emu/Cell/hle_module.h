/* A system library of the console's as a C module: a table of its functions,
 * which the C++ side registers as it is (ppu_static_module, PPUModule.h).
 *
 * A function that does nothing but say it was called and give back a value
 * is its line in the table, with no code of its own. One that does something
 * has a function here, which reads the call's arguments from the registers
 * they came in and returns what goes into r3.
 *
 * All of them are entered through one function (ppu_hle_call,
 * PPUFunction.cpp), which finds the line by the address that was called: a
 * library in C++ has a function made by the compiler, and one more made when
 * the core starts, for each of its own. C89. */

#ifndef HLE_MODULE_H
#define HLE_MODULE_H

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ppu_thread;

/* A call: the registers as the game left them. r3 is hle_gpr[0]. */
struct hle_caller
{
   struct ppu_thread *hle_thread;
   const uint64_t    *hle_gpr;     /* r3 to r10 */
   const double      *hle_fpr;     /* f1 to f13 */
   uint8_t           *hle_memory;  /* the game's address 0 */
   /* the function's line in its library's table */
   const struct hle_function_info *hle_line;
};

/* What goes into r3: an error code is sign-extended, as HLE_RESULT does */
typedef uint64_t (*hle_function_t)(const struct hle_caller *call);

#define HLE_RESULT(code) ((uint64_t)(int64_t)(int32_t)(code))
#define HLE_ARG32(call, n) ((uint32_t)(call)->hle_gpr[n])

/* A number into the game's memory, which is big-endian */
static INLINE void hle_store32(const struct hle_caller *call, uint32_t addr, uint32_t value)
{
   uint8_t *to = call->hle_memory + addr;
   to[0] = (uint8_t)(value >> 24);
   to[1] = (uint8_t)(value >> 16);
   to[2] = (uint8_t)(value >> 8);
   to[3] = (uint8_t)value;
}

static INLINE void hle_store16(const struct hle_caller *call, uint32_t addr, uint32_t value)
{
   uint8_t *to = call->hle_memory + addr;
   to[0] = (uint8_t)(value >> 8);
   to[1] = (uint8_t)value;
}

static INLINE void hle_store64(const struct hle_caller *call, uint32_t addr, uint64_t value)
{
   hle_store32(call, addr, (uint32_t)(value >> 32));
   hle_store32(call, addr + 4, (uint32_t)value);
}

static INLINE uint32_t hle_load32(const struct hle_caller *call, uint32_t addr)
{
   const uint8_t *from = call->hle_memory + addr;
   return ((uint32_t)from[0] << 24) | ((uint32_t)from[1] << 16) | ((uint32_t)from[2] << 8) | from[3];
}

static INLINE uint32_t hle_load16(const struct hle_caller *call, uint32_t addr)
{
   const uint8_t *from = call->hle_memory + addr;
   return ((uint32_t)from[0] << 8) | from[1];
}

/* ---- what a library can ask of the emulator ---- */

#define HLE_CALL_ARGS 8

/* A function of the game's, at func, called with these arguments (at most
 * HLE_CALL_ARGS, none of them floating-point) on the thread that is in the
 * library now. Gives back what it left in r3. */
uint64_t hle_guest_call(struct ppu_thread *thread, uint32_t func, const uint64_t *args, unsigned count);

/* Zeroed memory of the game's on that thread's stack, and that much of it
 * given back: *taken is how much, which the second is to be told */
uint32_t hle_stack_push(uint32_t size, uint32_t align, uint32_t *taken);
void hle_stack_pop(uint32_t addr, uint32_t taken);

/* Has run called with a copy of args when the game next looks for the
 * system's callbacks (cellSysutilCheckCallback), on the thread that does */
typedef int32_t (*hle_callback_t)(struct ppu_thread *thread, const uint64_t *args);
void hle_sysutil_callback(hle_callback_t run, const uint64_t *args, unsigned count);

/* The same with a text, which is copied as well */
typedef int32_t (*hle_callback_text_t)(struct ppu_thread *thread, const uint64_t *args, const char *text);
void hle_sysutil_callback_text(hle_callback_text_t run, const uint64_t *args, unsigned count, const char *text);

/* The same for what most of them want: the game's function func told that
 * all went well (0), and userdata (hle_finish.c) */
void hle_sysutil_finish(uint32_t func, uint32_t userdata);

/* Whether the thread is being stopped, as it is when a save state is made or
 * the game ends: then the call is made again later, and what it gives back
 * now is not used. For a call that goes round until something is so. */
int hle_thread_stopped(struct ppu_thread *thread);

/* Where the thread's own variables are (its r13) */
uint32_t hle_thread_tls(struct ppu_thread *thread);

/* The console's time, in microseconds */
uint64_t hle_guest_time(void);

/* Where the console was sold: 0 Japan, 1 America, 2 Europe, ... */
int32_t hle_license_area(void);

/* Memory of the game's that stays, in pages of 64 KiB: its address, which is
 * a multiple of align (at least that), 0 when there is none left. Given back
 * by its address. */
uint32_t hle_memory_alloc(uint32_t size, uint32_t align);
void hle_memory_free(uint32_t addr);

/* Handles of sceNpSns's, which are in a save state and so are kept by the
 * emulator: one more, 0 when there are as many as there can be; whether
 * there is such a one; and whether there was, which there is not any more */
uint32_t hle_sns_handle_new(void);
int hle_sns_handle_there(uint32_t handle);
int hle_sns_handle_remove(uint32_t handle);

/* Whether the player is signed in to the PlayStation Network */
int hle_np_online(void);

/* Files by the paths a game knows them by. A copy makes the directories it
 * goes into and never writes over a file; what goes wrong is logged. */
int hle_file_exists(const char *path);
int hle_file_copy(const char *from, const char *to);
int hle_file_remove(const char *path);

/* How long one is, -1 when there is none; and as much of it as there is room
 * for: how much that was */
int64_t hle_file_size(const char *path);
size_t hle_file_read(const char *path, void *to, size_t room);

/* Something for the user's log that went wrong, or may have */
void hle_log_error(const char *text);
void hle_log_warning(const char *text);

/* cellPamf's reader of a movie file's header, set up at reader (128 bytes of
 * the game's memory) for the file that is in its memory at pamf */
void hle_pamf_reader_open(uint32_t reader, uint32_t pamf, uint64_t size);

/* One copied to where the frontend keeps its pictures, named for the game
 * and the time, with this extension (".png") */
int hle_file_copy_to_photos(const char *from, const char *extension);

/* A picture file, decoded to RGBA at to, at most width by height: 1, and how
 * large it came out. 0: there is no such file; -1: it is not a picture. */
int hle_image_decode(const char *path, uint32_t width, uint32_t height, uint8_t *to, uint32_t *wide, uint32_t *high);

/* What was started: one of CELL_GAME_GAMETYPE_*; and the name of its
 * directory, at most size - 1 of it, whose length this gives back */
uint32_t hle_boot_type(void);
size_t hle_boot_directory(char *out, size_t size);

enum hle_function_flags
{
   /* returns nothing: r3 stays */
   HLE_VOID = 1,
   /* does all that the console's own does (MFF_PERFECT) */
   HLE_PERFECT = 2
};

/* As what a call is logged */
enum hle_log_level
{
   HLE_LOG_TODO = 0,
   HLE_LOG_WARNING,
   HLE_LOG_NOTICE,
   HLE_LOG_TRACE,
   HLE_LOG_ERROR
};

struct hle_function_info
{
   const char     *hle_name;
   /* Its arguments for the log, as hle_format takes them; NULL: a call is
    * not logged */
   const char     *hle_args;
   hle_function_t  hle_code;       /* NULL: it returns hle_result */
   uint32_t        hle_result;
   uint32_t        hle_flags;
   /* The number the library exports it by; 0: the one made of its name */
   uint32_t        hle_id;
   uint32_t        hle_level;
   /* For its code, which finds the line it is called for in the call: what
    * a library's functions that differ by a number alone have one code for */
   uint32_t        hle_data;
};

/* A variable of a library's that a game reads or is given the address of:
 * memory of the game's that the emulator finds for it */
struct hle_variable_info
{
   const char *hle_variable_name;
   uint32_t    hle_variable_size;
   uint32_t    hle_variable_align;
   uint32_t   *hle_variable_addr;   /* where it is, once there is a game */
};

struct hle_module_info
{
   const char                     *hle_module_name;
   const struct hle_function_info *hle_functions;
   uint32_t                        hle_count;
   /* Before each start of a game: what the library keeps is as at first.
    * NULL: it keeps nothing */
   void                          (*hle_reset)(void);
   const struct hle_variable_info *hle_variables;
   uint32_t                        hle_variable_count;
};

/* One that is not there yet: it says so, and that all is well */
#define HLE_TODO(name, args)       { #name, args, NULL, 0, 0, 0, HLE_LOG_TODO, 0 }
#define HLE_TODO_VOID(name, args)  { #name, args, NULL, 0, HLE_VOID, 0, HLE_LOG_TODO, 0 }
#define HLE_TODO_GIVES(name, args, result) { #name, args, NULL, (uint32_t)(result), 0, 0, HLE_LOG_TODO, 0 }
#define HLE_TODO_ID(id, name, args) { #name, args, NULL, 0, 0, id, HLE_LOG_TODO, 0 }

/* One that gives back 0, which is what it does, and is logged as level */
#define HLE_NONE(name, args, level) { #name, args, NULL, 0, 0, 0, level, 0 }

/* One with code of its own, a function here of the same name */
#define HLE_FUNC(name, args, level) { #name, args, name, 0, 0, 0, level, 0 }
#define HLE_FUNC_VOID(name, args, level) { #name, args, name, 0, HLE_VOID, 0, level, 0 }
#define HLE_FUNC_PERFECT(name, args, level) { #name, args, name, 0, HLE_PERFECT, 0, level, 0 }
#define HLE_FUNC_ID(id, name, args, level) { #name, args, name, 0, 0, id, level, 0 }

/* One whose code is told data */
#define HLE_CHECKED(name, args, code, level, data) { #name, args, code, 0, 0, 0, level, data }

/* What such a code mostly is told: which of the first eight arguments are
 * addresses that are not to be 0, which of them are to be multiples of two
 * to the power of log2, and a size */
#define HLE_GIVEN(mask)         ((uint32_t)(mask))
#define HLE_ALIGNED(mask, log2) (((uint32_t)(mask) << 8) | ((uint32_t)(log2) << 16))
#define HLE_SIZED(size)         ((uint32_t)(size) << 20)
#define HLE_SIZE_OF(data)       ((data) >> 20)

/* 0, or the first that is wrong with the arguments: one that is 0, then one
 * that is not aligned */
static INLINE uint64_t hle_check_args(const struct hle_caller *call, uint32_t null_error, uint32_t align_error)
{
   const uint32_t data = call->hle_line->hle_data;
   const uint32_t low  = ((uint32_t)1 << ((data >> 16) & 15)) - 1;
   unsigned n;

   for (n = 0; n < 8; n++)
      if (((data >> n) & 1) && !HLE_ARG32(call, n))
         return HLE_RESULT(null_error);
   for (n = 0; n < 8; n++)
      if (((data >> (8 + n)) & 1) && (HLE_ARG32(call, n) & low))
         return HLE_RESULT(align_error);
   return 0;
}

/* The library of that name, as hle_<name> */
#define HLE_MODULE(name, functions) \
   const struct hle_module_info hle_##name = { #name, functions, (uint32_t)(sizeof(functions) / sizeof((functions)[0])), NULL, NULL, 0 }

/* The same for one that keeps something from call to call */
#define HLE_MODULE_STATE(name, functions, reset) \
   const struct hle_module_info hle_##name = { #name, functions, (uint32_t)(sizeof(functions) / sizeof((functions)[0])), reset, NULL, 0 }

/* The same for one with variables */
#define HLE_MODULE_VARIABLES(name, functions, variables) \
   const struct hle_module_info hle_##name = { #name, functions, (uint32_t)(sizeof(functions) / sizeof((functions)[0])), NULL, \
      variables, (uint32_t)(sizeof(variables) / sizeof((variables)[0])) }

/* Functions that a source of its own adds to the library module, whose others
 * are elsewhere: as hle_<name> */
#define HLE_MODULE_PART(module, name, functions) \
   const struct hle_module_info hle_##name = { #module, functions, (uint32_t)(sizeof(functions) / sizeof((functions)[0])), NULL, NULL, 0 }

/* The same for one that keeps something from call to call */
#define HLE_MODULE_PART_STATE(module, name, functions, reset) \
   const struct hle_module_info hle_##name = { #module, functions, (uint32_t)(sizeof(functions) / sizeof((functions)[0])), reset, NULL, 0 }

/* The text at a game's address, at most size - 1 bytes of it, ended by a 0:
 * false when there is no memory to read there */
typedef int (*hle_text_t)(uint32_t addr, char *out, size_t size);

/* A call's arguments as text: args as it is, but for
 *
 *    %<n><size><d, u, x or s>
 *
 * which is argument n, from 1 on, as a signed, an unsigned or a hexadecimal
 * number, or as the text it is the address of; %<n>f is floating-point
 * argument n. size is b for 8 bits, h for 16, l for 64 and nothing for 32. Cut off at size - 1 characters; returns
 * how many there are. */
size_t hle_format(char *out, size_t size, const char *args, const struct hle_caller *call, hle_text_t text);

#ifdef __cplusplus
}
#endif

#endif
