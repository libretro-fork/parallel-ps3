/* The renderer's Vulkan command recording on a thread of its own
 * (vk_defer.h). C89.
 *
 * The ring holds packets: a header (the call, the packet's size), the
 * call's arguments, then each array or structure they point to, in the
 * order the call has them, 8-byte aligned. A packet never wraps: one that
 * does not fit before the ring's end is preceded by a pad to it. Positions
 * are byte counts that only grow; the producer publishes its own after
 * each packet (a release store), the recorder its own after each batch. */

#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>
#include <rthreads/rthreads.h>
#include <rthreads/retro_eventcount.h>

#include "vk_loader.h"
#include "vk_defer.h"

enum
{
   OP_PAD = 0,
   OP_BEGIN_CB, OP_END_CB, OP_RESET_CB,
   OP_BEGIN_QUERY, OP_BEGIN_RENDER_PASS, OP_BEGIN_XFB, OP_BIND_DESCRIPTOR_SETS,
   OP_BIND_INDEX_BUFFER, OP_BIND_PIPELINE, OP_BIND_XFB_BUFFERS, OP_BIND_VERTEX_BUFFERS,
   OP_BLIT_IMAGE, OP_CLEAR_ATTACHMENTS, OP_CLEAR_COLOR_IMAGE, OP_CLEAR_DEPTH_STENCIL_IMAGE,
   OP_COPY_BUFFER, OP_COPY_BUFFER_TO_IMAGE, OP_COPY_IMAGE, OP_COPY_IMAGE_TO_BUFFER,
   OP_COPY_QUERY_POOL_RESULTS, OP_DISPATCH, OP_DRAW, OP_DRAW_INDEXED, OP_END_QUERY,
   OP_END_RENDER_PASS, OP_END_XFB, OP_FILL_BUFFER, OP_PIPELINE_BARRIER, OP_PUSH_CONSTANTS,
   OP_RESET_QUERY_POOL, OP_SET_BLEND_CONSTANTS, OP_SET_DEPTH_BIAS, OP_SET_DEPTH_BOUNDS,
   OP_SET_EVENT, OP_SET_LINE_WIDTH, OP_SET_SCISSOR, OP_SET_STENCIL_COMPARE_MASK,
   OP_SET_STENCIL_REFERENCE, OP_SET_STENCIL_WRITE_MASK, OP_SET_VIEWPORT, OP_UPDATE_BUFFER,
   OP_WAIT_EVENTS, OP_BEGIN_CONDITIONAL, OP_END_CONDITIONAL, OP_DEBUG_LABEL, OP_SET_EVENT2,
   OP_WAIT_EVENTS2, OP_PIPELINE_BARRIER2, OP_DRAW_MULTI, OP_DRAW_MULTI_INDEXED,
   OP_UPDATE_DESCRIPTOR_SETS, OP_CALL
};

typedef struct pk_header
{
   unsigned op;
   unsigned size; /* bytes, the header's included; a multiple of 8 */
   VkCommandBuffer cb;
} pk_header_t;

#define PK_ALIGN(n) (((n) + 7) & ~(size_t)7)

/* The registered command buffers: an open-addressed set of handles, a
 * power of two four times the renderer's ring of them (512), so a look-up
 * is a probe or two on every call */
#define CB_SET 2048

static unsigned char *s_ring;
static size_t s_size;
static size_t s_wpos;                 /* the producer's */
static size_t s_read_seen;            /* the producer's: s_read when it last looked */
static retro_atomic_size_t s_write;   /* published by the producer */
static retro_atomic_size_t s_read;    /* published by the recorder */
static retro_atomic_int_t s_quit;
static retro_atomic_int_t s_running;
static retro_eventcount_t s_work;     /* the recorder waits on it */
static retro_eventcount_t s_progress; /* the producer waits on it */
static sthread_t *s_thread;
static uintptr_t s_producer;
static retro_atomic_size_t s_recorder; /* the recording thread's id, set as it starts */

static int on_recorder(void)
{
   return (size_t)sthread_get_current_thread_id() == retro_atomic_load_acquire_size(&s_recorder);
}
static unsigned s_unkicked;
/* The producer has descriptor-set updates in the ring not yet made: a
 * call it makes straight to the driver (a command buffer of another, a
 * submit, a pool reset) waits for them first, as one may use those sets */
static retro_atomic_int_t s_updates;

static VkCommandBuffer s_cbs[CB_SET];
static VkCommandBuffer s_gone; /* a removed one's mark: never a handle */

static unsigned cb_slot(VkCommandBuffer cb)
{
   const uint32_t k = (uint32_t)((uintptr_t)cb >> 3) ^ (uint32_t)((uintptr_t)cb >> 17);
   return (unsigned)((k * 0x9E3779B1u) >> 21) & (CB_SET - 1);
}

/* The driver's */
#define DEFER_CORE(X) \
   X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkFreeCommandBuffers) \
   X(vkQueueSubmit) X(vkCmdBeginQuery) X(vkCmdBeginRenderPass) X(vkCmdBeginTransformFeedbackEXT) \
   X(vkCmdBindDescriptorSets) X(vkCmdBindIndexBuffer) X(vkCmdBindPipeline) \
   X(vkCmdBindTransformFeedbackBuffersEXT) X(vkCmdBindVertexBuffers) X(vkCmdBlitImage) \
   X(vkCmdClearAttachments) X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCmdCopyBuffer) \
   X(vkCmdCopyBufferToImage) X(vkCmdCopyImage) X(vkCmdCopyImageToBuffer) X(vkCmdCopyQueryPoolResults) \
   X(vkCmdDispatch) X(vkCmdDraw) X(vkCmdDrawIndexed) X(vkCmdEndQuery) X(vkCmdEndRenderPass) \
   X(vkCmdEndTransformFeedbackEXT) X(vkCmdFillBuffer) X(vkCmdPipelineBarrier) X(vkCmdPushConstants) \
   X(vkCmdResetQueryPool) X(vkCmdSetBlendConstants) X(vkCmdSetDepthBias) X(vkCmdSetDepthBounds) \
   X(vkCmdSetEvent) X(vkCmdSetLineWidth) X(vkCmdSetScissor) X(vkCmdSetStencilCompareMask) \
   X(vkCmdSetStencilReference) X(vkCmdSetStencilWriteMask) X(vkCmdSetViewport) X(vkCmdUpdateBuffer) \
   X(vkCmdWaitEvents) X(vkUpdateDescriptorSets) X(vkResetDescriptorPool) X(vkDestroyDescriptorPool) \
   X(vkDeviceWaitIdle) X(vkQueueWaitIdle) X(vkGetQueryPoolResults)

#define DECLARE_REAL(name) static PFN_##name real_##name;
DEFER_CORE(DECLARE_REAL)

static vk_defer_ext_t s_ext;
static PFN_vkCmdBeginConditionalRenderingEXT real_begin_conditional;
static PFN_vkCmdEndConditionalRenderingEXT real_end_conditional;
static PFN_vkCmdInsertDebugUtilsLabelEXT real_debug_label;
static PFN_vkCmdSetEvent2KHR real_set_event2;
static PFN_vkCmdWaitEvents2KHR real_wait_events2;
static PFN_vkCmdPipelineBarrier2KHR real_pipeline_barrier2;
static PFN_vkCmdDrawMultiEXT real_draw_multi;
static PFN_vkCmdDrawMultiIndexedEXT real_draw_multi_indexed;

/* ------------------------------------------------------------------ */
/* the ring                                                           */
/* ------------------------------------------------------------------ */

static void kick(void)
{
   s_unkicked = 0;
   retro_eventcount_notify(&s_work);
}

/* Until the recorder has read up to @pos */
static void wait_read(size_t pos)
{
   while (retro_atomic_load_acquire_size(&s_read) < pos)
   {
      const int key = retro_eventcount_prepare_wait(&s_progress);
      if (retro_atomic_load_acquire_size(&s_read) >= pos)
      {
         retro_eventcount_cancel_wait(&s_progress);
         break;
      }
      retro_eventcount_commit_wait(&s_progress, key);
   }
}

/* Until the ring has room up to @end: by the read position last seen
 * where it suffices (the recorder's word lives on a line the recorder
 * keeps writing, so a look at it every call was a cache miss every call) */
static void room_to(size_t end)
{
   if (end - s_read_seen <= s_size)
      return;
   s_read_seen = retro_atomic_load_acquire_size(&s_read);
   if (end - s_read_seen <= s_size)
      return;
   kick();
   wait_read(end - s_size);
   s_read_seen = retro_atomic_load_acquire_size(&s_read);
}

/* Room for a packet of @bytes (header included), contiguous: its start */
static unsigned char *reserve(size_t bytes)
{
   size_t at = s_wpos % s_size;

   if (at + bytes > s_size)
   {
      /* A pad to the end, then from the start */
      const size_t pad = s_size - at;
      room_to(s_wpos + pad + bytes);
      ((pk_header_t*)(s_ring + at))->op = OP_PAD;
      ((pk_header_t*)(s_ring + at))->size = (unsigned)pad;
      s_wpos += pad;
      at = 0;
   }

   room_to(s_wpos + bytes);
   return s_ring + at;
}

typedef struct writer
{
   unsigned char *base;
   size_t used;
} writer_t;

static size_t size_of(size_t fixed, const size_t *arrays, unsigned n)
{
   size_t total = PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(fixed);
   unsigned i;
   for (i = 0; i < n; i++)
      total += PK_ALIGN(arrays[i]);
   return total;
}

static void w_begin(writer_t *w, unsigned op, VkCommandBuffer cb, size_t total)
{
   pk_header_t *h;
   w->base = reserve(total);
   h = (pk_header_t*)w->base;
   h->op = op;
   h->size = (unsigned)total;
   h->cb = cb;
   w->used = PK_ALIGN(sizeof(pk_header_t));
}

static void w_put(writer_t *w, const void *p, size_t bytes)
{
   if (bytes && p)
      memcpy(w->base + w->used, p, bytes);
   w->used += PK_ALIGN(bytes);
}

