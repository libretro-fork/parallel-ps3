/* vk_defer.c: calls into a registered command buffer from the producer
 * reach the driver from the recording thread, in order and with their
 * arguments (arrays included) intact; a submit of one comes after all of
 * them; calls into another command buffer, or from another thread, go to
 * the driver straight away (the latter after the ring is done); stopping
 * puts the driver's functions back. The producer's descriptor-set updates
 * go through the ring, their infos copied, and are made before a call it
 * makes straight to the driver. The "driver" here is a log. */

#include "test_common.h"

#include <rthreads/rthreads.h>
#include <retro_atomic.h>

#include "../../Emu/RSX/VK/vk_loader.h"
#include "../../Emu/RSX/VK/vk_defer.h"

/* The loader's pointers vk_defer.c uses */
#define DEFINE_PTR(name) PFN_##name name;
DEFINE_PTR(vkBeginCommandBuffer) DEFINE_PTR(vkEndCommandBuffer) DEFINE_PTR(vkResetCommandBuffer)
DEFINE_PTR(vkFreeCommandBuffers) DEFINE_PTR(vkQueueSubmit) DEFINE_PTR(vkCmdBeginQuery) DEFINE_PTR(vkCmdBeginRenderPass)
DEFINE_PTR(vkCmdBeginTransformFeedbackEXT) DEFINE_PTR(vkCmdBindDescriptorSets) DEFINE_PTR(vkCmdBindIndexBuffer)
DEFINE_PTR(vkCmdBindPipeline) DEFINE_PTR(vkCmdBindTransformFeedbackBuffersEXT) DEFINE_PTR(vkCmdBindVertexBuffers)
DEFINE_PTR(vkCmdBlitImage) DEFINE_PTR(vkCmdClearAttachments) DEFINE_PTR(vkCmdClearColorImage)
DEFINE_PTR(vkCmdClearDepthStencilImage) DEFINE_PTR(vkCmdCopyBuffer) DEFINE_PTR(vkCmdCopyBufferToImage)
DEFINE_PTR(vkCmdCopyImage) DEFINE_PTR(vkCmdCopyImageToBuffer) DEFINE_PTR(vkCmdCopyQueryPoolResults)
DEFINE_PTR(vkCmdDispatch) DEFINE_PTR(vkCmdDraw) DEFINE_PTR(vkCmdDrawIndexed) DEFINE_PTR(vkCmdEndQuery)
DEFINE_PTR(vkCmdEndRenderPass) DEFINE_PTR(vkCmdEndTransformFeedbackEXT) DEFINE_PTR(vkCmdFillBuffer)
DEFINE_PTR(vkCmdPipelineBarrier) DEFINE_PTR(vkCmdPushConstants) DEFINE_PTR(vkCmdResetQueryPool)
DEFINE_PTR(vkCmdSetBlendConstants) DEFINE_PTR(vkCmdSetDepthBias) DEFINE_PTR(vkCmdSetDepthBounds)
DEFINE_PTR(vkCmdSetEvent) DEFINE_PTR(vkCmdSetLineWidth) DEFINE_PTR(vkCmdSetScissor)
DEFINE_PTR(vkCmdSetStencilCompareMask) DEFINE_PTR(vkCmdSetStencilReference) DEFINE_PTR(vkCmdSetStencilWriteMask)
DEFINE_PTR(vkCmdSetViewport) DEFINE_PTR(vkCmdUpdateBuffer) DEFINE_PTR(vkCmdWaitEvents)
DEFINE_PTR(vkUpdateDescriptorSets) DEFINE_PTR(vkResetDescriptorPool) DEFINE_PTR(vkDestroyDescriptorPool)
DEFINE_PTR(vkDeviceWaitIdle) DEFINE_PTR(vkQueueWaitIdle) DEFINE_PTR(vkGetQueryPoolResults)

#define CB_MAIN ((VkCommandBuffer)(uintptr_t)0x100)
#define CB_OTHER ((VkCommandBuffer)(uintptr_t)0x200)

/* The driver's log: one value per call, from whichever thread */
static uint32_t s_log[200000];
static retro_atomic_int_t s_n;
static uintptr_t s_last_thread;
static uintptr_t s_main_thread;

static void log_value(uint32_t v)
{
   const int n = retro_atomic_load_acquire_int(&s_n);
   s_log[n] = v;
   s_last_thread = sthread_get_current_thread_id();
   retro_atomic_store_release_int(&s_n, n + 1);
}

static VKAPI_ATTR void VKAPI_CALL f_draw(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   log_value(cb == CB_MAIN ? 0x10000000u | a : 0x20000000u | a);
   (void)b; (void)c; (void)d;
}

