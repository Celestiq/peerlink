/*
 * pthread-backed implementation of the freertos/{FreeRTOS,task,semphr,
 * queue}.h shim surface. See those headers for the exact contract each
 * function implements against.
 */

#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- tasks --- */

typedef struct {
    TaskFunction_t fn;
    void *arg;
} task_thunk_t;

static void *task_trampoline(void *p)
{
    task_thunk_t *t = (task_thunk_t *)p;
    TaskFunction_t fn = t->fn;
    void *arg = t->arg;
    free(t);
    fn(arg); /* every task in this codebase ends with vTaskDelete(NULL),
                which pthread_exit()s and never returns here */
    return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t pvTaskCode, const char *pcName, uint32_t usStackDepth,
                        void *pvParameters, UBaseType_t uxPriority, TaskHandle_t *pxCreatedTask)
{
    (void)pcName;
    (void)usStackDepth;
    (void)uxPriority;

    task_thunk_t *t = malloc(sizeof(*t));
    if (t == NULL) {
        return pdFAIL;
    }
    t->fn = pvTaskCode;
    t->arg = pvParameters;

    pthread_t *tid = malloc(sizeof(*tid));
    if (tid == NULL) {
        free(t);
        return pdFAIL;
    }

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(tid, &attr, task_trampoline, t);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        free(tid);
        free(t);
        return pdFAIL;
    }

    if (pxCreatedTask != NULL) {
        *pxCreatedTask = (TaskHandle_t)tid;
    } else {
        free(tid);
    }
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task_to_delete)
{
    if (task_to_delete == NULL) {
        pthread_exit(NULL);
        return;
    }
    /* Non-self delete is never exercised by production code -- every task
     * here calls vTaskDelete(NULL) on itself as its last action. The
     * thread is already detached, so there's nothing to join; just free
     * the handle. */
    free(task_to_delete);
}

void vTaskDelay(TickType_t ticks_to_delay)
{
    struct timespec ts;
    ts.tv_sec = (time_t)(ticks_to_delay / 1000);
    ts.tv_nsec = (long)(ticks_to_delay % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

TickType_t xTaskGetTickCount(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (TickType_t)((uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull);
}

/* --- semaphores (binary mutex only) --- */

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (m == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(m, NULL) != 0) {
        free(m);
        return NULL;
    }
    return (SemaphoreHandle_t)m;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
    (void)ticks;
    return pthread_mutex_lock((pthread_mutex_t *)sem) == 0 ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{
    return pthread_mutex_unlock((pthread_mutex_t *)sem) == 0 ? pdTRUE : pdFALSE;
}

void vSemaphoreDelete(SemaphoreHandle_t sem)
{
    pthread_mutex_destroy((pthread_mutex_t *)sem);
    free(sem);
}

/* --- queues (fixed-capacity ring buffer, blocking-with-timeout receive) --- */

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    uint8_t *storage;
    UBaseType_t item_size;
    UBaseType_t capacity;
    UBaseType_t count;
    UBaseType_t head;
} queue_t;

QueueHandle_t xQueueCreate(UBaseType_t item_count, UBaseType_t item_size)
{
    queue_t *q = calloc(1, sizeof(*q));
    if (q == NULL) {
        return NULL;
    }
    q->storage = malloc((size_t)item_count * (size_t)item_size);
    if (q->storage == NULL) {
        free(q);
        return NULL;
    }
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->not_empty, NULL);
    pthread_cond_init(&q->not_full, NULL);
    q->item_size = item_size;
    q->capacity = item_count;
    return (QueueHandle_t)q;
}

static void deadline_from_ticks(TickType_t ticks, struct timespec *deadline)
{
    clock_gettime(CLOCK_REALTIME, deadline);
    deadline->tv_sec += (time_t)(ticks / 1000);
    long ns = deadline->tv_nsec + (long)(ticks % 1000) * 1000000L;
    deadline->tv_sec += ns / 1000000000L;
    deadline->tv_nsec = ns % 1000000000L;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t ticks_to_wait)
{
    queue_t *q = (queue_t *)queue;
    pthread_mutex_lock(&q->lock);

    if (q->count >= q->capacity) {
        if (ticks_to_wait == 0) {
            pthread_mutex_unlock(&q->lock);
            return pdFALSE;
        }
        bool has_deadline = ticks_to_wait != portMAX_DELAY;
        struct timespec deadline;
        if (has_deadline) {
            deadline_from_ticks(ticks_to_wait, &deadline);
        }
        while (q->count >= q->capacity) {
            int rc = has_deadline ? pthread_cond_timedwait(&q->not_full, &q->lock, &deadline)
                                   : pthread_cond_wait(&q->not_full, &q->lock);
            if (rc != 0) {
                pthread_mutex_unlock(&q->lock);
                return pdFALSE;
            }
        }
    }

    UBaseType_t tail = (q->head + q->count) % q->capacity;
    memcpy(q->storage + (size_t)tail * q->item_size, item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *out_item, TickType_t ticks_to_wait)
{
    queue_t *q = (queue_t *)queue;
    pthread_mutex_lock(&q->lock);

    if (q->count == 0) {
        if (ticks_to_wait == 0) {
            pthread_mutex_unlock(&q->lock);
            return pdFALSE;
        }
        bool has_deadline = ticks_to_wait != portMAX_DELAY;
        struct timespec deadline;
        if (has_deadline) {
            deadline_from_ticks(ticks_to_wait, &deadline);
        }
        while (q->count == 0) {
            int rc = has_deadline ? pthread_cond_timedwait(&q->not_empty, &q->lock, &deadline)
                                   : pthread_cond_wait(&q->not_empty, &q->lock);
            if (rc != 0) {
                pthread_mutex_unlock(&q->lock);
                return pdFALSE;
            }
        }
    }

    memcpy(out_item, q->storage + (size_t)q->head * q->item_size, q->item_size);
    q->head = (q->head + 1) % q->capacity;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return pdTRUE;
}

void vQueueDelete(QueueHandle_t queue)
{
    queue_t *q = (queue_t *)queue;
    pthread_mutex_destroy(&q->lock);
    pthread_cond_destroy(&q->not_empty);
    pthread_cond_destroy(&q->not_full);
    free(q->storage);
    free(q);
}
