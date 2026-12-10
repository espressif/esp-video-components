/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "esp_cam_sls.h"

static const char *TAG = "cam_sls";

#define ESP_CAM_SLS_SAMPLE_TASK_PRIO     5
#define ESP_CAM_SLS_SAMPLE_TASK_STACK    4096

esp_err_t esp_cam_sls_ioctl(esp_cam_sls_device_t *dev, uint32_t cmd, void *arg)
{
    ESP_RETURN_ON_FALSE(dev, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(dev->ops && dev->ops->priv_ioctl, ESP_ERR_NOT_SUPPORTED, TAG, "unsupported operation");

    return dev->ops->priv_ioctl(dev, cmd, arg);
}

const char *esp_cam_sls_get_name(esp_cam_sls_device_t *dev)
{
    ESP_RETURN_ON_FALSE(dev, NULL, TAG, "invalid argument");

    return dev->name;
}

esp_err_t esp_cam_sls_del_dev(esp_cam_sls_device_t *dev)
{
    ESP_RETURN_ON_FALSE(dev, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(dev->ops && dev->ops->del, ESP_ERR_NOT_SUPPORTED, TAG, "unsupported operation");
    return dev->ops->del(dev);
}

void esp_cam_sls_timer_callback(TimerHandle_t timer)
{
    esp_cam_sls_device_t *dev = (esp_cam_sls_device_t *)pvTimerGetTimerID(timer);

    if (dev == NULL || dev->sample_stop || dev->sample_kick == NULL) {
        return;
    }
    /* Binary kick: extra gives while already given coalesce overdue periods. */
    (void)xSemaphoreGive(dev->sample_kick);
}

static void esp_cam_sls_timer_cmds_acked(void *param1, uint32_t param2)
{
    (void)param2;
    xSemaphoreGive((SemaphoreHandle_t)param1);
}

esp_err_t esp_cam_sls_timer_stop_join(TimerHandle_t timer)
{
    StaticSemaphore_t acked_buf;
    SemaphoreHandle_t acked;

    if (timer == NULL) {
        return ESP_OK;
    }

    /*
     * Static ack: never fail with ESP_ERR_NO_MEM before STOP/DELETE. A heap
     * binary that failed to allocate used to return early while the software
     * timer still held the device pointer for its next expiry.
     */
    acked = xSemaphoreCreateBinaryStatic(&acked_buf);
    if (acked == NULL) {
        return ESP_ERR_NO_MEM;
    }

    SLS_TIMER_STOP(timer);
    SLS_TIMER_DELETE(timer);
    /* Must drain the daemon after DELETE; retry so callers can safely free @c dev. */
    while (xTimerPendFunctionCall(esp_cam_sls_timer_cmds_acked, acked, 0, portMAX_DELAY) != pdPASS) {
    }
    xSemaphoreTake(acked, portMAX_DELAY);
    return ESP_OK;
}

static void esp_cam_sls_sample_task(void *arg)
{
    esp_cam_sls_device_t *dev = (esp_cam_sls_device_t *)arg;
    SemaphoreHandle_t done;
    SemaphoreHandle_t kick = dev->sample_kick;

    while (true) {
        if (xSemaphoreTake(kick, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (dev->sample_stop) {
            break;
        }
        if (pthread_mutex_lock(&dev->lock) != 0) {
            continue;
        }
        if (!dev->sample_stop && dev->sample_update != NULL) {
            (void)dev->sample_update(dev);
        }
        pthread_mutex_unlock(&dev->lock);
        if (dev->sample_stop) {
            break;
        }
        /*
         * Drop a kick that arrived while we held the lock (overdue timer).
         * If stop raced in and its Give was the pending token, sample_stop is
         * set and we exit below — Give on sample_kick is safe even after exit.
         */
        (void)xSemaphoreTake(kick, 0);
        if (dev->sample_stop) {
            break;
        }
    }

    /*
     * Last touch of @c dev before signaling. The stopper may free @c dev as
     * soon as sample_exit_done is given; do not write sample_task here.
     */
    done = dev->sample_exit_done;
    if (done != NULL) {
        xSemaphoreGive(done);
    }
    vTaskDelete(NULL);
}

esp_err_t esp_cam_sls_sample_worker_start(esp_cam_sls_device_t *dev,
        esp_cam_sls_sample_fn_t sample_fn,
        const char *task_name)
{
    BaseType_t ok;

    ESP_RETURN_ON_FALSE(dev && sample_fn && task_name, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(dev->sample_task == NULL, ESP_ERR_INVALID_STATE, TAG, "sample worker already running");

    dev->sample_update = sample_fn;
    dev->sample_stop = false;
    dev->sample_kick = xSemaphoreCreateBinary();
    if (dev->sample_kick == NULL) {
        return ESP_ERR_NO_MEM;
    }
    dev->sample_exit_done = xSemaphoreCreateBinary();
    if (dev->sample_exit_done == NULL) {
        vSemaphoreDelete(dev->sample_kick);
        dev->sample_kick = NULL;
        return ESP_ERR_NO_MEM;
    }

    ok = xTaskCreate(esp_cam_sls_sample_task, task_name, ESP_CAM_SLS_SAMPLE_TASK_STACK,
                     dev, ESP_CAM_SLS_SAMPLE_TASK_PRIO, &dev->sample_task);
    if (ok != pdPASS) {
        vSemaphoreDelete(dev->sample_exit_done);
        vSemaphoreDelete(dev->sample_kick);
        dev->sample_exit_done = NULL;
        dev->sample_kick = NULL;
        dev->sample_update = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t esp_cam_sls_sample_worker_stop(esp_cam_sls_device_t *dev)
{
    SemaphoreHandle_t done;
    SemaphoreHandle_t kick;

    ESP_RETURN_ON_FALSE(dev, ESP_ERR_INVALID_ARG, TAG, "invalid argument");

    done = dev->sample_exit_done;
    kick = dev->sample_kick;
    if (dev->sample_task == NULL) {
        if (done != NULL) {
            vSemaphoreDelete(done);
            dev->sample_exit_done = NULL;
        }
        if (kick != NULL) {
            vSemaphoreDelete(kick);
            dev->sample_kick = NULL;
        }
        dev->sample_update = NULL;
        return ESP_OK;
    }

    /*
     * Wake via sample_kick (device-owned), not xTaskNotifyGive(task). The worker
     * may already have seen sample_stop after unlock, given exit_done, and
     * deleted itself; giving a semaphore is still valid, notifying its TCB is not.
     */
    dev->sample_stop = true;
    if (kick != NULL) {
        (void)xSemaphoreGive(kick);
    }
    if (done != NULL) {
        xSemaphoreTake(done, portMAX_DELAY);
        vSemaphoreDelete(done);
        dev->sample_exit_done = NULL;
    }
    if (kick != NULL) {
        vSemaphoreDelete(kick);
        dev->sample_kick = NULL;
    }
    /* Worker has exited; clear handle on this side (worker must not touch @c dev). */
    dev->sample_task = NULL;
    dev->sample_update = NULL;
    return ESP_OK;
}
