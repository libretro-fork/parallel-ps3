/* A game's music, video or picture put where the console keeps its own: see
 * hle_export.h. C89. */

#include <stdio.h>
#include <string.h>

#include "hle_export.h"

/* A path is shorter than this */
#define EXPORT_PATH_MAX 1055
/* Where a copy goes: its directory, that, and a number */
#define EXPORT_TO_MAX   (EXPORT_PATH_MAX + 64)

void hle_export_reset(const struct hle_export *e)
{
   retro_atomic_store_release_int(e->export_progress, 0);
}

uint64_t hle_export_ready(const struct hle_export *e, uint32_t version, uint32_t func, uint32_t userdata)
{
   if (version || !func)
      return HLE_RESULT(e->export_error_param);
   hle_sysutil_finish(func, userdata);
   return 0;
}

static void export_tell(struct ppu_thread *thread, const uint64_t *args, uint64_t result)
{
   uint64_t told[2];
   told[0] = result;
   told[1] = args[2];
   hle_guest_call(thread, (uint32_t)args[1], told, 2);
}

/* args: the export, the game's function, its userdata */
static int32_t export_tell_progress(struct ppu_thread *thread, const uint64_t *args)
{
   const struct hle_export *e = (const struct hle_export*)(uintptr_t)args[0];
   export_tell(thread, args, (uint64_t)retro_atomic_load_acquire_int(e->export_progress));
   return 0;
}

uint64_t hle_export_progress(const struct hle_export *e, uint32_t func, uint32_t userdata)
{
   uint64_t args[3];

   if (!func)
      return HLE_RESULT(e->export_error_param);
   args[0] = (uint64_t)(uintptr_t)e;
   args[1] = func;
   args[2] = userdata;
   hle_sysutil_callback(export_tell_progress, args, 3);
   return 0;
}

static int export_from(const char *path, const char *device)
{
   return !strncmp(path, device, strlen(device));
}

/* As the console has it: letters, digits and - _ / . alone, on a disk or the
 * disc, and nowhere up */
static int export_path_wrong(const char *path)
{
   const char *c;

   for (c = path; *c; c++)
      if (!(     (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9')
              || *c == '-' || *c == '_' || *c == '/' || *c == '.'))
         return 1;
   return (!export_from(path, "/dev_hdd0") && !export_from(path, "/dev_bdvd") && !export_from(path, "/dev_hdd1"))
      || strstr(path, "..") != NULL;
}

/* name in directory, or with the first number before its extension that
 * there is no file with yet */
static void export_free_name(char *to, const char *directory, const char *name)
{
   const char *dot    = strrchr(name, '.');
   const size_t stem  = dot ? (size_t)(dot - name) : strlen(name);
   const size_t start = strlen(directory);
   unsigned i;

   memcpy(to, directory, start);
   strcpy(to + start, name);
   for (i = 0; hle_file_exists(to); i++)
      sprintf(to + start + stem, "_%u%s", i, name + stem);
}

/* args: the export, the game's function, its userdata, where the file's name
 * begins in its path, whether and when it is removed after */
static int32_t export_copy(struct ppu_thread *thread, const uint64_t *args, const char *path)
{
   const struct hle_export *e = (const struct hle_export*)(uintptr_t)args[0];
   const char *name           = path + args[3];
   const unsigned after       = (unsigned)args[4];
   int copied;

   retro_atomic_store_release_int(e->export_progress, 0);

   if (e->export_directory)
   {
      char to[EXPORT_TO_MAX];
      export_free_name(to, e->export_directory, name);
      copied = hle_file_copy(path, to);
   }
   else
   {
      const char *extension = strrchr(name, '.');
      copied = hle_file_copy_to_photos(path, extension ? extension : ".png");
   }

   if (!copied)
   {
      export_tell(thread, args, HLE_RESULT(e->export_error_move));
      return 0;
   }

   if (     (after == HLE_EXPORT_MOVE_WRITABLE && !export_from(path, "/dev_bdvd"))
         || (after == HLE_EXPORT_MOVE_HDD0 && export_from(path, "/dev_hdd0")))
      hle_file_remove(path);

   retro_atomic_store_release_int(e->export_progress, 0xffff);
   export_tell(thread, args, 0);
   return 0;
}

/* A game's text put at path + at: where it ends, or EXPORT_PATH_MAX when it
 * does not end before that */
static size_t export_put(const struct hle_caller *call, char *path, size_t at, uint32_t text)
{
   const char *from = (const char*)call->hle_memory + text;

   for (; at < EXPORT_PATH_MAX; at++)
      if (!(path[at] = *from++))
         break;
   return at;
}

uint64_t hle_export_file(const struct hle_caller *call, const struct hle_export *e, uint32_t directory, uint32_t file,
      enum hle_export_source source, uint32_t func, uint32_t userdata)
{
   char path[EXPORT_PATH_MAX + 1];
   uint64_t args[5];
   size_t name = 0;
   size_t end;

   if (!func || !file)
      return HLE_RESULT(e->export_error_param);

   if (directory)
   {
      name = export_put(call, path, 0, directory);
      if (name >= EXPORT_PATH_MAX - 1)
         return HLE_RESULT(e->export_error_param);
      path[name++] = '/';
   }
   end = export_put(call, path, name, file);
   if (end >= EXPORT_PATH_MAX || end == name || export_path_wrong(path))
      return HLE_RESULT(e->export_error_param);

   if (!directory)
   {
      name = (size_t)(strrchr(path, '/') - path) + 1;
      if (!path[name])
         return HLE_RESULT(e->export_error_param);
   }

   args[0] = (uint64_t)(uintptr_t)e;
   args[1] = func;
   args[2] = userdata;
   args[3] = name;
   args[4] = (uint64_t)source;
   hle_sysutil_callback_text(export_copy, args, 5, path);
   return 0;
}
