/* cellSail: the console's movie player. A game can set one up, give it its
 * adapters for sound and pictures and start it; nothing is played yet. What
 * it keeps is in the game's own memory, in the structures the game makes
 * room for. C89. */

#include <stdio.h>
#include <string.h>

#include "../hle_module.h"

#define SAIL_ERROR_INVALID_ARG   0x80610701u
#define SAIL_ERROR_INVALID_STATE 0x80610702u

#define SAIL_STREAM_PAMF 0u

/* What a player tells the game: what happened, and which */
#define SAIL_EVENT_CALL_COMPLETED 2u
#define SAIL_EVENT_STATE_CHANGED  3u
#define SAIL_CALL_BOOT            1u
#define SAIL_STATE_INITIALIZED    0u
#define SAIL_STATE_BOOTING        1u

/* Where things are in the structures. They are nobody's but this library's,
 * which the game only makes room for, and are as they were in C++, where a
 * number is in the console's byte order (be) or the host's (as it is) */

/* An adapter for sound or for pictures begins: set up, a player's */
#define ADAPTER_READY      0u
#define ADAPTER_PLAYERS    1u
#define ADAPTER_FUNCTIONS  4u   /* the game's, each 4 bytes as it is: 3 for sound, 5 for pictures */
#define SOUND_ARG          16u  /* as it is */
#define SOUND_INDEX        20u  /* be */
#define SOUND_FORMAT       24u
#define SOUND_FORMAT_SIZE  24u
#define GRAPHICS_ARG       24u  /* as it is */
#define GRAPHICS_FORMAT    32u
#define GRAPHICS_FORMAT_SIZE 32u
#define GRAPHICS_INDEX     64u  /* be */

/* A descriptor of what to play */
#define DESCRIPTOR_AUTO     0u
#define DESCRIPTOR_PLAYERS  1u
#define DESCRIPTOR_STREAM   4u  /* be */
#define DESCRIPTOR_FILE     8u  /* be: the file, in the game's memory */
#define DESCRIPTOR_READER   12u /* be: cellPamf's reader of it */
#define DESCRIPTOR_SIZE     16u
#define PAMF_READER_SIZE    128u

/* A player */
#define PLAYER_ALLOCATOR    0u   /* 8 bytes, the game's */
#define PLAYER_CALLBACK     8u   /* as it is */
#define PLAYER_CALLBACK_ARG 12u  /* as it is */
#define PLAYER_ATTRIBUTE    16u  /* 32 bytes, the game's: be */
#define PLAYER_MAX_AUDIO    20u
#define PLAYER_MAX_VIDEO    24u
#define PLAYER_RESOURCE     48u  /* 16 bytes, the game's */
#define PLAYER_COMMAND      64u  /* as it is */
#define PLAYER_REPEAT       68u  /* as it is */
#define PLAYER_DESCRIPTORS  72u  /* as it is: how many */
#define PLAYER_DESCRIPTOR   76u  /* as it is: two of them */
#define PLAYER_PAUSED       84u
#define PLAYER_BOOTED       85u
#define PLAYER_SOUND        88u  /* as it is */
#define PLAYER_GRAPHICS     92u  /* as it is */
#define PLAYER_STACK_SIZE   100u /* be */
#define PLAYER_APOST_SRC    160u
#define PLAYER_RELEASE_DELAY 208u /* be */

#define SAIL_DESCRIPTORS_MAX 3
#define SAIL_DESCRIPTORS_KEPT 2

static uint32_t sail_get(const struct hle_caller *call, uint32_t addr)
{
   uint32_t value;
   memcpy(&value, call->hle_memory + addr, sizeof(value));
   return value;
}

static void sail_put(const struct hle_caller *call, uint32_t addr, uint32_t value)
{
   memcpy(call->hle_memory + addr, &value, sizeof(value));
}

static uint64_t cellSailMemAllocatorInitialize(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
   return 0;
}

