/* A game's music, video or picture put where the console keeps its own: what
 * cellMusicExport, cellVideoExport and cellPhotoExport have in common. They
 * are one library three times over, but for the numbers of their errors,
 * where the file goes and when the game's own is removed after. C89. */

#ifndef HLE_EXPORT_H
#define HLE_EXPORT_H

#include <retro_atomic.h>

#include "../hle_module.h"

struct hle_export
{
   uint32_t           export_error_param;
   uint32_t           export_error_move;
   /* Where to, with a / after it; NULL: to the frontend's pictures */
   const char        *export_directory;
   /* 0 to 0xffff: how far it is. Set by the callback that copies and read by
    * another, which may be on another thread of the game's */
   retro_atomic_int_t *export_progress;
};

enum hle_export_source
{
   HLE_EXPORT_KEEP = 0,       /* stays where it is */
   HLE_EXPORT_MOVE_WRITABLE,  /* removed, unless it is on the disc */
   HLE_EXPORT_MOVE_HDD0       /* removed, if it is on the hard disk */
};

/* Before each start of a game */
void hle_export_reset(const struct hle_export *e);

/* Started or ended: func is told that all went well. version is to be 0 */
uint64_t hle_export_ready(const struct hle_export *e, uint32_t version, uint32_t func, uint32_t userdata);

/* func is told how far it is */
uint64_t hle_export_progress(const struct hle_export *e, uint32_t func, uint32_t userdata);

/* The file directory/file, or file alone when directory is 0 (each the
 * address of a text), and func told how it went */
uint64_t hle_export_file(const struct hle_caller *call, const struct hle_export *e, uint32_t directory, uint32_t file,
      enum hle_export_source source, uint32_t func, uint32_t userdata);

#endif
