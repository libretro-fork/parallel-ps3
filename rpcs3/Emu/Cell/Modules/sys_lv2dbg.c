/* sys_lv2dbg: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info sys_lv2dbg_functions[] =
{
   HLE_TODO(sys_dbg_read_ppu_thread_context, "id=0x%1lx, ppu_context=*0x%2x"),
   HLE_TODO(sys_dbg_read_spu_thread_context, "id=0x%1x, spu_context=*0x%2x"),
   HLE_TODO(sys_dbg_read_spu_thread_context2, "id=0x%1x, spu_context=*0x%2x"),
   HLE_TODO(sys_dbg_set_stacksize_ppu_exception_handler, "stacksize=0x%1x"),
   HLE_TODO(sys_dbg_initialize_ppu_exception_handler, "prio=0x%1x"),
   HLE_TODO(sys_dbg_finalize_ppu_exception_handler, ""),
   HLE_TODO(sys_dbg_register_ppu_exception_handler, "callback=*0x%1x, ctrl_flags=0x%2lx"),
   HLE_TODO(sys_dbg_unregister_ppu_exception_handler, ""),
   HLE_TODO(sys_dbg_signal_to_ppu_exception_handler, "flags=0x%1lx"),
   HLE_TODO(sys_dbg_get_mutex_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_cond_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_rwlock_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_event_queue_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_semaphore_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_lwmutex_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_lwcond_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_event_flag_information, "id=0x%1x, info=*0x%2x"),
   HLE_TODO(sys_dbg_get_ppu_thread_ids, "ids=*0x%1x, ids_num=*0x%2x, all_ids_num=*0x%3x"),
   HLE_TODO(sys_dbg_get_spu_thread_group_ids, "ids=*0x%1x, ids_num=*0x%2x, all_ids_num=*0x%3x"),
   HLE_TODO(sys_dbg_get_spu_thread_ids, "group_id=0x%1x, ids=*0x%2x, ids_num=*0x%3x, all_ids_num=*0x%4x"),
   HLE_TODO(sys_dbg_get_ppu_thread_name, "id=0x%1lx, name=*0x%2x"),
   HLE_TODO(sys_dbg_get_spu_thread_name, "id=0x%1x, name=*0x%2x"),
   HLE_TODO(sys_dbg_get_spu_thread_group_name, "id=0x%1x, name=*0x%2x"),
   HLE_TODO(sys_dbg_get_ppu_thread_status, "id=0x%1lx, status=*0x%2x"),
   HLE_TODO(sys_dbg_get_spu_thread_group_status, "id=0x%1x, status=*0x%2x"),
   HLE_TODO(sys_dbg_enable_floating_point_enabled_exception, "id=0x%1lx, flags=0x%2lx, opt1=0x%3lx, opt2=0x%4lx"),
   HLE_TODO(sys_dbg_disable_floating_point_enabled_exception, "id=0x%1lx, flags=0x%2lx, opt1=0x%3lx, opt2=0x%4lx"),
   HLE_TODO(sys_dbg_vm_get_page_information, "addr=0x%1x, num=0x%2x, pageinfo=*0x%3x"),
   HLE_TODO(sys_dbg_set_address_to_dabr, "addr=0x%1lx, spu_context=0x%2lx"),
   HLE_TODO(sys_dbg_get_address_from_dabr, "addr=*0x%1x, spu_context=*0x%2x"),
   HLE_TODO(sys_dbg_signal_to_coredump_handler, "data1=0x%1lx, data2=0x%2lx, data3=0x%3lx"),
   HLE_TODO(sys_dbg_mat_set_condition, "addr=0x%1x, cond=0x%2lx"),
   HLE_TODO(sys_dbg_mat_get_condition, "addr=0x%1x, condp=*0x%2x"),
   HLE_TODO(sys_dbg_get_coredump_params, "param=*0x%1x"),
   HLE_TODO(sys_dbg_set_mask_to_ppu_exception_handler, "mask=0x%1lx, flags=0x%2lx")
};

HLE_MODULE(sys_lv2dbg, sys_lv2dbg_functions);
