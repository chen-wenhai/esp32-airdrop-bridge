#include "awdl_txseq.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static portMUX_TYPE txseq_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t txseq_mutex;
static uint16_t next_wifi;
static uint16_t next_awdl;

void awdl_txseq_reset(uint16_t wifi_start, uint16_t awdl_start)
{
    if (txseq_mutex == NULL) {
        txseq_mutex = xSemaphoreCreateMutex();
    }
    portENTER_CRITICAL(&txseq_lock);
    next_wifi = wifi_start;
    next_awdl = awdl_start;
    portEXIT_CRITICAL(&txseq_lock);
}

void awdl_txseq_lock(void)
{
    if (txseq_mutex != NULL) {
        (void)xSemaphoreTake(txseq_mutex, portMAX_DELAY);
    }
}

void awdl_txseq_unlock(void)
{
    if (txseq_mutex != NULL) {
        xSemaphoreGive(txseq_mutex);
    }
}

void awdl_txseq_next_pair(uint16_t *wifi_sequence, uint16_t *awdl_sequence)
{
    portENTER_CRITICAL(&txseq_lock);
    const uint16_t wifi = next_wifi;
    const uint16_t awdl = next_awdl;
    next_wifi = (uint16_t)(wifi + 1u);
    next_awdl = (uint16_t)(awdl + 1u);
    portEXIT_CRITICAL(&txseq_lock);
    if (wifi_sequence) {
        *wifi_sequence = wifi;
    }
    if (awdl_sequence) {
        *awdl_sequence = awdl;
    }
}

uint16_t awdl_txseq_next_wifi(void)
{
    portENTER_CRITICAL(&txseq_lock);
    const uint16_t wifi = next_wifi;
    next_wifi = (uint16_t)(wifi + 1u);
    portEXIT_CRITICAL(&txseq_lock);
    return wifi;
}
