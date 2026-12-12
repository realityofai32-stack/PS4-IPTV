/* SPDX-License-Identifier: GPL-3.0-or-later
 * Route blocking client API calls to a service while the GL owner services
 * native lifecycle and libmpv render dispatch. Render API stays on GL owner.
 */
#pragma once
#include <mpv/client.h>
namespace v7hw {
mpv_handle*client_create();int client_initialize(mpv_handle*);void client_terminate_destroy(mpv_handle*);
int client_set_option_string(mpv_handle*,const char*,const char*);
int client_set_property_string(mpv_handle*,const char*,const char*);
int client_set_property(mpv_handle*,const char*,mpv_format,void*);
int client_get_property(mpv_handle*,const char*,mpv_format,void*);
char*client_get_property_string(mpv_handle*,const char*);
int client_command(mpv_handle*,const char**);int client_command_string(mpv_handle*,const char*);
int client_observe_property(mpv_handle*,uint64_t,const char*,mpv_format);
int client_request_log_messages(mpv_handle*,const char*);mpv_event*client_wait_event(mpv_handle*,double);
int client_hook_add(mpv_handle*,uint64_t,const char*,int);int client_hook_continue(mpv_handle*,uint64_t);
}
#ifndef V7HW_CLIENT_IMPLEMENTATION
#define mpv_create v7hw::client_create
#define mpv_initialize v7hw::client_initialize
#define mpv_terminate_destroy v7hw::client_terminate_destroy
#define mpv_set_option_string v7hw::client_set_option_string
#define mpv_set_property_string v7hw::client_set_property_string
#define mpv_set_property v7hw::client_set_property
#define mpv_get_property v7hw::client_get_property
#define mpv_get_property_string v7hw::client_get_property_string
#define mpv_command v7hw::client_command
#define mpv_command_string v7hw::client_command_string
#define mpv_observe_property v7hw::client_observe_property
#define mpv_request_log_messages v7hw::client_request_log_messages
#define mpv_wait_event v7hw::client_wait_event
#define mpv_hook_add v7hw::client_hook_add
#define mpv_hook_continue v7hw::client_hook_continue
#endif
