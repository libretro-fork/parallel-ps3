/* A place for the game's threads to wait for the GPU, while the renderer
 * goes on: how far the queue has come, as a timeline semaphore (Vulkan 1.2).
 *
 * The renderer has the queue signal the next value after what it has given
 * it, and tells the thread which one; the thread waits for that in the
 * driver. It may come there before the queue is given the signal.
 *
 * One of them for as long as the renderer lives. C89. */

#ifndef VK_READBACK_WAIT_H
#define VK_READBACK_WAIT_H

#include <boolean.h>
#include <stdint.h>

#include <retro_atomic.h>

#include "vk_loader.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vk_readback_wait
{
   VkDevice           wait_device;
   VkSemaphore        wait_semaphore;   /* null: there is none, nothing can be waited for */
   uint64_t           wait_value;       /* the last one the queue was, or will be, told to signal */
   retro_atomic_int_t wait_threads;     /* that wait, or will */
} vk_readback_wait_t;

/* All zero to begin with. False when the device cannot (made with no
 * timelineSemaphore: supported says) */
bool vk_readback_wait_make(vk_readback_wait_t *wait, VkDevice device, bool supported);

/* The queue has run all it was given, or never will: once the threads that
 * wait are gone */
void vk_readback_wait_free(vk_readback_wait_t *wait);

/* The queue signals value once it is past everything it was given until now.
 * The queue is the caller's meanwhile */
VkResult vk_readback_wait_signal(const vk_readback_wait_t *wait, VkQueue queue, uint64_t value);

/* The renderer: a thread is going to call vk_readback_wait_for, once */
void vk_readback_wait_coming(vk_readback_wait_t *wait);

/* That thread: blocks until the queue has signalled value (what a fault's
 * answer calls, Common/guest_faults.h) */
void vk_readback_wait_for(void *wait, uint64_t value);

#ifdef __cplusplus
}
#endif

#endif