/* ---- descriptors ---- */

static uint64_t cellSailDescriptorSetAutoSelection(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   const uint8_t  on   = HLE_ARG32(call, 1) != 0;
   if (!self)
      return 0;
   call->hle_memory[self + DESCRIPTOR_AUTO] = on;
   return on;
}

static uint64_t cellSailDescriptorIsAutoSelection(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   return self && call->hle_memory[self + DESCRIPTOR_AUTO];
}

/* What cellPamf's reader knows of the file, copied to the game */
static uint64_t cellSailDescriptorCreateDatabase(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   if (hle_load32(call, self + DESCRIPTOR_STREAM) == SAIL_STREAM_PAMF)
      memcpy(call->hle_memory + HLE_ARG32(call, 1), call->hle_memory + hle_load32(call, self + DESCRIPTOR_READER), PAMF_READER_SIZE);
   else
      hle_log_error("cellSailDescriptorCreateDatabase: unhandled stream type");
   return 0;
}

/* ---- adapters ---- */

/* self, the game's functions (be), their argument: as many functions as
 * count, and whether a new one is a player's already */
static uint64_t sail_adapter_initialize(const struct hle_caller *call, unsigned count, uint32_t arg_at, uint8_t players)
{
   const uint32_t self      = HLE_ARG32(call, 0);
   const uint32_t functions = HLE_ARG32(call, 1);
   unsigned i;

   if (call->hle_memory[self + ADAPTER_READY] || call->hle_memory[self + ADAPTER_PLAYERS])
      return HLE_RESULT(SAIL_ERROR_INVALID_STATE);
   for (i = 0; i < count; i++)
      sail_put(call, self + ADAPTER_FUNCTIONS + i * 4, hle_load32(call, functions + i * 4));
   sail_put(call, self + arg_at, HLE_ARG32(call, 2));
   call->hle_memory[self + ADAPTER_READY]   = 1;
   call->hle_memory[self + ADAPTER_PLAYERS] = players;
   return 0;
}

/* 0 for one that is set up and no player's */
static uint64_t sail_adapter_free(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   return call->hle_memory[self + ADAPTER_READY] && !call->hle_memory[self + ADAPTER_PLAYERS] ? 0 : HLE_RESULT(SAIL_ERROR_INVALID_STATE);
}

static uint64_t sail_adapter_finalize(const struct hle_caller *call)
{
   return sail_adapter_free(call);
}

/* The format the game would like, kept or given back: the line says which */
static uint64_t sail_format(const struct hle_caller *call, uint32_t at, uint32_t size)
{
   uint8_t *kept  = call->hle_memory + HLE_ARG32(call, 0) + at;
   uint8_t *games = call->hle_memory + HLE_ARG32(call, 1);
   if (HLE_SIZE_OF(call->hle_line->hle_data))
      memcpy(games, kept, size);
   else
      memcpy(kept, games, size);
   return 0;
}

static uint64_t cellSailSoundAdapterInitialize(const struct hle_caller *call)
{
   return sail_adapter_initialize(call, 3, SOUND_ARG, 0);
}

static uint64_t cellSailGraphicsAdapterInitialize(const struct hle_caller *call)
{
   return sail_adapter_initialize(call, 5, GRAPHICS_ARG, 1);
}

static uint64_t sail_sound_format(const struct hle_caller *call)
{
   return sail_format(call, SOUND_FORMAT, SOUND_FORMAT_SIZE);
}

static uint64_t sail_graphics_format(const struct hle_caller *call)
{
   return sail_format(call, GRAPHICS_FORMAT, GRAPHICS_FORMAT_SIZE);
}

static uint64_t cellSailSoundAdapterGetFrame(const struct hle_caller *call)
{
   const uint64_t wrong = sail_adapter_free(call);
   if (wrong)
      return wrong;
   return HLE_ARG32(call, 1) > 2048 ? HLE_RESULT(SAIL_ERROR_INVALID_ARG) : 0;
}

