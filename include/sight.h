#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void InitializeASI(void);
int SightAttachGraphics(void *swapchain, void *direct_queue);
int SightDrawFrame(void);
int SightWindowMessage(void *window, unsigned message, uintptr_t wparam, intptr_t lparam);
void SightDetachGraphics(void);
void SightShutdown(void);
#ifdef __cplusplus
}
#endif