/* Room for @bytes of fixed arguments, to write in place */
static void *w_args(writer_t *w, size_t bytes)
{
   void *at = w->base + w->used;
   w->used += PK_ALIGN(bytes);
   return at;
}

static void w_end(writer_t *w, int draw)
{
   s_wpos += ((pk_header_t*)w->base)->size;
   retro_atomic_store_release_size(&s_write, s_wpos);
   /* The recorder is woken every 64 draws or 1024 calls - it keeps up and
    * parks, so waking it each draw cost a wake-up (a system call) each
    * draw - and whenever the producer waits for it */
   s_unkicked += draw ? 16 : 1;
   if (s_unkicked >= 1024)
      kick();
}

typedef struct reader
{
   const unsigned char *p;
} reader_t;

static const void *r_get(reader_t *r, size_t bytes)
{
   const void *at = r->p;
   r->p += PK_ALIGN(bytes);
   return at;
}

static int registered(VkCommandBuffer cb)
{
   unsigned i = cb_slot(cb);
   for (;;)
   {
      const VkCommandBuffer at = s_cbs[i];
      if (at == cb)
         return 1;
      if (!at)
         return 0;
      i = (i + 1) & (CB_SET - 1);
   }
}

/* Whether a call into @cb goes through the ring */
static void drain_updates(void)
{
   if (retro_atomic_load_relaxed_int(&s_updates) && sthread_get_current_thread_id() == s_producer)
   {
      vk_defer_drain();
      retro_atomic_store_relaxed_int(&s_updates, 0);
   }
}

static int deferred(VkCommandBuffer cb)
{
   if (!retro_atomic_load_acquire_int(&s_running))
      return 0;

   if (!registered(cb))
   {
      drain_updates();
      return 0;
   }

   if (sthread_get_current_thread_id() != s_producer)
   {
      /* Another thread's call into the producer's command buffer: after
       * all the producer wrote, made by this thread */
      vk_defer_drain();
      return 0;
   }

   return 1;
}


/* ------------------------------------------------------------------ */
/* the calls' arguments                                               */
/* ------------------------------------------------------------------ */

typedef struct { VkCommandBufferUsageFlags flags; } a_begin_cb_t;
typedef struct { VkCommandBufferResetFlags flags; } a_reset_cb_t;
typedef struct { VkQueryPool pool; uint32_t query; VkQueryControlFlags flags; } a_query_t;
typedef struct { VkRenderPassBeginInfo info; VkSubpassContents contents; } a_render_pass_t;
typedef struct { uint32_t first, count; int has_buffers, has_offsets, has_sizes; } a_xfb_t;
typedef struct { VkPipelineBindPoint point; VkPipelineLayout layout; uint32_t first, count, dyn_count; } a_bind_sets_t;
typedef struct { VkBuffer buffer; VkDeviceSize offset; VkIndexType type; } a_index_t;
typedef struct { VkPipelineBindPoint point; VkPipeline pipeline; } a_pipeline_t;
typedef struct { uint32_t first, count; } a_first_count_t;
typedef struct { VkDevice device; uint32_t write_count, copy_count; } a_update_sets_t;
typedef struct { vk_defer_fn_t fn; size_t size; } a_call_t;
typedef struct { VkImage src; VkImageLayout src_layout; VkImage dst; VkImageLayout dst_layout; uint32_t count; VkFilter filter; } a_blit_t;
typedef struct { uint32_t att_count, rect_count; } a_clear_att_t;
typedef struct { VkImage image; VkImageLayout layout; VkClearColorValue color; uint32_t count; } a_clear_color_t;
typedef struct { VkImage image; VkImageLayout layout; VkClearDepthStencilValue value; uint32_t count; } a_clear_ds_t;
typedef struct { VkBuffer src, dst; uint32_t count; } a_copy_buffer_t;
typedef struct { VkBuffer src; VkImage dst; VkImageLayout layout; uint32_t count; } a_buffer_to_image_t;
typedef struct { VkImage src; VkImageLayout src_layout; VkImage dst; VkImageLayout dst_layout; uint32_t count; } a_copy_image_t;
typedef struct { VkImage src; VkImageLayout layout; VkBuffer dst; uint32_t count; } a_image_to_buffer_t;
typedef struct { VkQueryPool pool; uint32_t first, count; VkBuffer dst; VkDeviceSize offset, stride; VkQueryResultFlags flags; } a_query_results_t;
typedef struct { uint32_t x, y, z; } a_dispatch_t;
typedef struct { uint32_t vertex_count, instance_count, first_vertex, first_instance; } a_draw_t;
typedef struct { uint32_t index_count, instance_count, first_index; int32_t vertex_offset; uint32_t first_instance; } a_draw_indexed_t;
typedef struct { VkBuffer buffer; VkDeviceSize offset, size; uint32_t data; } a_fill_t;
typedef struct { VkPipelineStageFlags src, dst; VkDependencyFlags flags; uint32_t mem, buf, img; } a_barrier_t;
typedef struct { VkPipelineLayout layout; VkShaderStageFlags stages; uint32_t offset, size; } a_push_t;
typedef struct { float values[4]; } a_blend_t;
typedef struct { float a, b, c; } a_floats_t;
typedef struct { VkEvent event; VkPipelineStageFlags stages; } a_set_event_t;
typedef struct { VkStencilFaceFlags faces; uint32_t value; } a_stencil_t;
typedef struct { VkBuffer buffer; VkDeviceSize offset, size; } a_update_t;
typedef struct { uint32_t events; VkPipelineStageFlags src, dst; uint32_t mem, buf, img; } a_wait_events_t;
typedef struct { VkConditionalRenderingBeginInfoEXT info; } a_conditional_t;
typedef struct { VkDebugUtilsLabelEXT label; size_t name_bytes; } a_label_t;
typedef struct { VkDependencyFlags flags; uint32_t mem, buf, img; } a_dependency_t;
typedef struct { VkEvent event; } a_event_t;
typedef struct { uint32_t events; } a_events_t;
typedef struct { uint32_t count, instance_count, first_instance, stride; int has_offset; int32_t offset; } a_multi_t;

/* A VkDependencyInfo: its counts, then its three arrays */
static void put_dependency(writer_t *w, const VkDependencyInfo *d)
{
   a_dependency_t a;
   a.flags = d->dependencyFlags;
   a.mem = d->memoryBarrierCount;
   a.buf = d->bufferMemoryBarrierCount;
   a.img = d->imageMemoryBarrierCount;
   w_put(w, &a, sizeof(a));
   w_put(w, d->pMemoryBarriers, a.mem * sizeof(VkMemoryBarrier2));
   w_put(w, d->pBufferMemoryBarriers, a.buf * sizeof(VkBufferMemoryBarrier2));
   w_put(w, d->pImageMemoryBarriers, a.img * sizeof(VkImageMemoryBarrier2));
}

static size_t dependency_bytes(const VkDependencyInfo *d)
{
   return PK_ALIGN(sizeof(a_dependency_t)) + PK_ALIGN(d->memoryBarrierCount * sizeof(VkMemoryBarrier2))
      + PK_ALIGN(d->bufferMemoryBarrierCount * sizeof(VkBufferMemoryBarrier2))
      + PK_ALIGN(d->imageMemoryBarrierCount * sizeof(VkImageMemoryBarrier2));
}

static void get_dependency(reader_t *r, VkDependencyInfo *d)
{
   const a_dependency_t *a = (const a_dependency_t*)r_get(r, sizeof(*a));
   memset(d, 0, sizeof(*d));
   d->sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
   d->dependencyFlags = a->flags;
   d->memoryBarrierCount = a->mem;
   d->bufferMemoryBarrierCount = a->buf;
   d->imageMemoryBarrierCount = a->img;
   d->pMemoryBarriers = (const VkMemoryBarrier2*)r_get(r, a->mem * sizeof(VkMemoryBarrier2));
   d->pBufferMemoryBarriers = (const VkBufferMemoryBarrier2*)r_get(r, a->buf * sizeof(VkBufferMemoryBarrier2));
   d->pImageMemoryBarriers = (const VkImageMemoryBarrier2*)r_get(r, a->img * sizeof(VkImageMemoryBarrier2));
}

/* ------------------------------------------------------------------ */
/* the recorder's stand-ins                                           */
/* ------------------------------------------------------------------ */

/* A packet of fixed arguments: where they go, written there field by field
 * (made on the stack and copied, the copy read them back wider than they
 * were written, a stall on every store before it) */
static void *simple_begin(writer_t *w, unsigned op, VkCommandBuffer cb, size_t bytes)
{
   void *at;
   w_begin(w, op, cb, size_of(bytes, NULL, 0));
   at = w_args(w, bytes);
   return at;
}