/* ---- players ---- */

/* The game's function told of what happened */
static void sail_tell(const struct hle_caller *call, uint32_t self, uint32_t major, uint32_t minor, uint64_t arg)
{
   uint64_t args[4];
   args[0] = sail_get(call, self + PLAYER_CALLBACK_ARG);
   args[1] = ((uint64_t)major << 32) | minor;
   args[2] = arg;
   args[3] = 0;
   hle_guest_call(call->hle_thread, sail_get(call, self + PLAYER_CALLBACK), args, 4);
}

/* self, an allocator, the game's function and its argument, attributes, a
 * resource */
static uint64_t cellSailPlayerInitialize2(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   uint8_t *player     = call->hle_memory + self;

   memcpy(player + PLAYER_ALLOCATOR, call->hle_memory + HLE_ARG32(call, 1), 8);
   sail_put(call, self + PLAYER_CALLBACK, HLE_ARG32(call, 2));
   sail_put(call, self + PLAYER_CALLBACK_ARG, HLE_ARG32(call, 3));
   memcpy(player + PLAYER_ATTRIBUTE, call->hle_memory + HLE_ARG32(call, 4), 32);
   memcpy(player + PLAYER_RESOURCE, call->hle_memory + HLE_ARG32(call, 5), 16);
   player[PLAYER_BOOTED] = 0;
   player[PLAYER_PAUSED] = 1;
   sail_tell(call, self, SAIL_EVENT_STATE_CHANGED, 0, SAIL_STATE_INITIALIZED);
   return 0;
}

static uint64_t cellSailPlayerFinalize(const struct hle_caller *call)
{
   const uint32_t self     = HLE_ARG32(call, 0);
   const uint32_t sound    = sail_get(call, self + PLAYER_SOUND);
   const uint32_t graphics = sail_get(call, self + PLAYER_GRAPHICS);
   if (sound)
      call->hle_memory[sound + ADAPTER_PLAYERS] = 0;
   if (graphics)
      call->hle_memory[graphics + ADAPTER_PLAYERS] = 0;
   return 0;
}

/* self, which stream, the adapter */
static uint64_t sail_set_adapter(const struct hle_caller *call, uint32_t most_at, uint32_t kept_at, uint32_t index_at)
{
   const uint32_t self    = HLE_ARG32(call, 0);
   const uint32_t index   = HLE_ARG32(call, 1);
   const uint32_t adapter = HLE_ARG32(call, 2);

   if (index > hle_load32(call, self + most_at))
      return HLE_RESULT(SAIL_ERROR_INVALID_ARG);
   sail_put(call, self + kept_at, adapter);
   hle_store32(call, adapter + index_at, index);
   call->hle_memory[adapter + ADAPTER_PLAYERS] = 1;
   return 0;
}

static uint64_t cellSailPlayerSetSoundAdapter(const struct hle_caller *call)
{
   return sail_set_adapter(call, PLAYER_MAX_AUDIO, PLAYER_SOUND, SOUND_INDEX);
}

static uint64_t cellSailPlayerSetGraphicsAdapter(const struct hle_caller *call)
{
   return sail_set_adapter(call, PLAYER_MAX_VIDEO, PLAYER_GRAPHICS, GRAPHICS_INDEX);
}

static void sail_parameter_unknown(const char *function, uint32_t parameter)
{
   char said[96];
   sprintf(said, "%s: unimplemented parameter %u", function, (unsigned)parameter);
   hle_log_error(said);
}

