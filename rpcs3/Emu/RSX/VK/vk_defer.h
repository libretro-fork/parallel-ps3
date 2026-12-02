/* The renderer's Vulkan command recording on a thread of its own.
 *
 * The RSX thread works out every draw (its state, programs, uploads) and
 * records it into a command buffer; the driver's share of that recording
 * is much of the thread's time. With this on, the vkCmd* calls the RSX
 * thread makes into its own command buffers are written to a ring as they
 * are made (their arguments copied), and a second thread makes them on
 * the driver, in the same order, while the RSX thread goes on to the next
 * draw. Calls into any other command buffer, from any thread, go to the
 * driver as before. The RSX thread's descriptor-set updates go through
 * the ring too, in order with the binds that use them; a call it makes
 * straight to the driver while some are in the ring (a submit, a command
 * buffer of another, a pool reset) waits for them first.
 *
 * The ring is a single-producer, single-consumer one: the producer is the
 * RSX thread (vk_defer_set_producer). A command buffer is begun, ended and
 * reset through the ring too; a submit of one waits until the recorder has
 * made all of it (vk_defer_drain), as does a call into one from a thread
 * other than the producer. Waits are on the recorder's progress (an
 * eventcount): no spin, no sleep, no lock.
 *
 * It works by replacing the function pointers the core calls (vk_loader.h
 * and the extension pointers the renderer loads) with its own, and putting
 * them back when it stops. C89. */

#ifndef VK_DEFER_H__
#define VK_DEFER_H__

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan_core.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The extension functions the renderer loads for its device (VKProcTable.h):
 * where each pointer lives, so the recorder can stand in for them */
typedef struct vk_defer_ext
{
   PFN_vkCmdBeginConditionalRenderingEXT *begin_conditional_rendering;
   PFN_vkCmdEndConditionalRenderingEXT *end_conditional_rendering;
   PFN_vkCmdInsertDebugUtilsLabelEXT *insert_debug_label;
   PFN_vkCmdSetEvent2KHR *set_event2;
   PFN_vkCmdWaitEvents2KHR *wait_events2;
   PFN_vkCmdPipelineBarrier2KHR *pipeline_barrier2;
   PFN_vkCmdDrawMultiEXT *draw_multi;
   PFN_vkCmdDrawMultiIndexedEXT *draw_multi_indexed;
} vk_defer_ext_t;

/* Starts the recording thread with a ring of @ring_bytes and puts the
 * recorder's functions in place of the core's (the device's extension
 * functions too). Returns 0 when it could not; nothing is changed then. */
int vk_defer_start(const vk_defer_ext_t *ext, size_t ring_bytes);

/* Waits for the ring to be done, stops the thread and puts the driver's
 * functions back */
void vk_defer_stop(void);

/* Whether it is running */
int vk_defer_running(void);

/* The thread whose calls go through the ring: the caller */
void vk_defer_set_producer(void);

/* A command buffer of the producer's: its calls go through the ring from
 * now on (up to 1024 of them) */
void vk_defer_register(VkCommandBuffer cb);
void vk_defer_unregister(VkCommandBuffer cb);

/* Until the recorder has made every call written so far */
void vk_defer_drain(void);

/* A call the recorder makes in its turn, after every call written so far,
 * with a copy of the @size bytes at @data: from the producer only (0
 * otherwise, or when not running; the caller makes it itself then). The
 * renderer's submits go this way, so the producer need not wait for the
 * ring at each; whoever waits for a submit's fence waits for the submit
 * to be made first (vk::fence::wait_flush). */
typedef void (*vk_defer_fn_t)(void *data);
int vk_defer_call(vk_defer_fn_t fn, const void *data, size_t size);

#ifdef __cplusplus
}
#endif

#endif