static VKAPI_ATTR VkResult VKAPI_CALL d_begin_cb(VkCommandBuffer cb, const VkCommandBufferBeginInfo *info)
{
   a_begin_cb_t *a;
   writer_t w;
   if (!deferred(cb))
      return real_vkBeginCommandBuffer(cb, info);
   a = (a_begin_cb_t*)simple_begin(&w, OP_BEGIN_CB, cb, sizeof(*a));
   a->flags = info->flags;
   w_end(&w, 0);
   return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL d_end_cb(VkCommandBuffer cb)
{
   a_draw_t *a;
   writer_t w;
   if (!deferred(cb))
      return real_vkEndCommandBuffer(cb);
   a = (a_draw_t*)simple_begin(&w, OP_END_CB, cb, sizeof(*a));
   memset(a, 0, sizeof(*a));
   w_end(&w, 1);
   return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL d_reset_cb(VkCommandBuffer cb, VkCommandBufferResetFlags flags)
{
   a_reset_cb_t *a;
   writer_t w;
   if (!deferred(cb))
      return real_vkResetCommandBuffer(cb, flags);
   a = (a_reset_cb_t*)simple_begin(&w, OP_RESET_CB, cb, sizeof(*a));
   a->flags = flags;
   w_end(&w, 0);
   return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL d_free_cbs(VkDevice device, VkCommandPool pool, uint32_t count, const VkCommandBuffer *cbs)
{
   uint32_t i;
   for (i = 0; i < count; i++)
   {
      if (retro_atomic_load_acquire_int(&s_running) && registered(cbs[i]))
      {
         vk_defer_drain();
         vk_defer_unregister(cbs[i]);
      }
   }
   real_vkFreeCommandBuffers(device, pool, count, cbs);
}

static VKAPI_ATTR VkResult VKAPI_CALL d_queue_submit(VkQueue queue, uint32_t count, const VkSubmitInfo *infos, VkFence fence)
{
   uint32_t i, j;
   if (retro_atomic_load_acquire_int(&s_running) && !on_recorder())
   {
      for (i = 0; i < count; i++)
      {
         for (j = 0; j < infos[i].commandBufferCount; j++)
         {
            if (registered(infos[i].pCommandBuffers[j]))
            {
               /* All of it made before the driver has it */
               vk_defer_drain();
               i = count;
               break;
            }
         }
      }
      drain_updates();
   }
   return real_vkQueueSubmit(queue, count, infos, fence);
}

/* The descriptor info a write's type points to: its size, 0 for a type
 * the ring does not carry (made straight away then) */
static size_t write_info_bytes(const VkWriteDescriptorSet *w)
{
   if (w->pNext)
      return 0;
   switch (w->descriptorType)
   {
      case VK_DESCRIPTOR_TYPE_SAMPLER:
      case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
      case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
      case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
      case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
         return w->pImageInfo ? w->descriptorCount * sizeof(VkDescriptorImageInfo) : 0;
      case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
      case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
      case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
      case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
         return w->pBufferInfo ? w->descriptorCount * sizeof(VkDescriptorBufferInfo) : 0;
      case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
      case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
         return w->pTexelBufferView ? w->descriptorCount * sizeof(VkBufferView) : 0;
      default:
         break;
   }
   return 0;
}

static const void *write_info(const VkWriteDescriptorSet *w)
{
   switch (w->descriptorType)
   {
      case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
      case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
      case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
      case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
         return w->pBufferInfo;
      case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
      case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
         return w->pTexelBufferView;
      default:
         break;
   }
   return w->pImageInfo;
}

/* The producer's descriptor-set updates go through the ring too: the
 * driver's share of them (writing each descriptor) is made by the
 * recorder, in order with the binds and draws that use the sets, and
 * before any submit of the producer's */
static VKAPI_ATTR void VKAPI_CALL d_update_sets(VkDevice device, uint32_t write_count, const VkWriteDescriptorSet *writes,
      uint32_t copy_count, const VkCopyDescriptorSet *copies)
{
   writer_t w;
   a_update_sets_t *a;
   size_t total;
   uint32_t i;

   if (!retro_atomic_load_acquire_int(&s_running) || sthread_get_current_thread_id() != s_producer)
   {
      real_vkUpdateDescriptorSets(device, write_count, writes, copy_count, copies);
      return;
   }

   total = PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(sizeof(a_update_sets_t))
      + PK_ALIGN(write_count * sizeof(VkWriteDescriptorSet)) + PK_ALIGN(copy_count * sizeof(VkCopyDescriptorSet));
   for (i = 0; i < write_count; i++)
   {
      const size_t bytes = write_info_bytes(&writes[i]);
      if (!bytes)
         break;
      total += PK_ALIGN(bytes);
   }

   if (i < write_count || total > s_size / 4)
   {
      /* A kind the ring does not carry: after the ring, straight away */
      vk_defer_drain();
      real_vkUpdateDescriptorSets(device, write_count, writes, copy_count, copies);
      return;
   }

   w_begin(&w, OP_UPDATE_DESCRIPTOR_SETS, NULL, total);
   a = (a_update_sets_t*)w_args(&w, sizeof(*a));
   a->device = device;
   a->write_count = write_count;
   a->copy_count = copy_count;
   w_put(&w, writes, write_count * sizeof(VkWriteDescriptorSet));
   w_put(&w, copies, copy_count * sizeof(VkCopyDescriptorSet));
   for (i = 0; i < write_count; i++)
      w_put(&w, write_info(&writes[i]), write_info_bytes(&writes[i]));
   w_end(&w, 0);
   retro_atomic_store_relaxed_int(&s_updates, 1);
}

/* Waits that must see the producer's submits made: after the ring */
static VKAPI_ATTR VkResult VKAPI_CALL d_device_wait_idle(VkDevice device)
{
   if (retro_atomic_load_acquire_int(&s_running) && !on_recorder())
      vk_defer_drain();
   return real_vkDeviceWaitIdle(device);
}

static VKAPI_ATTR VkResult VKAPI_CALL d_queue_wait_idle(VkQueue queue)
{
   if (retro_atomic_load_acquire_int(&s_running) && !on_recorder())
      vk_defer_drain();
   return real_vkQueueWaitIdle(queue);
}

static VKAPI_ATTR VkResult VKAPI_CALL d_get_query_results(VkDevice device, VkQueryPool pool, uint32_t first, uint32_t count,
      size_t size, void *data, VkDeviceSize stride, VkQueryResultFlags flags)
{
   /* Waited for: the queries' submit must have been made */
   if ((flags & VK_QUERY_RESULT_WAIT_BIT) && retro_atomic_load_acquire_int(&s_running)
         && !on_recorder())
      vk_defer_drain();
   return real_vkGetQueryPoolResults(device, pool, first, count, size, data, stride, flags);
}

static VKAPI_ATTR VkResult VKAPI_CALL d_reset_pool(VkDevice device, VkDescriptorPool pool, VkDescriptorPoolResetFlags flags)
{
   if (retro_atomic_load_acquire_int(&s_running))
      vk_defer_drain();
   return real_vkResetDescriptorPool(device, pool, flags);
}

static VKAPI_ATTR void VKAPI_CALL d_destroy_pool(VkDevice device, VkDescriptorPool pool, const VkAllocationCallbacks *allocator)
{
   if (retro_atomic_load_acquire_int(&s_running))
      vk_defer_drain();
   real_vkDestroyDescriptorPool(device, pool, allocator);
}

static VKAPI_ATTR void VKAPI_CALL d_begin_query(VkCommandBuffer cb, VkQueryPool pool, uint32_t query, VkQueryControlFlags flags)
{
   a_query_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdBeginQuery(cb, pool, query, flags); return; }
   a = (a_query_t*)simple_begin(&w, OP_BEGIN_QUERY, cb, sizeof(*a));
   a->pool = pool; a->query = query; a->flags = flags;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_end_query(VkCommandBuffer cb, VkQueryPool pool, uint32_t query)
{
   a_query_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdEndQuery(cb, pool, query); return; }
   a = (a_query_t*)simple_begin(&w, OP_END_QUERY, cb, sizeof(*a));
   a->pool = pool; a->query = query; a->flags = 0;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_begin_render_pass(VkCommandBuffer cb, const VkRenderPassBeginInfo *info, VkSubpassContents contents)
{
   writer_t w;
   a_render_pass_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdBeginRenderPass(cb, info, contents); return; }
   a.info = *info;
   a.info.pNext = NULL;
   a.contents = contents;
   arrays[0] = info->clearValueCount * sizeof(VkClearValue);
   w_begin(&w, OP_BEGIN_RENDER_PASS, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, info->pClearValues, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_end_render_pass(VkCommandBuffer cb)
{
   a_draw_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdEndRenderPass(cb); return; }
   a = (a_draw_t*)simple_begin(&w, OP_END_RENDER_PASS, cb, sizeof(*a));
   memset(a, 0, sizeof(*a));
   w_end(&w, 0);
}

static void xfb(unsigned op, VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers,
      const VkDeviceSize *offsets, const VkDeviceSize *sizes)
{
   writer_t w;
   a_xfb_t a;
   size_t arrays[3];
   a.first = first; a.count = count;
   a.has_buffers = buffers != NULL; a.has_offsets = offsets != NULL; a.has_sizes = sizes != NULL;
   arrays[0] = buffers ? count * sizeof(VkBuffer) : 0;
   arrays[1] = offsets ? count * sizeof(VkDeviceSize) : 0;
   arrays[2] = sizes ? count * sizeof(VkDeviceSize) : 0;
   w_begin(&w, op, cb, size_of(sizeof(a), arrays, 3));
   w_put(&w, &a, sizeof(a));
   w_put(&w, buffers, arrays[0]);
   w_put(&w, offsets, arrays[1]);
   w_put(&w, sizes, arrays[2]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_begin_xfb(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets)
{
   if (!deferred(cb)) { real_vkCmdBeginTransformFeedbackEXT(cb, first, count, buffers, offsets); return; }
   xfb(OP_BEGIN_XFB, cb, first, count, buffers, offsets, NULL);
}

static VKAPI_ATTR void VKAPI_CALL d_end_xfb(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets)
{
   if (!deferred(cb)) { real_vkCmdEndTransformFeedbackEXT(cb, first, count, buffers, offsets); return; }
   xfb(OP_END_XFB, cb, first, count, buffers, offsets, NULL);
}

static VKAPI_ATTR void VKAPI_CALL d_bind_xfb(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets, const VkDeviceSize *sizes)
{
   if (!deferred(cb)) { real_vkCmdBindTransformFeedbackBuffersEXT(cb, first, count, buffers, offsets, sizes); return; }
   xfb(OP_BIND_XFB_BUFFERS, cb, first, count, buffers, offsets, sizes);
}

static VKAPI_ATTR void VKAPI_CALL d_bind_sets(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipelineLayout layout,
      uint32_t first, uint32_t count, const VkDescriptorSet *sets, uint32_t dyn_count, const uint32_t *dyn)
{
   writer_t w;
   a_bind_sets_t *a;
   size_t arrays[2];
   if (!deferred(cb)) { real_vkCmdBindDescriptorSets(cb, point, layout, first, count, sets, dyn_count, dyn); return; }
   arrays[0] = count * sizeof(VkDescriptorSet);
   arrays[1] = dyn_count * sizeof(uint32_t);
   w_begin(&w, OP_BIND_DESCRIPTOR_SETS, cb, size_of(sizeof(*a), arrays, 2));
   a = (a_bind_sets_t*)w_args(&w, sizeof(*a));
   a->point = point; a->layout = layout; a->first = first; a->count = count; a->dyn_count = dyn_count;
   w_put(&w, sets, arrays[0]);
   w_put(&w, dyn, arrays[1]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_bind_index(VkCommandBuffer cb, VkBuffer buffer, VkDeviceSize offset, VkIndexType type)
{
   a_index_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdBindIndexBuffer(cb, buffer, offset, type); return; }
   a = (a_index_t*)simple_begin(&w, OP_BIND_INDEX_BUFFER, cb, sizeof(*a));
   a->buffer = buffer; a->offset = offset; a->type = type;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_bind_pipeline(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipeline pipeline)
{
   a_pipeline_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdBindPipeline(cb, point, pipeline); return; }
   a = (a_pipeline_t*)simple_begin(&w, OP_BIND_PIPELINE, cb, sizeof(*a));
   a->point = point; a->pipeline = pipeline;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_bind_vertex(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkBuffer *buffers, const VkDeviceSize *offsets)
{
   writer_t w;
   a_first_count_t *a;
   size_t arrays[2];
   if (!deferred(cb)) { real_vkCmdBindVertexBuffers(cb, first, count, buffers, offsets); return; }
   arrays[0] = count * sizeof(VkBuffer);
   arrays[1] = count * sizeof(VkDeviceSize);
   w_begin(&w, OP_BIND_VERTEX_BUFFERS, cb, size_of(sizeof(*a), arrays, 2));
   a = (a_first_count_t*)w_args(&w, sizeof(*a));
   a->first = first; a->count = count;
   w_put(&w, buffers, arrays[0]);
   w_put(&w, offsets, arrays[1]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_blit(VkCommandBuffer cb, VkImage src, VkImageLayout src_layout, VkImage dst,
      VkImageLayout dst_layout, uint32_t count, const VkImageBlit *regions, VkFilter filter)
{
   writer_t w;
   a_blit_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdBlitImage(cb, src, src_layout, dst, dst_layout, count, regions, filter); return; }
   a.src = src; a.src_layout = src_layout; a.dst = dst; a.dst_layout = dst_layout; a.count = count; a.filter = filter;
   arrays[0] = count * sizeof(VkImageBlit);
   w_begin(&w, OP_BLIT_IMAGE, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, regions, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_clear_attachments(VkCommandBuffer cb, uint32_t att_count, const VkClearAttachment *atts,
      uint32_t rect_count, const VkClearRect *rects)
{
   writer_t w;
   a_clear_att_t a;
   size_t arrays[2];
   if (!deferred(cb)) { real_vkCmdClearAttachments(cb, att_count, atts, rect_count, rects); return; }
   a.att_count = att_count; a.rect_count = rect_count;
   arrays[0] = att_count * sizeof(VkClearAttachment);
   arrays[1] = rect_count * sizeof(VkClearRect);
   w_begin(&w, OP_CLEAR_ATTACHMENTS, cb, size_of(sizeof(a), arrays, 2));
   w_put(&w, &a, sizeof(a));
   w_put(&w, atts, arrays[0]);
   w_put(&w, rects, arrays[1]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_clear_color(VkCommandBuffer cb, VkImage image, VkImageLayout layout,
      const VkClearColorValue *color, uint32_t count, const VkImageSubresourceRange *ranges)
{
   writer_t w;
   a_clear_color_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdClearColorImage(cb, image, layout, color, count, ranges); return; }
   a.image = image; a.layout = layout; a.color = *color; a.count = count;
   arrays[0] = count * sizeof(VkImageSubresourceRange);
   w_begin(&w, OP_CLEAR_COLOR_IMAGE, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, ranges, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_clear_ds(VkCommandBuffer cb, VkImage image, VkImageLayout layout,
      const VkClearDepthStencilValue *value, uint32_t count, const VkImageSubresourceRange *ranges)
{
   writer_t w;
   a_clear_ds_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdClearDepthStencilImage(cb, image, layout, value, count, ranges); return; }
   a.image = image; a.layout = layout; a.value = *value; a.count = count;
   arrays[0] = count * sizeof(VkImageSubresourceRange);
   w_begin(&w, OP_CLEAR_DEPTH_STENCIL_IMAGE, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, ranges, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_copy_buffer(VkCommandBuffer cb, VkBuffer src, VkBuffer dst, uint32_t count, const VkBufferCopy *regions)
{
   writer_t w;
   a_copy_buffer_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdCopyBuffer(cb, src, dst, count, regions); return; }
   a.src = src; a.dst = dst; a.count = count;
   arrays[0] = count * sizeof(VkBufferCopy);
   w_begin(&w, OP_COPY_BUFFER, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, regions, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_buffer_to_image(VkCommandBuffer cb, VkBuffer src, VkImage dst, VkImageLayout layout,
      uint32_t count, const VkBufferImageCopy *regions)
{
   writer_t w;
   a_buffer_to_image_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdCopyBufferToImage(cb, src, dst, layout, count, regions); return; }
   a.src = src; a.dst = dst; a.layout = layout; a.count = count;
   arrays[0] = count * sizeof(VkBufferImageCopy);
   w_begin(&w, OP_COPY_BUFFER_TO_IMAGE, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, regions, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_copy_image(VkCommandBuffer cb, VkImage src, VkImageLayout src_layout, VkImage dst,
      VkImageLayout dst_layout, uint32_t count, const VkImageCopy *regions)
{
   writer_t w;
   a_copy_image_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdCopyImage(cb, src, src_layout, dst, dst_layout, count, regions); return; }
   a.src = src; a.src_layout = src_layout; a.dst = dst; a.dst_layout = dst_layout; a.count = count;
   arrays[0] = count * sizeof(VkImageCopy);
   w_begin(&w, OP_COPY_IMAGE, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, regions, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_image_to_buffer(VkCommandBuffer cb, VkImage src, VkImageLayout layout, VkBuffer dst,
      uint32_t count, const VkBufferImageCopy *regions)
{
   writer_t w;
   a_image_to_buffer_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdCopyImageToBuffer(cb, src, layout, dst, count, regions); return; }
   a.src = src; a.layout = layout; a.dst = dst; a.count = count;
   arrays[0] = count * sizeof(VkBufferImageCopy);
   w_begin(&w, OP_COPY_IMAGE_TO_BUFFER, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, regions, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_query_results(VkCommandBuffer cb, VkQueryPool pool, uint32_t first, uint32_t count,
      VkBuffer dst, VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags)
{
   a_query_results_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdCopyQueryPoolResults(cb, pool, first, count, dst, offset, stride, flags); return; }
   a = (a_query_results_t*)simple_begin(&w, OP_COPY_QUERY_POOL_RESULTS, cb, sizeof(*a));
   a->pool = pool; a->first = first; a->count = count; a->dst = dst; a->offset = offset; a->stride = stride; a->flags = flags;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_dispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z)
{
   a_dispatch_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdDispatch(cb, x, y, z); return; }
   a = (a_dispatch_t*)simple_begin(&w, OP_DISPATCH, cb, sizeof(*a));
   a->x = x; a->y = y; a->z = z;
   w_end(&w, 1);
}

static VKAPI_ATTR void VKAPI_CALL d_draw(VkCommandBuffer cb, uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance)
{
   a_draw_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdDraw(cb, vertex_count, instance_count, first_vertex, first_instance); return; }
   a = (a_draw_t*)simple_begin(&w, OP_DRAW, cb, sizeof(*a));
   a->vertex_count = vertex_count; a->instance_count = instance_count; a->first_vertex = first_vertex; a->first_instance = first_instance;
   w_end(&w, 1);
}

static VKAPI_ATTR void VKAPI_CALL d_draw_indexed(VkCommandBuffer cb, uint32_t index_count, uint32_t instance_count, uint32_t first_index,
      int32_t vertex_offset, uint32_t first_instance)
{
   a_draw_indexed_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdDrawIndexed(cb, index_count, instance_count, first_index, vertex_offset, first_instance); return; }
   a = (a_draw_indexed_t*)simple_begin(&w, OP_DRAW_INDEXED, cb, sizeof(*a));
   a->index_count = index_count; a->instance_count = instance_count; a->first_index = first_index;
   a->vertex_offset = vertex_offset; a->first_instance = first_instance;
   w_end(&w, 1);
}

static VKAPI_ATTR void VKAPI_CALL d_fill(VkCommandBuffer cb, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, uint32_t data)
{
   a_fill_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdFillBuffer(cb, buffer, offset, size, data); return; }
   a = (a_fill_t*)simple_begin(&w, OP_FILL_BUFFER, cb, sizeof(*a));
   a->buffer = buffer; a->offset = offset; a->size = size; a->data = data;
   w_end(&w, 0);
}

static void put_barriers(writer_t *w, uint32_t mem, const VkMemoryBarrier *m, uint32_t buf,
      const VkBufferMemoryBarrier *b, uint32_t img, const VkImageMemoryBarrier *i)
{
   w_put(w, m, mem * sizeof(*m));
   w_put(w, b, buf * sizeof(*b));
   w_put(w, i, img * sizeof(*i));
}

static VKAPI_ATTR void VKAPI_CALL d_barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst,
      VkDependencyFlags flags, uint32_t mem, const VkMemoryBarrier *m, uint32_t buf, const VkBufferMemoryBarrier *b,
      uint32_t img, const VkImageMemoryBarrier *i)
{
   writer_t w;
   a_barrier_t a;
   size_t arrays[3];
   if (!deferred(cb)) { real_vkCmdPipelineBarrier(cb, src, dst, flags, mem, m, buf, b, img, i); return; }
   a.src = src; a.dst = dst; a.flags = flags; a.mem = mem; a.buf = buf; a.img = img;
   arrays[0] = mem * sizeof(*m); arrays[1] = buf * sizeof(*b); arrays[2] = img * sizeof(*i);
   w_begin(&w, OP_PIPELINE_BARRIER, cb, size_of(sizeof(a), arrays, 3));
   w_put(&w, &a, sizeof(a));
   put_barriers(&w, mem, m, buf, b, img, i);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_push_constants(VkCommandBuffer cb, VkPipelineLayout layout, VkShaderStageFlags stages,
      uint32_t offset, uint32_t size, const void *values)
{
   writer_t w;
   a_push_t *a;
   size_t total;
   if (!deferred(cb)) { real_vkCmdPushConstants(cb, layout, stages, offset, size, values); return; }
   total = PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(sizeof(a_push_t)) + PK_ALIGN(size);
   w_begin(&w, OP_PUSH_CONSTANTS, cb, total);
   a = (a_push_t*)w_args(&w, sizeof(*a));
   a->layout = layout;
   a->stages = stages;
   a->offset = offset;
   a->size = size;
   w_put(&w, values, size);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_reset_query_pool(VkCommandBuffer cb, VkQueryPool pool, uint32_t first, uint32_t count)
{
   a_query_results_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdResetQueryPool(cb, pool, first, count); return; }
   a = (a_query_results_t*)simple_begin(&w, OP_RESET_QUERY_POOL, cb, sizeof(*a));
   memset(a, 0, sizeof(*a));
   a->pool = pool; a->first = first; a->count = count;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_blend_constants(VkCommandBuffer cb, const float values[4])
{
   a_blend_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetBlendConstants(cb, values); return; }
   a = (a_blend_t*)simple_begin(&w, OP_SET_BLEND_CONSTANTS, cb, sizeof(*a));
   memcpy(a->values, values, sizeof(a->values));
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_depth_bias(VkCommandBuffer cb, float constant, float clamp, float slope)
{
   a_floats_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetDepthBias(cb, constant, clamp, slope); return; }
   a = (a_floats_t*)simple_begin(&w, OP_SET_DEPTH_BIAS, cb, sizeof(*a));
   a->a = constant; a->b = clamp; a->c = slope;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_depth_bounds(VkCommandBuffer cb, float lo, float hi)
{
   a_floats_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetDepthBounds(cb, lo, hi); return; }
   a = (a_floats_t*)simple_begin(&w, OP_SET_DEPTH_BOUNDS, cb, sizeof(*a));
   a->a = lo; a->b = hi; a->c = 0.0f;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_set_event(VkCommandBuffer cb, VkEvent event, VkPipelineStageFlags stages)
{
   a_set_event_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetEvent(cb, event, stages); return; }
   a = (a_set_event_t*)simple_begin(&w, OP_SET_EVENT, cb, sizeof(*a));
   a->event = event; a->stages = stages;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_line_width(VkCommandBuffer cb, float width)
{
   a_floats_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetLineWidth(cb, width); return; }
   a = (a_floats_t*)simple_begin(&w, OP_SET_LINE_WIDTH, cb, sizeof(*a));
   a->a = width; a->b = a->c = 0.0f;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_scissor(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkRect2D *rects)
{
   writer_t w;
   a_first_count_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdSetScissor(cb, first, count, rects); return; }
   a.first = first; a.count = count;
   arrays[0] = count * sizeof(VkRect2D);
   w_begin(&w, OP_SET_SCISSOR, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, rects, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_viewport(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkViewport *viewports)
{
   writer_t w;
   a_first_count_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdSetViewport(cb, first, count, viewports); return; }
   a.first = first; a.count = count;
   arrays[0] = count * sizeof(VkViewport);
   w_begin(&w, OP_SET_VIEWPORT, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, viewports, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_stencil_compare(VkCommandBuffer cb, VkStencilFaceFlags faces, uint32_t value)
{
   a_stencil_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetStencilCompareMask(cb, faces, value); return; }
   a = (a_stencil_t*)simple_begin(&w, OP_SET_STENCIL_COMPARE_MASK, cb, sizeof(*a));
   a->faces = faces; a->value = value;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_stencil_reference(VkCommandBuffer cb, VkStencilFaceFlags faces, uint32_t value)
{
   a_stencil_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetStencilReference(cb, faces, value); return; }
   a = (a_stencil_t*)simple_begin(&w, OP_SET_STENCIL_REFERENCE, cb, sizeof(*a));
   a->faces = faces; a->value = value;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_stencil_write(VkCommandBuffer cb, VkStencilFaceFlags faces, uint32_t value)
{
   a_stencil_t *a;
   writer_t w;
   if (!deferred(cb)) { real_vkCmdSetStencilWriteMask(cb, faces, value); return; }
   a = (a_stencil_t*)simple_begin(&w, OP_SET_STENCIL_WRITE_MASK, cb, sizeof(*a));
   a->faces = faces; a->value = value;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_update_buffer(VkCommandBuffer cb, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, const void *data)
{
   writer_t w;
   a_update_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_vkCmdUpdateBuffer(cb, buffer, offset, size, data); return; }
   a.buffer = buffer; a.offset = offset; a.size = size;
   arrays[0] = (size_t)size;
   w_begin(&w, OP_UPDATE_BUFFER, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, data, arrays[0]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_wait_events(VkCommandBuffer cb, uint32_t events, const VkEvent *ev, VkPipelineStageFlags src,
      VkPipelineStageFlags dst, uint32_t mem, const VkMemoryBarrier *m, uint32_t buf, const VkBufferMemoryBarrier *b,
      uint32_t img, const VkImageMemoryBarrier *i)
{
   writer_t w;
   a_wait_events_t a;
   size_t arrays[4];
   if (!deferred(cb)) { real_vkCmdWaitEvents(cb, events, ev, src, dst, mem, m, buf, b, img, i); return; }
   a.events = events; a.src = src; a.dst = dst; a.mem = mem; a.buf = buf; a.img = img;
   arrays[0] = events * sizeof(VkEvent);
   arrays[1] = mem * sizeof(*m); arrays[2] = buf * sizeof(*b); arrays[3] = img * sizeof(*i);
   w_begin(&w, OP_WAIT_EVENTS, cb, size_of(sizeof(a), arrays, 4));
   w_put(&w, &a, sizeof(a));
   w_put(&w, ev, arrays[0]);
   put_barriers(&w, mem, m, buf, b, img, i);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_begin_conditional(VkCommandBuffer cb, const VkConditionalRenderingBeginInfoEXT *info)
{
   a_conditional_t *a;
   writer_t w;
   if (!deferred(cb)) { real_begin_conditional(cb, info); return; }
   a = (a_conditional_t*)simple_begin(&w, OP_BEGIN_CONDITIONAL, cb, sizeof(*a));
   a->info = *info;
   a->info.pNext = NULL;
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_end_conditional(VkCommandBuffer cb)
{
   a_draw_t *a;
   writer_t w;
   if (!deferred(cb)) { real_end_conditional(cb); return; }
   a = (a_draw_t*)simple_begin(&w, OP_END_CONDITIONAL, cb, sizeof(*a));
   memset(a, 0, sizeof(*a));
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_debug_label(VkCommandBuffer cb, const VkDebugUtilsLabelEXT *label)
{
   writer_t w;
   a_label_t a;
   size_t arrays[1];
   if (!deferred(cb)) { real_debug_label(cb, label); return; }
   a.label = *label;
   a.label.pNext = NULL;
   a.name_bytes = label->pLabelName ? strlen(label->pLabelName) + 1 : 0;
   arrays[0] = a.name_bytes;
   w_begin(&w, OP_DEBUG_LABEL, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   w_put(&w, label->pLabelName, a.name_bytes);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_set_event2(VkCommandBuffer cb, VkEvent event, const VkDependencyInfo *dep)
{
   writer_t w;
   a_event_t a;
   if (!deferred(cb)) { real_set_event2(cb, event, dep); return; }
   a.event = event;
   w_begin(&w, OP_SET_EVENT2, cb, PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(sizeof(a)) + dependency_bytes(dep));
   w_put(&w, &a, sizeof(a));
   put_dependency(&w, dep);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_wait_events2(VkCommandBuffer cb, uint32_t events, const VkEvent *ev, const VkDependencyInfo *deps)
{
   writer_t w;
   a_events_t a;
   size_t total;
   uint32_t k;
   if (!deferred(cb)) { real_wait_events2(cb, events, ev, deps); return; }
   a.events = events;
   total = PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(sizeof(a)) + PK_ALIGN(events * sizeof(VkEvent));
   for (k = 0; k < events; k++)
      total += dependency_bytes(&deps[k]);
   w_begin(&w, OP_WAIT_EVENTS2, cb, total);
   w_put(&w, &a, sizeof(a));
   w_put(&w, ev, events * sizeof(VkEvent));
   for (k = 0; k < events; k++)
      put_dependency(&w, &deps[k]);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_pipeline_barrier2(VkCommandBuffer cb, const VkDependencyInfo *dep)
{
   writer_t w;
   if (!deferred(cb)) { real_pipeline_barrier2(cb, dep); return; }
   w_begin(&w, OP_PIPELINE_BARRIER2, cb, PK_ALIGN(sizeof(pk_header_t)) + dependency_bytes(dep));
   put_dependency(&w, dep);
   w_end(&w, 0);
}

static VKAPI_ATTR void VKAPI_CALL d_draw_multi(VkCommandBuffer cb, uint32_t count, const VkMultiDrawInfoEXT *draws,
      uint32_t instance_count, uint32_t first_instance, uint32_t stride)
{
   writer_t w;
   a_multi_t a;
   size_t arrays[1];
   uint32_t k;
   if (!deferred(cb)) { real_draw_multi(cb, count, draws, instance_count, first_instance, stride); return; }
   a.count = count; a.instance_count = instance_count; a.first_instance = first_instance;
   a.stride = sizeof(VkMultiDrawInfoEXT); a.has_offset = 0; a.offset = 0;
   arrays[0] = count * sizeof(VkMultiDrawInfoEXT);
   w_begin(&w, OP_DRAW_MULTI, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   /* Packed: the stride may leave room between them */
   for (k = 0; k < count; k++)
      memcpy(w.base + w.used + k * sizeof(VkMultiDrawInfoEXT), (const unsigned char*)draws + k * stride, sizeof(VkMultiDrawInfoEXT));
   w.used += PK_ALIGN(arrays[0]);
   w_end(&w, 1);
}

static VKAPI_ATTR void VKAPI_CALL d_draw_multi_indexed(VkCommandBuffer cb, uint32_t count, const VkMultiDrawIndexedInfoEXT *draws,
      uint32_t instance_count, uint32_t first_instance, uint32_t stride, const int32_t *vertex_offset)
{
   writer_t w;
   a_multi_t a;
   size_t arrays[1];
   uint32_t k;
   if (!deferred(cb)) { real_draw_multi_indexed(cb, count, draws, instance_count, first_instance, stride, vertex_offset); return; }
   a.count = count; a.instance_count = instance_count; a.first_instance = first_instance;
   a.stride = sizeof(VkMultiDrawIndexedInfoEXT); a.has_offset = vertex_offset != NULL; a.offset = vertex_offset ? *vertex_offset : 0;
   arrays[0] = count * sizeof(VkMultiDrawIndexedInfoEXT);
   w_begin(&w, OP_DRAW_MULTI_INDEXED, cb, size_of(sizeof(a), arrays, 1));
   w_put(&w, &a, sizeof(a));
   for (k = 0; k < count; k++)
      memcpy(w.base + w.used + k * sizeof(VkMultiDrawIndexedInfoEXT), (const unsigned char*)draws + k * stride, sizeof(VkMultiDrawIndexedInfoEXT));
   w.used += PK_ALIGN(arrays[0]);
   w_end(&w, 1);
}

/* ------------------------------------------------------------------ */
/* the recorder                                                       */
/* ------------------------------------------------------------------ */

static void play(const pk_header_t *h)
{
   reader_t r;
   const VkCommandBuffer cb = h->cb;
   r.p = (const unsigned char*)h + PK_ALIGN(sizeof(pk_header_t));

   switch (h->op)
   {
      case OP_BEGIN_CB:
      {
         const a_begin_cb_t *a = (const a_begin_cb_t*)r_get(&r, sizeof(*a));
         VkCommandBufferBeginInfo info;
         memset(&info, 0, sizeof(info));
         info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
         info.flags = a->flags;
         real_vkBeginCommandBuffer(cb, &info);
         break;
      }
      case OP_END_CB: real_vkEndCommandBuffer(cb); break;
      case OP_RESET_CB:
      {
         const a_reset_cb_t *a = (const a_reset_cb_t*)r_get(&r, sizeof(*a));
         real_vkResetCommandBuffer(cb, a->flags);
         break;
      }
      case OP_BEGIN_QUERY:
      {
         const a_query_t *a = (const a_query_t*)r_get(&r, sizeof(*a));
         real_vkCmdBeginQuery(cb, a->pool, a->query, a->flags);
         break;
      }
      case OP_END_QUERY:
      {
         const a_query_t *a = (const a_query_t*)r_get(&r, sizeof(*a));
         real_vkCmdEndQuery(cb, a->pool, a->query);
         break;
      }
      case OP_BEGIN_RENDER_PASS:
      {
         const a_render_pass_t *a = (const a_render_pass_t*)r_get(&r, sizeof(*a));
         VkRenderPassBeginInfo info = a->info;
         info.pClearValues = (const VkClearValue*)r_get(&r, info.clearValueCount * sizeof(VkClearValue));
         real_vkCmdBeginRenderPass(cb, &info, a->contents);
         break;
      }
      case OP_END_RENDER_PASS: real_vkCmdEndRenderPass(cb); break;
      case OP_BEGIN_XFB:
      case OP_END_XFB:
      case OP_BIND_XFB_BUFFERS:
      {
         const a_xfb_t *a = (const a_xfb_t*)r_get(&r, sizeof(*a));
         const VkBuffer *buffers = (const VkBuffer*)r_get(&r, a->has_buffers ? a->count * sizeof(VkBuffer) : 0);
         const VkDeviceSize *offsets = (const VkDeviceSize*)r_get(&r, a->has_offsets ? a->count * sizeof(VkDeviceSize) : 0);
         const VkDeviceSize *sizes = (const VkDeviceSize*)r_get(&r, a->has_sizes ? a->count * sizeof(VkDeviceSize) : 0);
         if (h->op == OP_BEGIN_XFB)
            real_vkCmdBeginTransformFeedbackEXT(cb, a->first, a->count, a->has_buffers ? buffers : NULL, a->has_offsets ? offsets : NULL);
         else if (h->op == OP_END_XFB)
            real_vkCmdEndTransformFeedbackEXT(cb, a->first, a->count, a->has_buffers ? buffers : NULL, a->has_offsets ? offsets : NULL);
         else
            real_vkCmdBindTransformFeedbackBuffersEXT(cb, a->first, a->count, buffers, offsets, a->has_sizes ? sizes : NULL);
         break;
      }
      case OP_BIND_DESCRIPTOR_SETS:
      {
         const a_bind_sets_t *a = (const a_bind_sets_t*)r_get(&r, sizeof(*a));
         const VkDescriptorSet *sets = (const VkDescriptorSet*)r_get(&r, a->count * sizeof(VkDescriptorSet));
         const uint32_t *dyn = (const uint32_t*)r_get(&r, a->dyn_count * sizeof(uint32_t));
         real_vkCmdBindDescriptorSets(cb, a->point, a->layout, a->first, a->count, sets, a->dyn_count, a->dyn_count ? dyn : NULL);
         break;
      }
      case OP_BIND_INDEX_BUFFER:
      {
         const a_index_t *a = (const a_index_t*)r_get(&r, sizeof(*a));
         real_vkCmdBindIndexBuffer(cb, a->buffer, a->offset, a->type);
         break;
      }
      case OP_BIND_PIPELINE:
      {
         const a_pipeline_t *a = (const a_pipeline_t*)r_get(&r, sizeof(*a));
         real_vkCmdBindPipeline(cb, a->point, a->pipeline);
         break;
      }
      case OP_BIND_VERTEX_BUFFERS:
      {
         const a_first_count_t *a = (const a_first_count_t*)r_get(&r, sizeof(*a));
         const VkBuffer *buffers = (const VkBuffer*)r_get(&r, a->count * sizeof(VkBuffer));
         const VkDeviceSize *offsets = (const VkDeviceSize*)r_get(&r, a->count * sizeof(VkDeviceSize));
         real_vkCmdBindVertexBuffers(cb, a->first, a->count, buffers, offsets);
         break;
      }
      case OP_BLIT_IMAGE:
      {
         const a_blit_t *a = (const a_blit_t*)r_get(&r, sizeof(*a));
         real_vkCmdBlitImage(cb, a->src, a->src_layout, a->dst, a->dst_layout, a->count,
               (const VkImageBlit*)r_get(&r, a->count * sizeof(VkImageBlit)), a->filter);
         break;
      }
      case OP_CLEAR_ATTACHMENTS:
      {
         const a_clear_att_t *a = (const a_clear_att_t*)r_get(&r, sizeof(*a));
         const VkClearAttachment *atts = (const VkClearAttachment*)r_get(&r, a->att_count * sizeof(VkClearAttachment));
         const VkClearRect *rects = (const VkClearRect*)r_get(&r, a->rect_count * sizeof(VkClearRect));
         real_vkCmdClearAttachments(cb, a->att_count, atts, a->rect_count, rects);
         break;
      }
      case OP_CLEAR_COLOR_IMAGE:
      {
         const a_clear_color_t *a = (const a_clear_color_t*)r_get(&r, sizeof(*a));
         real_vkCmdClearColorImage(cb, a->image, a->layout, &a->color, a->count,
               (const VkImageSubresourceRange*)r_get(&r, a->count * sizeof(VkImageSubresourceRange)));
         break;
      }
      case OP_CLEAR_DEPTH_STENCIL_IMAGE:
      {
         const a_clear_ds_t *a = (const a_clear_ds_t*)r_get(&r, sizeof(*a));
         real_vkCmdClearDepthStencilImage(cb, a->image, a->layout, &a->value, a->count,
               (const VkImageSubresourceRange*)r_get(&r, a->count * sizeof(VkImageSubresourceRange)));
         break;
      }
      case OP_COPY_BUFFER:
      {
         const a_copy_buffer_t *a = (const a_copy_buffer_t*)r_get(&r, sizeof(*a));
         real_vkCmdCopyBuffer(cb, a->src, a->dst, a->count, (const VkBufferCopy*)r_get(&r, a->count * sizeof(VkBufferCopy)));
         break;
      }
      case OP_COPY_BUFFER_TO_IMAGE:
      {
         const a_buffer_to_image_t *a = (const a_buffer_to_image_t*)r_get(&r, sizeof(*a));
         real_vkCmdCopyBufferToImage(cb, a->src, a->dst, a->layout, a->count,
               (const VkBufferImageCopy*)r_get(&r, a->count * sizeof(VkBufferImageCopy)));
         break;
      }
      case OP_COPY_IMAGE:
      {
         const a_copy_image_t *a = (const a_copy_image_t*)r_get(&r, sizeof(*a));
         real_vkCmdCopyImage(cb, a->src, a->src_layout, a->dst, a->dst_layout, a->count,
               (const VkImageCopy*)r_get(&r, a->count * sizeof(VkImageCopy)));
         break;
      }
      case OP_COPY_IMAGE_TO_BUFFER:
      {
         const a_image_to_buffer_t *a = (const a_image_to_buffer_t*)r_get(&r, sizeof(*a));
         real_vkCmdCopyImageToBuffer(cb, a->src, a->layout, a->dst, a->count,
               (const VkBufferImageCopy*)r_get(&r, a->count * sizeof(VkBufferImageCopy)));
         break;
      }
      case OP_COPY_QUERY_POOL_RESULTS:
      {
         const a_query_results_t *a = (const a_query_results_t*)r_get(&r, sizeof(*a));
         real_vkCmdCopyQueryPoolResults(cb, a->pool, a->first, a->count, a->dst, a->offset, a->stride, a->flags);
         break;
      }
      case OP_DISPATCH:
      {
         const a_dispatch_t *a = (const a_dispatch_t*)r_get(&r, sizeof(*a));
         real_vkCmdDispatch(cb, a->x, a->y, a->z);
         break;
      }
      case OP_DRAW:
      {
         const a_draw_t *a = (const a_draw_t*)r_get(&r, sizeof(*a));
         real_vkCmdDraw(cb, a->vertex_count, a->instance_count, a->first_vertex, a->first_instance);
         break;
      }
      case OP_DRAW_INDEXED:
      {
         const a_draw_indexed_t *a = (const a_draw_indexed_t*)r_get(&r, sizeof(*a));
         real_vkCmdDrawIndexed(cb, a->index_count, a->instance_count, a->first_index, a->vertex_offset, a->first_instance);
         break;
      }
      case OP_FILL_BUFFER:
      {
         const a_fill_t *a = (const a_fill_t*)r_get(&r, sizeof(*a));
         real_vkCmdFillBuffer(cb, a->buffer, a->offset, a->size, a->data);
         break;
      }
      case OP_PIPELINE_BARRIER:
      {
         const a_barrier_t *a = (const a_barrier_t*)r_get(&r, sizeof(*a));
         const VkMemoryBarrier *m = (const VkMemoryBarrier*)r_get(&r, a->mem * sizeof(*m));
         const VkBufferMemoryBarrier *b = (const VkBufferMemoryBarrier*)r_get(&r, a->buf * sizeof(*b));
         const VkImageMemoryBarrier *i = (const VkImageMemoryBarrier*)r_get(&r, a->img * sizeof(*i));
         real_vkCmdPipelineBarrier(cb, a->src, a->dst, a->flags, a->mem, a->mem ? m : NULL, a->buf, a->buf ? b : NULL,
               a->img, a->img ? i : NULL);
         break;
      }
      case OP_PUSH_CONSTANTS:
      {
         const a_push_t *a = (const a_push_t*)r_get(&r, sizeof(*a));
         real_vkCmdPushConstants(cb, a->layout, a->stages, a->offset, a->size, r_get(&r, a->size));
         break;
      }
      case OP_RESET_QUERY_POOL:
      {
         const a_query_results_t *a = (const a_query_results_t*)r_get(&r, sizeof(*a));
         real_vkCmdResetQueryPool(cb, a->pool, a->first, a->count);
         break;
      }
      case OP_SET_BLEND_CONSTANTS:
      {
         const a_blend_t *a = (const a_blend_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetBlendConstants(cb, a->values);
         break;
      }
      case OP_SET_DEPTH_BIAS:
      {
         const a_floats_t *a = (const a_floats_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetDepthBias(cb, a->a, a->b, a->c);
         break;
      }
      case OP_SET_DEPTH_BOUNDS:
      {
         const a_floats_t *a = (const a_floats_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetDepthBounds(cb, a->a, a->b);
         break;
      }
      case OP_SET_EVENT:
      {
         const a_set_event_t *a = (const a_set_event_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetEvent(cb, a->event, a->stages);
         break;
      }
      case OP_SET_LINE_WIDTH:
      {
         const a_floats_t *a = (const a_floats_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetLineWidth(cb, a->a);
         break;
      }
      case OP_SET_SCISSOR:
      {
         const a_first_count_t *a = (const a_first_count_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetScissor(cb, a->first, a->count, (const VkRect2D*)r_get(&r, a->count * sizeof(VkRect2D)));
         break;
      }
      case OP_SET_VIEWPORT:
      {
         const a_first_count_t *a = (const a_first_count_t*)r_get(&r, sizeof(*a));
         real_vkCmdSetViewport(cb, a->first, a->count, (const VkViewport*)r_get(&r, a->count * sizeof(VkViewport)));
         break;
      }
      case OP_SET_STENCIL_COMPARE_MASK:
      case OP_SET_STENCIL_REFERENCE:
      case OP_SET_STENCIL_WRITE_MASK:
      {
         const a_stencil_t *a = (const a_stencil_t*)r_get(&r, sizeof(*a));
         if (h->op == OP_SET_STENCIL_COMPARE_MASK)
            real_vkCmdSetStencilCompareMask(cb, a->faces, a->value);
         else if (h->op == OP_SET_STENCIL_REFERENCE)
            real_vkCmdSetStencilReference(cb, a->faces, a->value);
         else
            real_vkCmdSetStencilWriteMask(cb, a->faces, a->value);
         break;
      }
      case OP_UPDATE_BUFFER:
      {
         const a_update_t *a = (const a_update_t*)r_get(&r, sizeof(*a));
         real_vkCmdUpdateBuffer(cb, a->buffer, a->offset, a->size, r_get(&r, (size_t)a->size));
         break;
      }
      case OP_WAIT_EVENTS:
      {
         const a_wait_events_t *a = (const a_wait_events_t*)r_get(&r, sizeof(*a));
         const VkEvent *ev = (const VkEvent*)r_get(&r, a->events * sizeof(VkEvent));
         const VkMemoryBarrier *m = (const VkMemoryBarrier*)r_get(&r, a->mem * sizeof(*m));
         const VkBufferMemoryBarrier *b = (const VkBufferMemoryBarrier*)r_get(&r, a->buf * sizeof(*b));
         const VkImageMemoryBarrier *i = (const VkImageMemoryBarrier*)r_get(&r, a->img * sizeof(*i));
         real_vkCmdWaitEvents(cb, a->events, ev, a->src, a->dst, a->mem, a->mem ? m : NULL, a->buf, a->buf ? b : NULL,
               a->img, a->img ? i : NULL);
         break;
      }
      case OP_BEGIN_CONDITIONAL:
      {
         const a_conditional_t *a = (const a_conditional_t*)r_get(&r, sizeof(*a));
         real_begin_conditional(cb, &a->info);
         break;
      }
      case OP_END_CONDITIONAL: real_end_conditional(cb); break;
      case OP_DEBUG_LABEL:
      {
         const a_label_t *a = (const a_label_t*)r_get(&r, sizeof(*a));
         VkDebugUtilsLabelEXT label = a->label;
         label.pLabelName = a->name_bytes ? (const char*)r_get(&r, a->name_bytes) : NULL;
         real_debug_label(cb, &label);
         break;
      }
      case OP_SET_EVENT2:
      {
         const a_event_t *a = (const a_event_t*)r_get(&r, sizeof(*a));
         VkDependencyInfo dep;
         get_dependency(&r, &dep);
         real_set_event2(cb, a->event, &dep);
         break;
      }
      case OP_WAIT_EVENTS2:
      {
         const a_events_t *a = (const a_events_t*)r_get(&r, sizeof(*a));
         const VkEvent *ev = (const VkEvent*)r_get(&r, a->events * sizeof(VkEvent));
         VkDependencyInfo deps[16];
         uint32_t k, n = a->events < 16 ? a->events : 16;
         for (k = 0; k < a->events; k++)
         {
            VkDependencyInfo skip;
            get_dependency(&r, k < n ? &deps[k] : &skip);
         }
         real_wait_events2(cb, n, ev, deps);
         break;
      }
      case OP_PIPELINE_BARRIER2:
      {
         VkDependencyInfo dep;
         get_dependency(&r, &dep);
         real_pipeline_barrier2(cb, &dep);
         break;
      }
      case OP_DRAW_MULTI:
      {
         const a_multi_t *a = (const a_multi_t*)r_get(&r, sizeof(*a));
         real_draw_multi(cb, a->count, (const VkMultiDrawInfoEXT*)r_get(&r, a->count * sizeof(VkMultiDrawInfoEXT)),
               a->instance_count, a->first_instance, a->stride);
         break;
      }
      case OP_DRAW_MULTI_INDEXED:
      {
         const a_multi_t *a = (const a_multi_t*)r_get(&r, sizeof(*a));
         real_draw_multi_indexed(cb, a->count, (const VkMultiDrawIndexedInfoEXT*)r_get(&r, a->count * sizeof(VkMultiDrawIndexedInfoEXT)),
               a->instance_count, a->first_instance, a->stride, a->has_offset ? &a->offset : NULL);
         break;
      }
      case OP_UPDATE_DESCRIPTOR_SETS:
      {
         const a_update_sets_t *a = (const a_update_sets_t*)r_get(&r, sizeof(*a));
         VkWriteDescriptorSet *writes = (VkWriteDescriptorSet*)r_get(&r, a->write_count * sizeof(VkWriteDescriptorSet));
         const VkCopyDescriptorSet *copies = (const VkCopyDescriptorSet*)r_get(&r, a->copy_count * sizeof(VkCopyDescriptorSet));
         uint32_t i;
         /* Each write's info, where the producer put it */
         for (i = 0; i < a->write_count; i++)
         {
            const void *info = r_get(&r, write_info_bytes(&writes[i]));
            switch (writes[i].descriptorType)
            {
               case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
               case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
               case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
               case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                  writes[i].pBufferInfo = (const VkDescriptorBufferInfo*)info;
                  break;
               case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
               case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
                  writes[i].pTexelBufferView = (const VkBufferView*)info;
                  break;
               default:
                  writes[i].pImageInfo = (const VkDescriptorImageInfo*)info;
                  break;
            }
         }
         real_vkUpdateDescriptorSets(a->device, a->write_count, a->write_count ? writes : NULL,
               a->copy_count, a->copy_count ? copies : NULL);
         break;
      }
      case OP_CALL:
      {
         const a_call_t *a = (const a_call_t*)r_get(&r, sizeof(*a));
         a->fn((void*)r_get(&r, a->size));
         break;
      }
      default:
         break;
   }
}

static void recorder(void *user)
{
   size_t rpos = 0;
   (void)user;
   retro_atomic_store_release_size(&s_recorder, (size_t)sthread_get_current_thread_id());

   for (;;)
   {
      const size_t wpos = retro_atomic_load_acquire_size(&s_write);

      if (rpos == wpos)
      {
         int key;
         if (retro_atomic_load_acquire_int(&s_quit))
            break;
         key = retro_eventcount_prepare_wait(&s_work);
         if (retro_atomic_load_acquire_size(&s_write) != rpos || retro_atomic_load_acquire_int(&s_quit))
         {
            retro_eventcount_cancel_wait(&s_work);
            continue;
         }
         retro_eventcount_commit_wait(&s_work, key);
         continue;
      }

      while (rpos != wpos)
      {
         const pk_header_t *h = (const pk_header_t*)(s_ring + rpos % s_size);
         if (h->op != OP_PAD)
            play(h);
         rpos += h->size;
      }

      retro_atomic_store_release_size(&s_read, rpos);
      retro_eventcount_notify(&s_progress);
   }
}

/* ------------------------------------------------------------------ */
/* control                                                            */
/* ------------------------------------------------------------------ */

#define SWAP_CORE(name) real_##name = name;
#define RESTORE_CORE(name) name = real_##name;

int vk_defer_start(const vk_defer_ext_t *ext, size_t ring_bytes)
{
   if (retro_atomic_load_acquire_int(&s_running))
      return 1;

   s_size = PK_ALIGN(ring_bytes);
   /* Room past the end for a pad's header, should a pad be smaller */
   s_ring = (unsigned char*)malloc(s_size + 64);
   if (!s_ring)
      return 0;
   if (!retro_eventcount_init(&s_work) || !retro_eventcount_init(&s_progress))
   {
      free(s_ring);
      s_ring = NULL;
      return 0;
   }

   s_wpos = 0;
   s_read_seen = 0;
   s_unkicked = 0;
   retro_atomic_store_release_size(&s_write, 0);
   retro_atomic_store_release_size(&s_read, 0);
   retro_atomic_store_release_int(&s_quit, 0);
   retro_atomic_store_relaxed_int(&s_updates, 0);
   retro_atomic_store_release_size(&s_recorder, 0);
   memset(s_cbs, 0, sizeof(s_cbs));
   s_gone = (VkCommandBuffer)(uintptr_t)&s_gone;
   s_producer = 0;

   s_thread = sthread_create(recorder, NULL);
   if (!s_thread)
   {
      retro_eventcount_free(&s_work);
      retro_eventcount_free(&s_progress);
      free(s_ring);
      s_ring = NULL;
      return 0;
   }

   DEFER_CORE(SWAP_CORE)
   vkBeginCommandBuffer = d_begin_cb;
   vkEndCommandBuffer = d_end_cb;
   vkResetCommandBuffer = d_reset_cb;
   vkFreeCommandBuffers = d_free_cbs;
   vkQueueSubmit = d_queue_submit;
   vkUpdateDescriptorSets = d_update_sets;
   vkDeviceWaitIdle = d_device_wait_idle;
   vkQueueWaitIdle = d_queue_wait_idle;
   vkGetQueryPoolResults = d_get_query_results;
   vkResetDescriptorPool = d_reset_pool;
   vkDestroyDescriptorPool = d_destroy_pool;
   vkCmdBeginQuery = d_begin_query;
   vkCmdBeginRenderPass = d_begin_render_pass;
   vkCmdBeginTransformFeedbackEXT = d_begin_xfb;
   vkCmdBindDescriptorSets = d_bind_sets;
   vkCmdBindIndexBuffer = d_bind_index;
   vkCmdBindPipeline = d_bind_pipeline;
   vkCmdBindTransformFeedbackBuffersEXT = d_bind_xfb;
   vkCmdBindVertexBuffers = d_bind_vertex;
   vkCmdBlitImage = d_blit;
   vkCmdClearAttachments = d_clear_attachments;
   vkCmdClearColorImage = d_clear_color;
   vkCmdClearDepthStencilImage = d_clear_ds;
   vkCmdCopyBuffer = d_copy_buffer;
   vkCmdCopyBufferToImage = d_buffer_to_image;
   vkCmdCopyImage = d_copy_image;
   vkCmdCopyImageToBuffer = d_image_to_buffer;
   vkCmdCopyQueryPoolResults = d_query_results;
   vkCmdDispatch = d_dispatch;
   vkCmdDraw = d_draw;
   vkCmdDrawIndexed = d_draw_indexed;
   vkCmdEndQuery = d_end_query;
   vkCmdEndRenderPass = d_end_render_pass;
   vkCmdEndTransformFeedbackEXT = d_end_xfb;
   vkCmdFillBuffer = d_fill;
   vkCmdPipelineBarrier = d_barrier;
   vkCmdPushConstants = d_push_constants;
   vkCmdResetQueryPool = d_reset_query_pool;
   vkCmdSetBlendConstants = d_blend_constants;
   vkCmdSetDepthBias = d_depth_bias;
   vkCmdSetDepthBounds = d_depth_bounds;
   vkCmdSetEvent = d_set_event;
   vkCmdSetLineWidth = d_line_width;
   vkCmdSetScissor = d_scissor;
   vkCmdSetStencilCompareMask = d_stencil_compare;
   vkCmdSetStencilReference = d_stencil_reference;
   vkCmdSetStencilWriteMask = d_stencil_write;
   vkCmdSetViewport = d_viewport;
   vkCmdUpdateBuffer = d_update_buffer;
   vkCmdWaitEvents = d_wait_events;

   memset(&s_ext, 0, sizeof(s_ext));
   if (ext)
   {
      s_ext = *ext;
#define SWAP_EXT(field, real, stub) if (s_ext.field && *s_ext.field) { real = *s_ext.field; *s_ext.field = stub; } else s_ext.field = NULL;
      SWAP_EXT(begin_conditional_rendering, real_begin_conditional, d_begin_conditional)
      SWAP_EXT(end_conditional_rendering, real_end_conditional, d_end_conditional)
      SWAP_EXT(insert_debug_label, real_debug_label, d_debug_label)
      SWAP_EXT(set_event2, real_set_event2, d_set_event2)
      SWAP_EXT(wait_events2, real_wait_events2, d_wait_events2)
      SWAP_EXT(pipeline_barrier2, real_pipeline_barrier2, d_pipeline_barrier2)
      SWAP_EXT(draw_multi, real_draw_multi, d_draw_multi)
      SWAP_EXT(draw_multi_indexed, real_draw_multi_indexed, d_draw_multi_indexed)
#undef SWAP_EXT
   }

   retro_atomic_store_release_int(&s_running, 1);
   return 1;
}

void vk_defer_stop(void)
{
   if (!retro_atomic_load_acquire_int(&s_running))
      return;

   vk_defer_drain();
   retro_atomic_store_release_int(&s_running, 0);

   DEFER_CORE(RESTORE_CORE)
#define RESTORE_EXT(field, real) if (s_ext.field) *s_ext.field = real;
   RESTORE_EXT(begin_conditional_rendering, real_begin_conditional)
   RESTORE_EXT(end_conditional_rendering, real_end_conditional)
   RESTORE_EXT(insert_debug_label, real_debug_label)
   RESTORE_EXT(set_event2, real_set_event2)
   RESTORE_EXT(wait_events2, real_wait_events2)
   RESTORE_EXT(pipeline_barrier2, real_pipeline_barrier2)
   RESTORE_EXT(draw_multi, real_draw_multi)
   RESTORE_EXT(draw_multi_indexed, real_draw_multi_indexed)
#undef RESTORE_EXT

   retro_atomic_store_release_int(&s_quit, 1);
   retro_eventcount_notify(&s_work);
   sthread_join(s_thread);
   s_thread = NULL;
   retro_eventcount_free(&s_work);
   retro_eventcount_free(&s_progress);
   free(s_ring);
   s_ring = NULL;
}

int vk_defer_running(void)
{
   return retro_atomic_load_acquire_int(&s_running);
}

void vk_defer_set_producer(void)
{
   s_producer = sthread_get_current_thread_id();
}

void vk_defer_register(VkCommandBuffer cb)
{
   unsigned i, tries;
   if (!cb || registered(cb))
      return;
   /* At most half full, so a look-up ends at an empty slot */
   for (i = cb_slot(cb), tries = 0; tries < CB_SET / 2; i = (i + 1) & (CB_SET - 1), tries++)
   {
      if (!s_cbs[i] || s_cbs[i] == s_gone)
      {
         s_cbs[i] = cb;
         retro_atomic_thread_fence_seq_cst();
         return;
      }
   }
}

void vk_defer_unregister(VkCommandBuffer cb)
{
   unsigned i = cb_slot(cb);
   for (;;)
   {
      if (s_cbs[i] == cb)
      {
         s_cbs[i] = s_gone;
         return;
      }
      if (!s_cbs[i])
         return;
      i = (i + 1) & (CB_SET - 1);
   }
}

void vk_defer_drain(void)
{
   const size_t pos = retro_atomic_load_acquire_size(&s_write);
   /* The recorder, in a call it is making: all before it is made */
   if (on_recorder())
      return;
   if (retro_atomic_load_acquire_size(&s_read) >= pos)
      return;
   retro_eventcount_notify(&s_work);
   wait_read(pos);
}

int vk_defer_call(vk_defer_fn_t fn, const void *data, size_t size)
{
   writer_t w;
   a_call_t *a;
   size_t total;

   if (!retro_atomic_load_acquire_int(&s_running) || sthread_get_current_thread_id() != s_producer)
      return 0;

   total = PK_ALIGN(sizeof(pk_header_t)) + PK_ALIGN(sizeof(a_call_t)) + PK_ALIGN(size);
   if (total > s_size / 4)
      return 0;

   w_begin(&w, OP_CALL, NULL, total);
   a = (a_call_t*)w_args(&w, sizeof(*a));
   a->fn = fn;
   a->size = size;
   w_put(&w, data, size);
   w_end(&w, 0);
   /* Made as soon as the recorder gets to it: the caller may wait on it */
   kick();
   return 1;
}
