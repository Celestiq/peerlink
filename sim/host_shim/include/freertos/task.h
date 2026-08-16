#pragma once

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * xTaskCreate spawns a detached pthread running a trampoline that calls
 * pvTaskCode(pvParameters). usStackDepth/uxPriority are accepted (matching
 * the real signature production code calls against) and ignored -- the
 * host has no meaningful equivalent to bound and no scheduler priorities
 * to set.
 */
BaseType_t xTaskCreate(TaskFunction_t pvTaskCode, const char *pcName, uint32_t usStackDepth,
                        void *pvParameters, UBaseType_t uxPriority, TaskHandle_t *pxCreatedTask);

/*
 * Every call site in this codebase is a task self-deleting
 * (vTaskDelete(NULL)) as its last action -- that's the only form
 * implemented with real thread-exit semantics (pthread_exit). A non-NULL
 * handle is never passed by production code; see freertos_shim.c.
 */
void vTaskDelete(TaskHandle_t task_to_delete);

void vTaskDelay(TickType_t ticks_to_delay);
TickType_t xTaskGetTickCount(void);

#ifdef __cplusplus
}
#endif
