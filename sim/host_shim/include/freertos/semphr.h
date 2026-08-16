#pragma once

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Binary-mutex semantics only -- the sole pattern used in this codebase
 * (xSemaphoreCreateMutex + take/give around a critical section, always
 * with portMAX_DELAY). Backed by a heap-allocated pthread_mutex_t.
 */
typedef void *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);

/* ticks is accepted but ignored: production always passes portMAX_DELAY,
 * so this always blocks until the lock is acquired, matching that. */
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);
void vSemaphoreDelete(SemaphoreHandle_t sem);

#ifdef __cplusplus
}
#endif