static VKAPI_ATTR void VKAPI_CALL f_bind_sets(VkCommandBuffer cb, VkPipelineBindPoint p, VkPipelineLayout l, uint32_t first,
      uint32_t count, const VkDescriptorSet *sets, uint32_t dyn_count, const uint32_t *dyn)
{
   uint32_t i, sum = first + count * 100;
   for (i = 0; i < count; i++)
      sum += (uint32_t)(uintptr_t)sets[i];
   for (i = 0; i < dyn_count; i++)
      sum += dyn[i] * 7;
   log_value(0x30000000u | (sum & 0xffffff));
   (void)cb; (void)p; (void)l;
}

static VKAPI_ATTR void VKAPI_CALL f_push(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags s, uint32_t off, uint32_t size, const void *v)
{
   uint32_t i, sum = off;
   for (i = 0; i < size; i++)
      sum = sum * 31 + ((const unsigned char*)v)[i];
   log_value(0x40000000u | (sum & 0xffffff));
   (void)cb; (void)l; (void)s;
}

static VKAPI_ATTR void VKAPI_CALL f_begin_rp(VkCommandBuffer cb, const VkRenderPassBeginInfo *info, VkSubpassContents c)
{
   log_value(0x50000000u | (uint32_t)(info->clearValueCount * 1000 + (uint32_t)info->pClearValues[info->clearValueCount - 1].color.uint32[2]));
   (void)cb; (void)c;
}

static VKAPI_ATTR void VKAPI_CALL f_barrier(VkCommandBuffer cb, VkPipelineStageFlags a, VkPipelineStageFlags b, VkDependencyFlags f,
      uint32_t mem, const VkMemoryBarrier *m, uint32_t buf, const VkBufferMemoryBarrier *bb, uint32_t img, const VkImageMemoryBarrier *i)
{
   uint32_t k, sum = mem * 1000 + buf * 100 + img;
   for (k = 0; k < img; k++)
      sum += i[k].subresourceRange.levelCount;
   log_value(0x60000000u | sum);
   (void)cb; (void)a; (void)b; (void)f; (void)m; (void)bb;
}

static VKAPI_ATTR VkResult VKAPI_CALL f_end(VkCommandBuffer cb) { log_value(0x70000000u); (void)cb; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL f_submit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
   log_value(0x80000000u);
   (void)q; (void)n; (void)s; (void)f;
   return VK_SUCCESS;
}

static uintptr_t s_update_thread;

static VKAPI_ATTR void VKAPI_CALL f_update(VkDevice d, uint32_t nw, const VkWriteDescriptorSet *w, uint32_t nc, const VkCopyDescriptorSet *c)
{
   uint32_t i, k, sum = nw * 1000 + nc * 100;
   for (i = 0; i < nw; i++)
   {
      sum += w[i].dstBinding;
      for (k = 0; k < w[i].descriptorCount; k++)
      {
         if (w[i].descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)
            sum += (uint32_t)w[i].pBufferInfo[k].offset;
         else
            sum += (uint32_t)(uintptr_t)w[i].pImageInfo[k].imageView;
      }
   }
   for (i = 0; i < nc; i++)
      sum += c[i].srcBinding;
   s_update_thread = sthread_get_current_thread_id();
   log_value(0x90000000u | sum);
   (void)d;
}

/* A deferred call: a submit, as the renderer's are made */
static uintptr_t s_call_thread;
static void deferred_submit(void *data)
{
   VkSubmitInfo submit;
   VkCommandBuffer cb = *(const VkCommandBuffer*)data;
   memset(&submit, 0, sizeof(submit));
   submit.commandBufferCount = 1;
   submit.pCommandBuffers = &cb;
   s_call_thread = sthread_get_current_thread_id();
   vkQueueSubmit(VK_NULL_HANDLE, 1, &submit, VK_NULL_HANDLE);
}

static int s_other_call = -1;
static void other_call_thread(void *user)
{
   VkCommandBuffer cb = CB_OTHER;
   (void)user;
   s_other_call = vk_defer_call(deferred_submit, &cb, sizeof(cb));
}

static void other_thread(void *user)
{
   (void)user;
   vkCmdDraw(CB_MAIN, 999, 1, 0, 0);
}

