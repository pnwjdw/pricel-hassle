#pragma once

#include <unknwn.h>

namespace sight {

bool install_hooks();
void remove_hooks();
void *captured_queue();

bool hook_frame(void *swapchain);
void hook_reset();
void drain_events();

}
