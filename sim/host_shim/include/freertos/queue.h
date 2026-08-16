#pragma once

#include <stddef.h>

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Fixed-capacity byte-ring-buffer queue, mutex+condvar backed (see
 * freertos_shim.c). xQueueSend/xQueueReceive copy exactly item_size bytes
 * in/out, matching FreeRTOS's own copy-by-value queue semantics.
 * ticks==0 means non-blocking (production's on_recv() send path);
 * ticks==portMAX_DELAY blocks indefinitely; anything else is a real
 * millisecond timeout via pthread_cond_timedwait.
 */
typedef void *QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t item_count, UBaseType_t item_size);
BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks_to_wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void *out_item, TickType_t ticks_to_wait);
void vQueueDelete(QueueHandle_t queue);

#ifdef __cplusplus
}
#endif
