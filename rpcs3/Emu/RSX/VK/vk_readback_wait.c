/* A place for the game's threads to wait for the GPU: see
 * vk_readback_wait.h. C89. */

#include <string.h>

#include <rthreads/retro_waitaddr.h>

#include "vk_readback_wait.h"

bool vk_readback_wait_make(vk_readback_wait_t *wait, VkDevice device, bool supported)
{
   VkSemaphoreTypeCreateInfo type;
   VkSemaphoreCreateInfo info;

   if (!supported || !vkWaitSemaphores)
      return false;

   memset(&type, 0, sizeof(type));
   memset(&info, 0, sizeof(info));
   type.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
   type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
   info.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
   info.pNext         = &type;
   if (vkCreateSemaphore(device, &info, NULL, &wait->wait_semaphore) != VK_SUCCESS)
   {
      wait->wait_semaphore = VK_NULL_HANDLE;
      return false;
   }
   wait->wait_device = device;
   wait->wait_value  = 0;
   retro_atomic_int_init(&wait->wait_threads, 0);
   return true;
}

void vk_readback_wait_free(vk_readback_wait_t *wait)
{
   retro_waitaddr_t on;
   int threads;

   if (!wait->wait_semaphore)
      return;
   on.addr = &wait->wait_threads;
   while ((threads = retro_atomic_load_acquire_int(&wait->wait_threads)) != 0)
   {
      on.old = (uint32_t)threads;
      retro_waitaddr_wait(&on, 1, -1);
   }
   vkDestroySemaphore(wait->wait_device, wait->wait_semaphore, NULL);
   wait->wait_semaphore = VK_NULL_HANDLE;
}

VkResult vk_readback_wait_signal(const vk_readback_wait_t *wait, VkQueue queue, uint64_t value)
{
   VkTimelineSemaphoreSubmitInfo timeline;
   VkSubmitInfo info;

   memset(&timeline, 0, sizeof(timeline));
   memset(&info, 0, sizeof(info));
   timeline.sType                     = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
   timeline.signalSemaphoreValueCount = 1;
   timeline.pSignalSemaphoreValues    = &value;
   info.sType                         = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   info.pNext                         = &timeline;
   info.signalSemaphoreCount          = 1;
   info.pSignalSemaphores             = &wait->wait_semaphore;
   return vkQueueSubmit(queue, 1, &info, VK_NULL_HANDLE);
}

void vk_readback_wait_coming(vk_readback_wait_t *wait)
{
   retro_atomic_inc_int(&wait->wait_threads);
}

void vk_readback_wait_for(void *data, uint64_t value)
{
   vk_readback_wait_t *wait = (vk_readback_wait_t*)data;
   VkSemaphoreWaitInfo info;

   memset(&info, 0, sizeof(info));
   info.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
   info.semaphoreCount = 1;
   info.pSemaphores    = &wait->wait_semaphore;
   info.pValues        = &value;
   vkWaitSemaphores(wait->wait_device, &info, ~(uint64_t)0);

   /* (by its address only, once it may be gone) */
   if (retro_atomic_fetch_sub_int(&wait->wait_threads, 1) == 1)
      retro_waitaddr_notify_all(&wait->wait_threads);
}