/* self, which, and two numbers: three of them are kept */
static uint64_t cellSailPlayerSetParameter(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   switch (HLE_ARG32(call, 1))
   {
      case 25: /* how long a picture's buffer is kept */
         hle_store32(call, self + PLAYER_RELEASE_DELAY, HLE_ARG32(call, 3));
         break;
      case 29: /* the control thread's stack */
         hle_store32(call, self + PLAYER_STACK_SIZE, HLE_ARG32(call, 2));
         break;
      case 32: /* sound resampled after it is decoded */
         call->hle_memory[self + PLAYER_APOST_SRC] = HLE_ARG32(call, 3) != 0;
         break;
      default:
         sail_parameter_unknown("cellSailPlayerSetParameter", HLE_ARG32(call, 1));
   }
   return 0;
}

static uint64_t cellSailPlayerGetParameter(const struct hle_caller *call)
{
   sail_parameter_unknown("cellSailPlayerGetParameter", HLE_ARG32(call, 1));
   return 0;
}

static uint64_t cellSailPlayerBoot(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   sail_tell(call, self, SAIL_EVENT_STATE_CHANGED, 0, SAIL_STATE_BOOTING);
   call->hle_memory[self + PLAYER_BOOTED] = 1;
   sail_tell(call, self, SAIL_EVENT_CALL_COMPLETED, SAIL_CALL_BOOT, 0);
   return 0;
}

/* One more of a player's, of which there can be three. Two have a place in
 * it, and the first of those is never used: only the first one added is
 * written down, where C++ wrote the second and third over what comes after */
static uint64_t cellSailPlayerAddDescriptor(const struct hle_caller *call)
{
   const uint32_t self       = HLE_ARG32(call, 0);
   const uint32_t descriptor = HLE_ARG32(call, 1);
   int count;

   if (!self || !descriptor || (count = (int)sail_get(call, self + PLAYER_DESCRIPTORS)) >= SAIL_DESCRIPTORS_MAX)
   {
      hle_log_error("cellSailPlayerAddDescriptor: descriptor limit reached or the descriptor is unspecified");
      return 0;
   }
   count++;
   sail_put(call, self + PLAYER_DESCRIPTORS, (uint32_t)count);
   if (count < SAIL_DESCRIPTORS_KEPT)
      sail_put(call, self + PLAYER_DESCRIPTOR + (uint32_t)count * 4, descriptor);
   call->hle_memory[descriptor + DESCRIPTOR_PLAYERS] = 1;
   return 0;
}

/* self, the kind of stream, what is known of it, where it is, and where the
 * new descriptor's address goes. A PAMF file is read into the game's memory */
static uint64_t cellSailPlayerCreateDescriptor(const struct hle_caller *call)
{
   static const char scheme[] = "x-cell-fs://";
   const uint32_t stream      = HLE_ARG32(call, 1);
   const char    *uri         = (const char*)call->hle_memory + HLE_ARG32(call, 3);
   const uint32_t descriptor  = hle_memory_alloc(DESCRIPTOR_SIZE, 0x10000);
   int64_t size;

   hle_store32(call, HLE_ARG32(call, 4), descriptor);
   if (!descriptor)
      return 0;
   hle_store32(call, descriptor + DESCRIPTOR_STREAM, stream);
   call->hle_memory[descriptor + DESCRIPTOR_PLAYERS] = 0;
   sail_put(call, HLE_ARG32(call, 0) + PLAYER_REPEAT, 0);

   if (stream != SAIL_STREAM_PAMF)
      hle_log_error("cellSailPlayerCreateDescriptor: unhandled stream type");
   else if (strncmp(uri, scheme, sizeof(scheme) - 1))
      hle_log_warning("cellSailPlayerCreateDescriptor: unhandled uri");
   else if ((size = hle_file_size(uri + sizeof(scheme) - 1)) < 0)
      hle_log_warning("cellSailPlayerCreateDescriptor: couldn't open the PAMF file");
   else
   {
      const uint32_t file   = hle_memory_alloc((uint32_t)size, 0x10000);
      const uint32_t reader = hle_memory_alloc(PAMF_READER_SIZE, 0x10000);
      if (file && reader && hle_file_read(uri + sizeof(scheme) - 1, call->hle_memory + file, (size_t)size) == (size_t)size)
      {
         hle_pamf_reader_open(reader, file, (uint64_t)size);
         hle_store32(call, descriptor + DESCRIPTOR_FILE, file);
         hle_store32(call, descriptor + DESCRIPTOR_READER, reader);
      }
      else
         hle_log_error("cellSailPlayerCreateDescriptor: the PAMF file could not be read");
   }
   return 0;
}

