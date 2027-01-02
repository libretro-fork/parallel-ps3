/* sys_net: the console's sockets as a game's own library has them. The
 * console's own is loaded in its place, so these say nothing was done. C89. */

#include "../hle_module.h"

static uint64_t net_no_address(const struct hle_caller *call)
{
   (void)call;
   return 0xffffffffu; /* INADDR_NONE */
}

/* Where a thread's errno or h_errno is: in its own variables, as far in as
 * the line says */
static uint64_t net_errno(const struct hle_caller *call)
{
   return hle_thread_tls(call->hle_thread) - 0x7030 + HLE_SIZE_OF(call->hle_line->hle_data);
}

static const struct hle_function_info sys_net_functions[] =
{
   HLE_TODO(accept, "s=%1d, addr=*0x%2x, paddrlen=*0x%3x"),
   HLE_TODO(bind, "s=%1d, addr=*0x%2x, addrlen=%3u"),
   HLE_TODO(connect, "s=%1d, addr=*0x%2x, addrlen=%3u"),
   HLE_TODO(gethostbyaddr, ""),
   HLE_TODO(gethostbyname, ""),
   HLE_TODO(getpeername, "s=%1d, addr=*0x%2x, paddrlen=*0x%3x"),
   HLE_TODO(getsockname, "s=%1d, addr=*0x%2x, paddrlen=*0x%3x"),
   HLE_TODO(getsockopt, "s=%1d, level=%2d, optname=%3d, optval=*0x%4x, optlen=*0x%5x"),
   HLE_CHECKED(inet_addr, "cp=%1s", net_no_address, HLE_LOG_TODO, 0),
   HLE_TODO(inet_aton, ""),
   HLE_TODO(inet_lnaof, ""),
   HLE_TODO(inet_makeaddr, ""),
   HLE_TODO(inet_netof, ""),
   HLE_TODO(inet_network, ""),
   HLE_TODO(inet_ntoa, "in=0x%1x"),
   HLE_TODO(inet_ntop, "af=%1d, src=%2s, dst=*0x%3x, size=%4d"),
   HLE_TODO(inet_pton, "af=%1d, src=%2s, dst=*0x%3x"),
   HLE_TODO(listen, "s=%1d, backlog=%2d"),
   HLE_TODO(recv, "s=%1d, buf=*0x%2x, len=%3d, flags=0x%4x"),
   HLE_TODO(recvfrom, "s=%1d, buf=*0x%2x, len=%3d, flags=0x%4x, addr=*0x%5x, paddrlen=*0x%6x"),
   HLE_TODO(recvmsg, "s=%1d, msg=*0x%2x, flags=0x%3x"),
   HLE_TODO(send, "s=%1d, buf=*0x%2x, len=%3d, flags=0x%4x"),
   HLE_TODO(sendmsg, "s=%1d, msg=*0x%2x, flags=0x%3x"),
   HLE_TODO(sendto, "s=%1d, buf=*0x%2x, len=%3d, flags=0x%4x, addr=*0x%5x, addrlen=%6d"),
   HLE_TODO(setsockopt, "s=%1d, level=%2d, optname=%3d, optval=*0x%4x, optlen=%5d"),
   HLE_TODO(shutdown, "s=%1d, how=%2d"),
   HLE_TODO(socket, "family=%1d, type=%2d, protocol=%3d"),
   HLE_NONE(socketclose, "s=%1d", HLE_LOG_WARNING),
   HLE_TODO(socketpoll, "fds=*0x%1x, nfds=%2d, ms=%3d"),
   HLE_TODO(socketselect, "nfds=%1d, readfds=*0x%2x, writefds=*0x%3x, exceptfds=*0x%4x, timeout=*0x%5x"),
   HLE_TODO(sys_net_initialize_network_ex, "param=*0x%1x"),
   HLE_TODO(sys_net_get_udpp2p_test_param, ""),
   HLE_TODO(sys_net_set_udpp2p_test_param, ""),
   HLE_TODO(sys_net_get_lib_name_server, ""),
   HLE_TODO(sys_net_if_ctl, ""),
   HLE_TODO(sys_net_get_if_list, ""),
   HLE_TODO(sys_net_get_name_server, ""),
   HLE_TODO(sys_net_get_netemu_test_param, ""),
   HLE_TODO(sys_net_get_routing_table_af, ""),
   HLE_TODO(sys_net_get_sockinfo, "s=%1d, p=*0x%2x, n=%3d"),
   HLE_TODO(sys_net_close_dump, "id=%1d, pflags=*0x%2x"),
   HLE_TODO(sys_net_set_test_param, ""),
   HLE_TODO(sys_net_show_nameserver, ""),
   HLE_CHECKED(_sys_net_errno_loc, "", net_errno, HLE_LOG_WARNING, HLE_SIZED(0x2c)),
   HLE_TODO(sys_net_set_resolver_configurations, ""),
   HLE_TODO(sys_net_show_route, ""),
   HLE_TODO(sys_net_read_dump, "id=%1d, buf=*0x%2x, len=%3d, pflags=*0x%4x"),
   HLE_TODO(sys_net_abort_resolver, ""),
   HLE_TODO(sys_net_abort_socket, ""),
   HLE_TODO(sys_net_set_lib_name_server, ""),
   HLE_TODO(sys_net_get_test_param, ""),
   HLE_TODO(sys_net_get_sockinfo_ex, ""),
   HLE_TODO(sys_net_open_dump, "len=%1d, flags=0x%2x"),
   HLE_TODO(sys_net_show_ifconfig, ""),
   HLE_TODO(sys_net_finalize_network, ""),
   HLE_CHECKED(_sys_net_h_errno_loc, "", net_errno, HLE_LOG_WARNING, HLE_SIZED(0x28)),
   HLE_TODO(sys_net_set_netemu_test_param, ""),
   HLE_TODO(sys_net_free_thread_context, "tid=0x%1x, flags=%2d"),
   HLE_TODO(_sys_net_lib_abort, ""),
   HLE_TODO(_sys_net_lib_bnet_control, ""),
   HLE_TODO(__sys_net_lib_calloc, ""),
   HLE_TODO(_sys_net_lib_free, ""),
   HLE_TODO(_sys_net_lib_get_system_time, ""),
   HLE_TODO(_sys_net_lib_if_nametoindex, ""),
   HLE_TODO(_sys_net_lib_ioctl, ""),
   HLE_TODO(__sys_net_lib_malloc, ""),
   HLE_TODO(_sys_net_lib_rand, ""),
   HLE_TODO(__sys_net_lib_realloc, ""),
   HLE_TODO(_sys_net_lib_reset_libnetctl_queue, ""),
   HLE_TODO(_sys_net_lib_set_libnetctl_queue, ""),
   HLE_TODO(_sys_net_lib_thread_create, ""),
   HLE_TODO(_sys_net_lib_thread_exit, ""),
   HLE_TODO(_sys_net_lib_thread_join, ""),
   HLE_TODO(_sys_net_lib_sync_clear, ""),
   HLE_TODO(_sys_net_lib_sync_create, ""),
   HLE_TODO(_sys_net_lib_sync_destroy, ""),
   HLE_TODO(_sys_net_lib_sync_signal, ""),
   HLE_TODO(_sys_net_lib_sync_wait, ""),
   HLE_TODO(_sys_net_lib_sysctl, ""),
   HLE_TODO(_sys_net_lib_usleep, ""),
   HLE_TODO(sys_netset_abort, ""),
   HLE_TODO(sys_netset_close, ""),
   HLE_TODO(sys_netset_get_if_id, ""),
   HLE_TODO(sys_netset_get_key_value, ""),
   HLE_TODO(sys_netset_get_status, ""),
   HLE_TODO(sys_netset_if_down, ""),
   HLE_TODO(sys_netset_if_up, ""),
   HLE_TODO(sys_netset_open, ""),
   HLE_TODO(_sce_net_add_name_server, ""),
   HLE_TODO(_sce_net_add_name_server_with_char, ""),
   HLE_TODO(_sce_net_flush_route, ""),
   HLE_TODO(_sce_net_get_name_server, ""),
   HLE_TODO(_sce_net_set_default_gateway, ""),
   HLE_TODO(_sce_net_set_ip_and_mask, ""),
   HLE_TODO(_sce_net_set_name_server, "")
};

HLE_MODULE(sys_net, sys_net_functions);
