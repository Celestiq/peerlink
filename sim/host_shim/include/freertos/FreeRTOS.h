#pragma once

/*
 * Base FreeRTOS-shim types shared by task.h/semphr.h/queue.h, pthread-
 * backed (see freertos_shim.c). Covers exactly the surface
 * components/peerlink/src/{peerlink_rs_client,peerlink_ice}.c use --
 * FreeRTOS's fuller API isn't reproduced.
 *
 * TickType_t is milliseconds directly here (not FreeRTOS's usual
 * scheduler-tick unit), with portTICK_PERIOD_MS=1 to match -- production
 * code only ever does `ticks * portTICK_PERIOD_MS` arithmetic against
 * millisecond constants (e.g. HEARTBEAT_INTERVAL_MS), so this
 * substitution is transparent to it.
 */

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;

#define pdPASS 1
#define pdFAIL 0
#define pdTRUE 1
#define pdFALSE 0

#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

#define tskIDLE_PRIORITY 0

typedef void (*TaskFunction_t)(void *);
typedef void *TaskHandle_t;

typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER

static inline void portENTER_CRITICAL(portMUX_TYPE *mux) { pthread_mutex_lock(mux); }
static inline void portEXIT_CRITICAL(portMUX_TYPE *mux) { pthread_mutex_unlock(mux); }

#ifdef __cplusplus
}
#endif