static uint64_t cellSailPlayerDestroyDescriptor(const struct hle_caller *call)
{
   return call->hle_memory[HLE_ARG32(call, 1) + DESCRIPTOR_PLAYERS] ? HLE_RESULT(SAIL_ERROR_INVALID_STATE) : 0;
}

/* How many are left */
static uint64_t cellSailPlayerRemoveDescriptor(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   int count           = (int)sail_get(call, self + PLAYER_DESCRIPTORS);
   if (count > 0)
      sail_put(call, self + PLAYER_DESCRIPTORS, (uint32_t)--count);
   return HLE_RESULT(count);
}

static uint64_t cellSailPlayerGetDescriptorCount(const struct hle_caller *call)
{
   return HLE_RESULT(sail_get(call, HLE_ARG32(call, 0) + PLAYER_DESCRIPTORS));
}

static uint64_t cellSailPlayerIsPaused(const struct hle_caller *call)
{
   return call->hle_memory[HLE_ARG32(call, 0) + PLAYER_PAUSED];
}

static uint64_t cellSailPlayerSetRepeatMode(const struct hle_caller *call)
{
   const uint32_t self = HLE_ARG32(call, 0);
   sail_put(call, self + PLAYER_REPEAT, HLE_ARG32(call, 1));
   sail_put(call, self + PLAYER_COMMAND, HLE_ARG32(call, 2));
   return HLE_RESULT(HLE_ARG32(call, 1));
}

static uint64_t cellSailPlayerGetRepeatMode(const struct hle_caller *call)
{
   return HLE_RESULT(sail_get(call, HLE_ARG32(call, 0) + PLAYER_REPEAT));
}

