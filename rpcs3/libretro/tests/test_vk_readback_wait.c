/* Where the game's threads wait for the GPU (Emu/RSX/VK/vk_readback_wait.c),
 * with a queue of this test's own:
 *
 * - with no timeline semaphores there is none, and it is freed all the same;
 * - a thread waits until its value is signalled, also when it came before
 *   the queue was told to, and is past one that was signalled already;
 * - it is freed only once every thread that was announced has waited.
 *
 * Built a second time with ThreadSanitizer. */

#include <pthread.h>
#include <stdint.h>
#include <string.h>

#include "../../Emu/RSX/VK/vk_readback_wait.h"
#include "test_common.h"

#define THREADS 4
#define VALUES  2000

/* The driver */
PFN_vkCreateSemaphore  vkCreateSemaphore;
PFN_vkDestroySemaphore vkDestroySemaphore;
PFN_vkQueueSubmit      vkQueueSubmit;
PFN_vkWaitSemaphores   vkWaitSemaphores;

static pthread_mutex_t driver_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  driver_cond = PTHREAD_COND_INITIALIZER;
static uint64_t        driver_value;
static int             driver_semaphores;
static int             driver_waiting_at_destroy;
static int             driver_waiting;
static int             bad;

#define SEMAPHORE ((VkSemaphore)(uintptr_t)0x51)

static VkResult VKAPI_PTR make(VkDevice d, const VkSemaphoreCreateInfo *i,
      const VkAllocationCallbacks *a, VkSemaphore *s)
{
   const VkSemaphoreTypeCreateInfo *t = (const VkSemaphoreTypeCreateInfo*)i->pNext;
   (void)d;
   (void)a;
   if (!t || t->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE || t->initialValue)
      bad++;
   driver_semaphores++;
   *s = SEMAPHORE;
   return VK_SUCCESS;
}

static void VKAPI_PTR destroy(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a)
{
   (void)d;
   (void)a;
   if (s != SEMAPHORE)
      bad++;
   pthread_mutex_lock(&driver_lock);
   driver_waiting_at_destroy = driver_waiting;
   pthread_mutex_unlock(&driver_lock);
   driver_semaphores--;
}

static VkResult VKAPI_PTR submit(VkQueue q, uint32_t n, const VkSubmitInfo *i, VkFence f)
{
   const VkTimelineSemaphoreSubmitInfo *t = (const VkTimelineSemaphoreSubmitInfo*)i->pNext;
   (void)q;
   if (n != 1 || f || i->commandBufferCount || i->signalSemaphoreCount != 1 || i->pSignalSemaphores[0] != SEMAPHORE
         || t->signalSemaphoreValueCount != 1)
      bad++;
   pthread_mutex_lock(&driver_lock);
   if (t->pSignalSemaphoreValues[0] <= driver_value)
      bad++;
   driver_value = t->pSignalSemaphoreValues[0];
   pthread_cond_broadcast(&driver_cond);
   pthread_mutex_unlock(&driver_lock);
   return VK_SUCCESS;
}

static VkResult VKAPI_PTR wait_for(VkDevice d, const VkSemaphoreWaitInfo *i, uint64_t timeout)
{
   (void)d;
   pthread_mutex_lock(&driver_lock);
   if (i->semaphoreCount != 1 || i->pSemaphores[0] != SEMAPHORE || timeout != ~(uint64_t)0)
      bad++;
   driver_waiting++;
   while (driver_value < i->pValues[0])
      pthread_cond_wait(&driver_cond, &driver_lock);
   driver_waiting--;
   pthread_mutex_unlock(&driver_lock);
   return VK_SUCCESS;
}

static vk_readback_wait_t s_wait;

static void *thread(void *arg)
{
   uint64_t n;
   size_t early = 0;
   for (n = (uint64_t)(size_t)arg + 1; n <= VALUES; n += THREADS)
   {
      vk_readback_wait_for(&s_wait, n);
      pthread_mutex_lock(&driver_lock);
      if (driver_value < n)
         early++;
      pthread_mutex_unlock(&driver_lock);
   }
   return (void*)early;
}

int main(void)
{
   pthread_t th[THREADS];
   uint64_t n;
   int i;

   vkCreateSemaphore  = make;
   vkDestroySemaphore = destroy;
   vkQueueSubmit      = submit;

   TEST_CHECK(!vk_readback_wait_make(&s_wait, VK_NULL_HANDLE, true));
   vkWaitSemaphores   = wait_for;
   TEST_CHECK(!vk_readback_wait_make(&s_wait, VK_NULL_HANDLE, false));
   vk_readback_wait_free(&s_wait);
   TEST_CHECK(!driver_semaphores);

   TEST_CHECK(vk_readback_wait_make(&s_wait, VK_NULL_HANDLE, true) && s_wait.wait_semaphore);
   for (n = 1; n <= VALUES; n++)
      vk_readback_wait_coming(&s_wait);
   for (i = 0; i < THREADS; i++)
      pthread_create(&th[i], NULL, thread, (void*)(size_t)i);
   for (n = 1; n <= VALUES; n++)
      vk_readback_wait_signal(&s_wait, VK_NULL_HANDLE, n);
   vk_readback_wait_free(&s_wait);
   TEST_CHECK(!driver_waiting_at_destroy && !driver_semaphores && !s_wait.wait_semaphore);
   for (i = 0; i < THREADS; i++)
   {
      void *early;
      pthread_join(th[i], &early);
      TEST_CHECK(!early);
   }
   TEST_CHECK(!bad);

   if (test_failures)
      return 1;
   printf("PASS: test_vk_readback_wait\n");
   return 0;
}
