#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

struct bridge_host_mutex {
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
};

struct bridge_host_task {
#ifdef _WIN32
    SRWLOCK lock;
    CONDITION_VARIABLE cv;
#else
    pthread_mutex_t lock;
    pthread_cond_t cv;
#endif
    uint32_t count;
    int initialized;
};

#ifdef _MSC_VER
#define BRIDGE_THREAD_LOCAL __declspec(thread)
#else
#define BRIDGE_THREAD_LOCAL _Thread_local
#endif
static BRIDGE_THREAD_LOCAL struct bridge_host_task current_task;

static void task_ensure(struct bridge_host_task *task)
{
    if (task->initialized) {
        return;
    }
#ifdef _WIN32
    InitializeSRWLock(&task->lock);
    InitializeConditionVariable(&task->cv);
#else
    (void)pthread_mutex_init(&task->lock, NULL);
    (void)pthread_cond_init(&task->cv, NULL);
#endif
    task->count = 0;
    task->initialized = 1;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    task_ensure(&current_task);
    return &current_task;
}

BaseType_t xTaskNotifyGive(TaskHandle_t task)
{
    if (task == NULL) {
        return 0;
    }
    task_ensure(task);
#ifdef _WIN32
    AcquireSRWLockExclusive(&task->lock);
    ++task->count;
    WakeConditionVariable(&task->cv);
    ReleaseSRWLockExclusive(&task->lock);
#else
    (void)pthread_mutex_lock(&task->lock);
    ++task->count;
    (void)pthread_cond_signal(&task->cv);
    (void)pthread_mutex_unlock(&task->lock);
#endif
    return 1;
}

uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t ticks_to_wait)
{
    struct bridge_host_task *task = &current_task;
    task_ensure(task);
    const uint32_t timeout_ms = ticks_to_wait == portMAX_DELAY ? UINT32_MAX : ticks_to_wait;
#ifdef _WIN32
    AcquireSRWLockExclusive(&task->lock);
    if (task->count == 0 && timeout_ms != 0) {
        const DWORD wait_ms = timeout_ms == UINT32_MAX ? INFINITE : (DWORD)timeout_ms;
        (void)SleepConditionVariableSRW(&task->cv, &task->lock, wait_ms, 0);
    }
    uint32_t result = 0;
    if (clear_on_exit) {
        result = task->count;
        task->count = 0;
    } else if (task->count != 0) {
        result = task->count;
        --task->count;
    }
    ReleaseSRWLockExclusive(&task->lock);
    return result;
#else
    (void)pthread_mutex_lock(&task->lock);
    if (task->count == 0 && timeout_ms != 0) {
        if (timeout_ms == UINT32_MAX) {
            (void)pthread_cond_wait(&task->cv, &task->lock);
        } else {
            struct timespec deadline;
            (void)clock_gettime(CLOCK_REALTIME, &deadline);
            const time_t seconds = (time_t)(timeout_ms / 1000U);
            const long nanos = (long)((timeout_ms % 1000U) * 1000000U);
            deadline.tv_sec += seconds;
            deadline.tv_nsec += nanos;
            if (deadline.tv_nsec >= 1000000000L) {
                deadline.tv_nsec -= 1000000000L;
                ++deadline.tv_sec;
            }
            (void)pthread_cond_timedwait(&task->cv, &task->lock, &deadline);
        }
    }
    uint32_t result = 0;
    if (clear_on_exit) {
        result = task->count;
        task->count = 0;
    } else if (task->count != 0) {
        result = task->count;
        --task->count;
    }
    (void)pthread_mutex_unlock(&task->lock);
    return result;
#endif
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    struct bridge_host_mutex *mutex =
        (struct bridge_host_mutex *)calloc(1, sizeof(*mutex));
    if (mutex == NULL) {
        return NULL;
    }
#ifdef _WIN32
    InitializeSRWLock(&mutex->lock);
#else
    (void)pthread_mutex_init(&mutex->lock, NULL);
#endif
    return mutex;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t timeout)
{
    (void)timeout;
    if (semaphore == NULL) {
        return 0;
    }
#ifdef _WIN32
    AcquireSRWLockExclusive(&semaphore->lock);
#else
    (void)pthread_mutex_lock(&semaphore->lock);
#endif
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    if (semaphore == NULL) {
        return 0;
    }
#ifdef _WIN32
    ReleaseSRWLockExclusive(&semaphore->lock);
#else
    (void)pthread_mutex_unlock(&semaphore->lock);
#endif
    return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    if (semaphore == NULL) {
        return;
    }
#ifndef _WIN32
    (void)pthread_mutex_destroy(&semaphore->lock);
#endif
    free(semaphore);
}

int64_t esp_timer_get_time(void)
{
#ifdef _WIN32
    return (int64_t)(GetTickCount64() * 1000ULL);
#else
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000LL + (int64_t)(now.tv_nsec / 1000L);
#endif
}

size_t heap_caps_get_largest_free_block(uint32_t caps)
{
    (void)caps;
    return SIZE_MAX;
}

void *heap_caps_malloc(size_t size, uint32_t caps)
{
    (void)caps;
    return malloc(size);
}

void heap_caps_free(void *memory)
{
    free(memory);
}