static const struct hle_function_info cellSail_functions[] =
{
   HLE_CHECKED(cellSailMemAllocatorInitialize, "pSelf=*0x%1x, pCallbacks=*0x%2x", cellSailMemAllocatorInitialize, HLE_LOG_WARNING, 0),
   HLE_TODO(cellSailFutureInitialize, "pSelf=*0x%1x"),
   HLE_TODO(cellSailFutureFinalize, "pSelf=*0x%1x"),
   HLE_TODO(cellSailFutureReset, "pSelf=*0x%1x, wait=%2d"),
   HLE_TODO(cellSailFutureSet, "pSelf=*0x%1x, result=%2d"),
   HLE_TODO(cellSailFutureGet, "pSelf=*0x%1x, timeout=%2ld, result=*0x%3x"),
   HLE_TODO(cellSailFutureIsDone, "pSelf=*0x%1x, result=*0x%2x"),
   HLE_TODO(cellSailDescriptorGetStreamType, ""),
   HLE_TODO(cellSailDescriptorGetUri, ""),
   HLE_TODO(cellSailDescriptorGetMediaInfo, ""),
   HLE_CHECKED(cellSailDescriptorSetAutoSelection, "pSelf=*0x%1x, autoSelection=%2d", cellSailDescriptorSetAutoSelection, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailDescriptorIsAutoSelection, "pSelf=*0x%1x", cellSailDescriptorIsAutoSelection, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailDescriptorCreateDatabase, "pSelf=*0x%1x, pDatabase=*0x%2x, size=0x%3x, arg=0x%4lx", cellSailDescriptorCreateDatabase, HLE_LOG_WARNING, 0),
   HLE_TODO(cellSailDescriptorDestroyDatabase, ""),
   HLE_TODO(cellSailDescriptorOpen, ""),
   HLE_TODO(cellSailDescriptorClose, ""),
   HLE_TODO(cellSailDescriptorSetEs, ""),
   HLE_TODO(cellSailDescriptorClearEs, ""),
   HLE_TODO(cellSailDescriptorGetCapabilities, ""),
   HLE_TODO(cellSailDescriptorInquireCapability, ""),
   HLE_TODO(cellSailDescriptorSetParameter, ""),
   HLE_CHECKED(cellSailSoundAdapterInitialize, "pSelf=*0x%1x, pCallbacks=*0x%2x, pArg=*0x%3x", cellSailSoundAdapterInitialize, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailSoundAdapterFinalize, "pSelf=*0x%1x", sail_adapter_finalize, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailSoundAdapterSetPreferredFormat, "pSelf=*0x%1x, pFormat=*0x%2x", sail_sound_format, HLE_LOG_WARNING, HLE_SIZED(0)),
   HLE_CHECKED(cellSailSoundAdapterGetFrame, "pSelf=*0x%1x, samples=%2d, pInfo=*0x%3x", cellSailSoundAdapterGetFrame, HLE_LOG_TODO, 0),
   HLE_CHECKED(cellSailSoundAdapterGetFormat, "pSelf=*0x%1x, pFormat=*0x%2x", sail_sound_format, HLE_LOG_WARNING, HLE_SIZED(1)),
   HLE_TODO(cellSailSoundAdapterUpdateAvSync, ""),
   HLE_TODO(cellSailSoundAdapterPtsToTimePosition, ""),
   HLE_CHECKED(cellSailGraphicsAdapterInitialize, "pSelf=*0x%1x, pCallbacks=*0x%2x, pArg=*0x%3x", cellSailGraphicsAdapterInitialize, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailGraphicsAdapterFinalize, "pSelf=*0x%1x", sail_adapter_finalize, HLE_LOG_TODO, 0),
   HLE_CHECKED(cellSailGraphicsAdapterSetPreferredFormat, "pSelf=*0x%1x, pFormat=*0x%2x", sail_graphics_format, HLE_LOG_WARNING, HLE_SIZED(0)),
   HLE_TODO(cellSailGraphicsAdapterGetFrame, "pSelf=*0x%1x, pInfo=*0x%2x"),
   HLE_TODO(cellSailGraphicsAdapterGetFrame2, "pSelf=*0x%1x, pInfo=*0x%2x, pPrevInfo=*0x%3x, flipTime=*0x%4x, flags=0x%5lx"),
   HLE_CHECKED(cellSailGraphicsAdapterGetFormat, "pSelf=*0x%1x, pFormat=*0x%2x", sail_graphics_format, HLE_LOG_WARNING, HLE_SIZED(1)),
   HLE_TODO(cellSailGraphicsAdapterUpdateAvSync, ""),
   HLE_TODO(cellSailGraphicsAdapterPtsToTimePosition, ""),
   HLE_TODO(cellSailAuReceiverInitialize, ""),
   HLE_TODO(cellSailAuReceiverFinalize, ""),
   HLE_TODO(cellSailAuReceiverGet, ""),
   HLE_TODO(cellSailRendererAudioInitialize, ""),
   HLE_TODO(cellSailRendererAudioFinalize, ""),
   HLE_TODO(cellSailRendererAudioNotifyCallCompleted, ""),
   HLE_TODO(cellSailRendererAudioNotifyFrameDone, ""),
   HLE_TODO(cellSailRendererAudioNotifyOutputEos, ""),
   HLE_TODO(cellSailRendererVideoInitialize, ""),
   HLE_TODO(cellSailRendererVideoFinalize, ""),
   HLE_TODO(cellSailRendererVideoNotifyCallCompleted, ""),
   HLE_TODO(cellSailRendererVideoNotifyFrameDone, ""),
   HLE_TODO(cellSailRendererVideoNotifyOutputEos, ""),
   HLE_TODO(cellSailSourceInitialize, ""),
   HLE_TODO(cellSailSourceFinalize, ""),
   HLE_TODO(cellSailSourceNotifyCallCompleted, ""),
   HLE_TODO(cellSailSourceNotifyInputEos, ""),
   HLE_TODO(cellSailSourceNotifyStreamOut, ""),
   HLE_TODO(cellSailSourceNotifySessionError, ""),
   HLE_TODO(cellSailSourceNotifyMediaStateChanged, ""),
   HLE_TODO(cellSailSourceSetDiagHandler, ""),
   HLE_NONE(cellSailSourceNotifyOpenCompleted, "", HLE_LOG_ERROR),
   HLE_NONE(cellSailSourceNotifyStartCompleted, "", HLE_LOG_ERROR),
   HLE_NONE(cellSailSourceNotifyStopCompleted, "", HLE_LOG_ERROR),
   HLE_NONE(cellSailSourceNotifyReadCompleted, "", HLE_LOG_ERROR),
   HLE_NONE(cellSailSourceNotifyCloseCompleted, "", HLE_LOG_ERROR),
   HLE_TODO(cellSailMp4MovieGetBrand, ""),
   HLE_TODO(cellSailMp4MovieIsCompatibleBrand, ""),
   HLE_TODO(cellSailMp4MovieGetMovieInfo, ""),
   HLE_TODO(cellSailMp4MovieGetTrackByIndex, ""),
   HLE_TODO(cellSailMp4MovieGetTrackById, ""),
   HLE_TODO(cellSailMp4MovieGetTrackByTypeAndIndex, ""),
   HLE_TODO(cellSailMp4TrackGetTrackInfo, ""),
   HLE_TODO(cellSailMp4TrackGetTrackReferenceCount, ""),
   HLE_TODO(cellSailMp4TrackGetTrackReference, ""),
   HLE_TODO(cellSailAviMovieGetMovieInfo, ""),
   HLE_TODO(cellSailAviMovieGetStreamByIndex, ""),
   HLE_TODO(cellSailAviMovieGetStreamByTypeAndIndex, ""),
   HLE_TODO(cellSailAviMovieGetHeader, ""),
   HLE_TODO(cellSailAviStreamGetMediaType, ""),
   HLE_TODO(cellSailAviStreamGetHeader, ""),
   HLE_TODO(cellSailPlayerInitialize, ""),
   HLE_CHECKED(cellSailPlayerInitialize2, "pSelf=*0x%1x, pAllocator=*0x%2x, pCallback=*0x%3x, callbackArg=*0x%4x, pAttribute=*0x%5x, pResource=*0x%6x", cellSailPlayerInitialize2, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerFinalize, "pSelf=*0x%1x", cellSailPlayerFinalize, HLE_LOG_TODO, 0),
   HLE_TODO(cellSailPlayerRegisterSource, ""),
   HLE_TODO(cellSailPlayerGetRegisteredProtocols, ""),
   HLE_CHECKED(cellSailPlayerSetSoundAdapter, "pSelf=*0x%1x, index=%2d, pAdapter=*0x%3x", cellSailPlayerSetSoundAdapter, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerSetGraphicsAdapter, "pSelf=*0x%1x, index=%2d, pAdapter=*0x%3x", cellSailPlayerSetGraphicsAdapter, HLE_LOG_WARNING, 0),
   HLE_TODO(cellSailPlayerSetAuReceiver, ""),
   HLE_TODO(cellSailPlayerSetRendererAudio, ""),
   HLE_TODO(cellSailPlayerSetRendererVideo, ""),
   HLE_CHECKED(cellSailPlayerSetParameter, "pSelf=*0x%1x, parameterType=0x%2x, param0=0x%3lx, param1=0x%4lx", cellSailPlayerSetParameter, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerGetParameter, "pSelf=*0x%1x, parameterType=0x%2x, param0=*0x%3x, param1=*0x%4x", cellSailPlayerGetParameter, HLE_LOG_TODO, 0),
   HLE_TODO(cellSailPlayerSubscribeEvent, ""),
   HLE_TODO(cellSailPlayerUnsubscribeEvent, ""),
   HLE_TODO(cellSailPlayerReplaceEventHandler, ""),
   HLE_CHECKED(cellSailPlayerBoot, "pSelf=*0x%1x, userParam=%2d", cellSailPlayerBoot, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerCreateDescriptor, "pSelf=*0x%1x, streamType=%2d, pMediaInfo=*0x%3x, pUri=%4s, ppDesc=**0x%5x", cellSailPlayerCreateDescriptor, HLE_LOG_TODO, 0),
   HLE_CHECKED(cellSailPlayerDestroyDescriptor, "pSelf=*0x%1x, pDesc=*0x%2x", cellSailPlayerDestroyDescriptor, HLE_LOG_TODO, 0),
   HLE_CHECKED(cellSailPlayerAddDescriptor, "pSelf=*0x%1x, pDesc=*0x%2x", cellSailPlayerAddDescriptor, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerRemoveDescriptor, "pSelf=*0x%1x, pDesc=*0x%2x", cellSailPlayerRemoveDescriptor, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerGetDescriptorCount, "pSelf=*0x%1x", cellSailPlayerGetDescriptorCount, HLE_LOG_WARNING, 0),
   HLE_TODO(cellSailPlayerGetCurrentDescriptor, ""),
   HLE_TODO(cellSailPlayerOpenStream, ""),
   HLE_TODO(cellSailPlayerCloseStream, ""),
   HLE_TODO(cellSailPlayerOpenEsAudio, ""),
   HLE_TODO(cellSailPlayerOpenEsVideo, ""),
   HLE_TODO(cellSailPlayerOpenEsUser, ""),
   HLE_TODO(cellSailPlayerReopenEsAudio, ""),
   HLE_TODO(cellSailPlayerReopenEsVideo, ""),
   HLE_TODO(cellSailPlayerReopenEsUser, ""),
   HLE_TODO(cellSailPlayerCloseEsAudio, ""),
   HLE_TODO(cellSailPlayerCloseEsVideo, ""),
   HLE_TODO(cellSailPlayerCloseEsUser, ""),
   HLE_TODO(cellSailPlayerStart, ""),
   HLE_TODO(cellSailPlayerStop, ""),
   HLE_TODO(cellSailPlayerNext, ""),
   HLE_TODO(cellSailPlayerCancel, ""),
   HLE_TODO(cellSailPlayerSetPaused, "pSelf=*0x%1x, paused=%2d"),
   HLE_CHECKED(cellSailPlayerIsPaused, "pSelf=*0x%1x", cellSailPlayerIsPaused, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerSetRepeatMode, "pSelf=*0x%1x, repeatMode=%2d, pCommand=*0x%3x", cellSailPlayerSetRepeatMode, HLE_LOG_WARNING, 0),
   HLE_CHECKED(cellSailPlayerGetRepeatMode, "pSelf=*0x%1x, pCommand=*0x%2x", cellSailPlayerGetRepeatMode, HLE_LOG_WARNING, 0),
   HLE_TODO(cellSailPlayerSetEsAudioMuted, ""),
   HLE_TODO(cellSailPlayerSetEsVideoMuted, ""),
   HLE_TODO(cellSailPlayerIsEsAudioMuted, ""),
   HLE_TODO(cellSailPlayerIsEsVideoMuted, ""),
   HLE_TODO(cellSailPlayerDumpImage, ""),
   HLE_TODO(cellSailPlayerUnregisterSource, "")
};

HLE_MODULE(cellSail, cellSail_functions);
