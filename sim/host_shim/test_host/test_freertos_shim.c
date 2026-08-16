/*
 * Host-only unit tests for the pthread-backed FreeRTOS shim
 * (sim/host_shim/src/freertos_shim.c). No ESP-IDF dependency -- compiles
 * and runs with plain cc/clang, mirroring this repo's existing
 * test_host style (components/peerlink/test_host/test_peerlink_protocol.c).
 *
 * Covers tests/plans/sim-harness-two-device-steps1-2.md groups B (task
 * lifecycle), C (queue semantics), D (mutex/critical-section
 * serialization).
 *
 * Run with:
 *   cc -std=c11 -Wall -Wextra -I../include \
 *      ../src/freertos_shim.c test_freertos_shim.c \
 *      -o /tmp/test_freertos_shim -lpthread && /tmp/test_freertos_shim
 */

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                  \
    } while (0)

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1e6;
}

/* ---------------- group B: task lifecycle ---------------- */

static _Atomic int g_task_ran = 0;

static void task_sets_flag(void *arg)
{
    _Atomic int *flag = (_Atomic int *)arg;
    atomic_store(flag, 1);
    vTaskDelete(NULL);
}

/* xTaskCreate actually starts a new thread running the given function
 * with the given argument. */
static void test_xtaskcreate_runs_function(void)
{
    atomic_store(&g_task_ran, 0);
    TaskHandle_t h = NULL;
    BaseType_t ok = xTaskCreate(task_sets_flag, "t", 4096, &g_task_ran, 0, &h);
    CHECK(ok == pdPASS);

    /* Busy-poll with a generous timeout instead of a fixed sleep -- the
     * thread may run at any point after create returns. */
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int seen = 0;
    do {
        if (atomic_load(&g_task_ran)) {
            seen = 1;
            break;
        }
        struct timespec ts = {0, 1000000L}; /* 1ms */
        nanosleep(&ts, NULL);
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (elapsed_ms(start, now) < 2000.0);
    CHECK(seen == 1);
}

static void task_increments(void *arg)
{
    _Atomic int *counter = (_Atomic int *)arg;
    atomic_fetch_add(counter, 1);
    vTaskDelete(NULL);
}

/* Waits (bounded) until *counter reaches target. Every caller below MUST
 * wait for its own batch to fully finish before its stack frame full of
 * the counter it handed to those detached threads goes away -- an
 * early/partial wait would leave straggler threads still writing into
 * memory the caller's stack frame reuses next, which is real undefined
 * behavior (found the hard way: an earlier version of this file did
 * exactly that and it segfaulted a few calls later, nondeterministically,
 * a bug in this test file's synchronization, not in freertos_shim.c). */
static int wait_for_atomic_at_least(_Atomic int *counter, int target, double timeout_ms)
{
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    do {
        if (atomic_load(counter) >= target) {
            return 1;
        }
        struct timespec ts = {0, 1000000L};
        nanosleep(&ts, NULL);
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (elapsed_ms(start, now) < timeout_ms);
    return atomic_load(counter) >= target;
}

/* vTaskDelete(NULL) (self-delete, the only form production code calls)
 * cleanly ends that pthread -- exercised as a stress/smoke check: create
 * and self-delete many tasks in a row (each pthread_create'd DETACHED, so
 * the OS reclaims its resources on pthread_exit without any join),
 * confirm every single one actually ran (counter reaches N, fully waited
 * out before this function returns), and that a second back-to-back
 * batch of xTaskCreate calls still succeeds (a real leak that exhausted
 * thread/stack resources would eventually make xTaskCreate itself start
 * failing). Not a /proc-based exact thread-count assertion (no portable
 * way to get one here), but a real stress exercise of the self-delete
 * path, not just a single call. */
static void test_vtaskdelete_self_no_leak(void)
{
    enum { N = 300 };

    _Atomic int counter = 0;
    BaseType_t all_ok = pdTRUE;
    for (int i = 0; i < N; i++) {
        TaskHandle_t h = NULL;
        if (xTaskCreate(task_increments, "t", 4096, (void *)&counter, 0, &h) != pdPASS) {
            all_ok = pdFALSE;
        }
    }
    CHECK(all_ok == pdTRUE);
    CHECK(wait_for_atomic_at_least(&counter, N, 5000.0));
    CHECK(atomic_load(&counter) == N);

    /* Leak proxy: a second batch right after must still fully succeed and
       fully complete too, before this function (and its stack-resident
       counter2) goes away. */
    _Atomic int counter2 = 0;
    all_ok = pdTRUE;
    for (int i = 0; i < N; i++) {
        TaskHandle_t h = NULL;
        if (xTaskCreate(task_increments, "t", 4096, (void *)&counter2, 0, &h) != pdPASS) {
            all_ok = pdFALSE;
        }
    }
    CHECK(all_ok == pdTRUE);
    CHECK(wait_for_atomic_at_least(&counter2, N, 5000.0));
    CHECK(atomic_load(&counter2) == N);
}

/* vTaskDelay(pdMS_TO_TICKS(N)) blocks for approximately N ms. */
static void test_vtaskdelay_blocks_approximately(void)
{
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    vTaskDelay(pdMS_TO_TICKS(150));
    clock_gettime(CLOCK_MONOTONIC, &end);
    double ms = elapsed_ms(start, end);
    CHECK(ms >= 120.0 && ms <= 500.0);
}

/* xTaskGetTickCount()/portTICK_PERIOD_MS track elapsed wall-clock time. */
static void test_xtaskgettickcount_tracks_time(void)
{
    TickType_t before = xTaskGetTickCount();
    vTaskDelay(pdMS_TO_TICKS(200));
    TickType_t after = xTaskGetTickCount();
    double delta_ms = (double)((after - before) * portTICK_PERIOD_MS);
    CHECK(delta_ms >= 150.0 && delta_ms <= 500.0);
}

/* ---------------- group C: queue semantics ---------------- */

static void test_xqueuesend_nonfull_zero_timeout_succeeds(void)
{
    QueueHandle_t q = xQueueCreate(4, sizeof(int));
    CHECK(q != NULL);
    int v = 42;
    CHECK(xQueueSend(q, &v, 0) == pdTRUE);
    vQueueDelete(q);
}

static void test_xqueuesend_full_zero_timeout_fails_without_corruption(void)
{
    QueueHandle_t q = xQueueCreate(2, sizeof(int));
    int a = 1, b = 2, c = 3;
    CHECK(xQueueSend(q, &a, 0) == pdTRUE);
    CHECK(xQueueSend(q, &b, 0) == pdTRUE);
    CHECK(xQueueSend(q, &c, 0) == pdFALSE); /* full, zero timeout -> immediate fail */

    /* Existing contents must be intact and in order after the failed send. */
    int out = 0;
    CHECK(xQueueReceive(q, &out, 0) == pdTRUE && out == 1);
    CHECK(xQueueReceive(q, &out, 0) == pdTRUE && out == 2);
    CHECK(xQueueReceive(q, &out, 0) == pdFALSE); /* now empty */
    vQueueDelete(q);
}

static void test_xqueuereceive_empty_zero_timeout_fails_immediately(void)
{
    QueueHandle_t q = xQueueCreate(2, sizeof(int));
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int out;
    BaseType_t ok = xQueueReceive(q, &out, 0);
    clock_gettime(CLOCK_MONOTONIC, &end);
    CHECK(ok == pdFALSE);
    CHECK(elapsed_ms(start, end) < 50.0); /* did not block */
    vQueueDelete(q);
}

static void test_xqueuereceive_empty_finite_timeout_actually_blocks(void)
{
    QueueHandle_t q = xQueueCreate(2, sizeof(int));
    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int out;
    BaseType_t ok = xQueueReceive(q, &out, pdMS_TO_TICKS(200));
    clock_gettime(CLOCK_MONOTONIC, &end);
    double ms = elapsed_ms(start, end);
    CHECK(ok == pdFALSE); /* timed out, nothing ever sent */
    CHECK(ms >= 150.0 && ms <= 600.0); /* actually waited ~200ms, not 0 */
    vQueueDelete(q);
}

typedef struct {
    QueueHandle_t q;
    int delay_ms;
    int value;
} delayed_send_arg_t;

static void *delayed_send_thread(void *p)
{
    delayed_send_arg_t *a = (delayed_send_arg_t *)p;
    struct timespec ts = {a->delay_ms / 1000, (long)(a->delay_ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
    xQueueSend(a->q, &a->value, portMAX_DELAY);
    return NULL;
}

static void test_xqueuereceive_portmax_delay_blocks_until_item_arrives(void)
{
    QueueHandle_t q = xQueueCreate(2, sizeof(int));
    delayed_send_arg_t arg = {q, 300, 77};

    pthread_t sender;
    pthread_create(&sender, NULL, delayed_send_thread, &arg);

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    int out = 0;
    BaseType_t ok = xQueueReceive(q, &out, portMAX_DELAY);
    clock_gettime(CLOCK_MONOTONIC, &end);
    double ms = elapsed_ms(start, end);

    CHECK(ok == pdTRUE);
    CHECK(out == 77);
    /* Blocked roughly until the sender fired (~300ms), not an immediate
       spurious return, and not stuck forever (thread already joined). */
    CHECK(ms >= 250.0 && ms <= 2000.0);

    pthread_join(sender, NULL);
    vQueueDelete(q);
}

static void test_xqueue_fifo_order(void)
{
    QueueHandle_t q = xQueueCreate(5, sizeof(int));
    for (int i = 0; i < 5; i++) {
        CHECK(xQueueSend(q, &i, 0) == pdTRUE);
    }
    for (int i = 0; i < 5; i++) {
        int out = -1;
        CHECK(xQueueReceive(q, &out, 0) == pdTRUE);
        CHECK(out == i);
    }
    vQueueDelete(q);
}

/* ---------------- group D: mutex / critical-section serialization ---------------- */

enum { NTHREADS = 8, NINCR = 5000 };

typedef struct {
    SemaphoreHandle_t mutex;
    long *counter;
} mutex_worker_arg_t;

static void *mutex_worker(void *p)
{
    mutex_worker_arg_t *a = (mutex_worker_arg_t *)p;
    for (int i = 0; i < NINCR; i++) {
        xSemaphoreTake(a->mutex, portMAX_DELAY);
        (*a->counter)++; /* deliberately non-atomic -- the mutex is what
                             must make this safe */
        xSemaphoreGive(a->mutex);
    }
    return NULL;
}

static void test_mutex_serializes_concurrent_increments(void)
{
    SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
    CHECK(mutex != NULL);
    long counter = 0;
    mutex_worker_arg_t arg = {mutex, &counter};

    pthread_t threads[NTHREADS];
    for (int i = 0; i < NTHREADS; i++) {
        pthread_create(&threads[i], NULL, mutex_worker, &arg);
    }
    for (int i = 0; i < NTHREADS; i++) {
        pthread_join(threads[i], NULL);
    }

    CHECK(counter == (long)NTHREADS * NINCR);
    vSemaphoreDelete(mutex);
}

typedef struct {
    portMUX_TYPE *mux;
    long *counter;
} critical_worker_arg_t;

static void *critical_worker(void *p)
{
    critical_worker_arg_t *a = (critical_worker_arg_t *)p;
    for (int i = 0; i < NINCR; i++) {
        portENTER_CRITICAL(a->mux);
        (*a->counter)++;
        portEXIT_CRITICAL(a->mux);
    }
    return NULL;
}

static void test_critical_section_serializes_concurrent_increments(void)
{
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    long counter = 0;
    critical_worker_arg_t arg = {&mux, &counter};

    pthread_t threads[NTHREADS];
    for (int i = 0; i < NTHREADS; i++) {
        pthread_create(&threads[i], NULL, critical_worker, &arg);
    }
    for (int i = 0; i < NTHREADS; i++) {
        pthread_join(threads[i], NULL);
    }

    CHECK(counter == (long)NTHREADS * NINCR);
}

int main(void)
{
    test_xtaskcreate_runs_function();
    test_vtaskdelete_self_no_leak();
    test_vtaskdelay_blocks_approximately();
    test_xtaskgettickcount_tracks_time();

    test_xqueuesend_nonfull_zero_timeout_succeeds();
    test_xqueuesend_full_zero_timeout_fails_without_corruption();
    test_xqueuereceive_empty_zero_timeout_fails_immediately();
    test_xqueuereceive_empty_finite_timeout_actually_blocks();
    test_xqueuereceive_portmax_delay_blocks_until_item_arrives();
    test_xqueue_fifo_order();

    test_mutex_serializes_concurrent_increments();
    test_critical_section_serializes_concurrent_increments();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}