int main(void)
{
   int i, n;
   VkCommandBuffer cbs[1];
   VkSubmitInfo submit;
   VkClearValue clears[3];
   VkRenderPassBeginInfo rp;
   VkImageMemoryBarrier img[2];
   VkDescriptorSet sets[3];
   uint32_t dyn[2] = { 5, 6 };
   unsigned char push[64];
   uint32_t expect_sets = 0, expect_push = 0;
   sthread_t *t;

   vkCmdDraw = f_draw;
   vkCmdBindDescriptorSets = f_bind_sets;
   vkCmdPushConstants = f_push;
   vkCmdBeginRenderPass = f_begin_rp;
   vkCmdPipelineBarrier = f_barrier;
   vkEndCommandBuffer = f_end;
   vkQueueSubmit = f_submit;
   vkUpdateDescriptorSets = f_update;
   s_main_thread = sthread_get_current_thread_id();

   /* A small ring: it wraps, and the producer waits for room */
   TEST_CHECK(vk_defer_start(NULL, 4096));
   vk_defer_set_producer();
   vk_defer_register(CB_MAIN);
   TEST_CHECK(vkCmdDraw != f_draw);

   /* Another command buffer: at once, by this thread */
   vkCmdDraw(CB_OTHER, 1, 1, 0, 0);
   TEST_CHECK(retro_atomic_load_acquire_int(&s_n) == 1 && s_log[0] == 0x20000001u);

   for (i = 0; i < 3; i++)
      sets[i] = (VkDescriptorSet)(uintptr_t)(i + 11);
   for (i = 0; i < 64; i++)
      push[i] = (unsigned char)(i * 3);
   expect_sets = 2 + 3 * 100 + 11 + 12 + 13 + 5 * 7 + 6 * 7;
   for (i = 0, expect_push = 16; i < 64; i++)
      expect_push = expect_push * 31 + push[i];
   memset(clears, 0, sizeof(clears));
   clears[2].color.uint32[2] = 7;
   memset(&rp, 0, sizeof(rp));
   rp.clearValueCount = 3;
   rp.pClearValues = clears;
   memset(img, 0, sizeof(img));
   img[0].subresourceRange.levelCount = 3;
   img[1].subresourceRange.levelCount = 4;

   /* Many draws through the ring, with arrays between them */
   for (i = 0; i < 5000; i++)
   {
      vkCmdDraw(CB_MAIN, (uint32_t)i, 1, 0, 0);
      if (i % 97 == 0)
      {
         vkCmdBindDescriptorSets(CB_MAIN, VK_PIPELINE_BIND_POINT_GRAPHICS, VK_NULL_HANDLE, 2, 3, sets, 2, dyn);
         vkCmdPushConstants(CB_MAIN, VK_NULL_HANDLE, 0, 16, 64, push);
         vkCmdBeginRenderPass(CB_MAIN, &rp, VK_SUBPASS_CONTENTS_INLINE);
         vkCmdPipelineBarrier(CB_MAIN, 0, 0, 0, 0, NULL, 0, NULL, 2, img);
      }
   }
   /* Changed after the calls: the ring has its own copies */
   sets[0] = (VkDescriptorSet)(uintptr_t)99;
   push[0] = 255;
   clears[2].color.uint32[2] = 8;

   vkEndCommandBuffer(CB_MAIN);
   cbs[0] = CB_MAIN;
   memset(&submit, 0, sizeof(submit));
   submit.commandBufferCount = 1;
   submit.pCommandBuffers = cbs;
   vkQueueSubmit(VK_NULL_HANDLE, 1, &submit, VK_NULL_HANDLE);

   n = retro_atomic_load_acquire_int(&s_n);
   TEST_CHECK(n == 1 + 5000 + 52 * 4 + 2);
   TEST_CHECK(s_log[n - 1] == 0x80000000u && s_log[n - 2] == 0x70000000u);
   {
      int at = 1, draws = 0, bad = 0;
      for (i = 0; i < 5000; i++)
      {
         if (s_log[at++] != (0x10000000u | (uint32_t)i))
            bad++;
         draws++;
         if (i % 97 == 0)
         {
            bad += s_log[at++] != (0x30000000u | (expect_sets & 0xffffff));
            bad += s_log[at++] != (0x40000000u | (expect_push & 0xffffff));
            bad += s_log[at++] != (0x50000000u | 3007u);
            bad += s_log[at++] != (0x60000000u | 9u);
         }
      }
      TEST_CHECK(bad == 0);
      TEST_CHECK(draws == 5000);
   }

   /* From another thread into the producer's command buffer: after the ring,
    * by that thread */
   vkCmdDraw(CB_MAIN, 5000, 1, 0, 0);
   t = sthread_create(other_thread, NULL);
   sthread_join(t);
   vk_defer_drain();
   n = retro_atomic_load_acquire_int(&s_n);
   TEST_CHECK(s_log[n - 2] == (0x10000000u | 5000u) && s_log[n - 1] == (0x10000000u | 999u));

   /* The renderer has 512 primary command buffers: every one of them goes
    * through the ring (the recorder makes the call, not this thread) */
   for (i = 0; i < 600; i++)
      vk_defer_register((VkCommandBuffer)(uintptr_t)(0x10000 + i * 0x40));
   for (i = 0; i < 600; i += 37)
   {
      vkCmdDraw((VkCommandBuffer)(uintptr_t)(0x10000 + i * 0x40), 7, 1, 0, 0);
      vk_defer_drain();
      TEST_CHECK(s_last_thread != s_main_thread);
   }
   vk_defer_unregister((VkCommandBuffer)(uintptr_t)(0x10000 + 37 * 0x40));
   vkCmdDraw((VkCommandBuffer)(uintptr_t)(0x10000 + 37 * 0x40), 7, 1, 0, 0);
   TEST_CHECK(s_last_thread == s_main_thread);
   vkCmdDraw((VkCommandBuffer)(uintptr_t)(0x10000 + 74 * 0x40), 7, 1, 0, 0);
   vk_defer_drain();
   TEST_CHECK(s_last_thread != s_main_thread);

   /* Descriptor-set updates: through the ring, made by the recorder before
    * a draw into another command buffer that may use the sets */
   {
      VkDescriptorImageInfo images[2];
      VkDescriptorBufferInfo buffers[1];
      VkWriteDescriptorSet writes[2];
      VkCopyDescriptorSet copy;
      memset(images, 0, sizeof(images));
      memset(buffers, 0, sizeof(buffers));
      memset(writes, 0, sizeof(writes));
      memset(&copy, 0, sizeof(copy));
      images[0].imageView = (VkImageView)(uintptr_t)20;
      images[1].imageView = (VkImageView)(uintptr_t)30;
      buffers[0].offset = 400;
      writes[0].dstBinding = 1;
      writes[0].descriptorCount = 2;
      writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      writes[0].pImageInfo = images;
      writes[1].dstBinding = 2;
      writes[1].descriptorCount = 1;
      writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
      writes[1].pBufferInfo = buffers;
      copy.srcBinding = 5;
      vk_defer_drain();
      n = retro_atomic_load_acquire_int(&s_n);
      vkUpdateDescriptorSets(VK_NULL_HANDLE, 2, writes, 1, &copy);
      /* Changed after the call: the ring has its own copies */
      images[1].imageView = (VkImageView)(uintptr_t)31;
      buffers[0].offset = 401;
      vkCmdDraw(CB_OTHER, 3, 1, 0, 0);
      TEST_CHECK(retro_atomic_load_acquire_int(&s_n) == n + 2);
      TEST_CHECK(s_log[n] == (0x90000000u | (2000u + 100u + 1u + 20u + 30u + 2u + 400u + 5u)));
      TEST_CHECK(s_log[n + 1] == 0x20000003u);
      TEST_CHECK(s_update_thread != s_main_thread);

      /* One with a chained structure: after the ring, by this thread */
      writes[1].pNext = &copy;
      vkUpdateDescriptorSets(VK_NULL_HANDLE, 2, writes, 0, NULL);
      TEST_CHECK(s_update_thread == s_main_thread);
      writes[1].pNext = NULL;

      /* One before a submit of another command buffer: before it */
      vkUpdateDescriptorSets(VK_NULL_HANDLE, 1, writes, 0, NULL);
      cbs[0] = CB_OTHER;
      n = retro_atomic_load_acquire_int(&s_n);
      vkQueueSubmit(VK_NULL_HANDLE, 1, &submit, VK_NULL_HANDLE);
      TEST_CHECK(retro_atomic_load_acquire_int(&s_n) == n + 2 && s_log[n + 1] == 0x80000000u);
      TEST_CHECK((s_log[n] >> 28) == 9u && s_update_thread != s_main_thread);
   }

   /* A submit made by the recorder after the draws before it, the
    * producer not waiting for the ring */
   {
      VkCommandBuffer cb = CB_MAIN;
      vk_defer_drain();
      n = retro_atomic_load_acquire_int(&s_n);
      vkCmdDraw(CB_MAIN, 77, 1, 0, 0);
      vkEndCommandBuffer(CB_MAIN);
      TEST_CHECK(vk_defer_call(deferred_submit, &cb, sizeof(cb)));
      cb = CB_OTHER; /* the ring has its own copy */
      vk_defer_drain();
      TEST_CHECK(retro_atomic_load_acquire_int(&s_n) == n + 3);
      TEST_CHECK(s_log[n] == (0x10000000u | 77u) && s_log[n + 1] == 0x70000000u && s_log[n + 2] == 0x80000000u);
      TEST_CHECK(s_call_thread != s_main_thread && s_call_thread != 0);
   }
   /* Not from another thread: that one makes it itself */
   t = sthread_create(other_call_thread, NULL);
   sthread_join(t);
   TEST_CHECK(s_other_call == 0);

   vk_defer_stop();
   TEST_CHECK(!vk_defer_call(deferred_submit, &s_other_call, sizeof(s_other_call)));
   TEST_CHECK(vkUpdateDescriptorSets == f_update);
   TEST_CHECK(vkCmdDraw == f_draw && vkQueueSubmit == f_submit);
   TEST_CHECK(!vk_defer_running());

   if (test_failures)
      return 1;
   printf("vk_defer: ok\n");
   return 0;
}
