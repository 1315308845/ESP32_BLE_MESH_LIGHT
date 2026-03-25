/* board.c - Board-specific hooks */

/*
 * SPDX-FileCopyrightText: 2017 Intel Corporation
 * SPDX-FileContributor: 2018-2021 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "board.h"


#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"


static QueueHandle_t led_queue = NULL;
static TaskHandle_t led_task_handle = NULL;

typedef struct {
    uint8_t pin;   // GPIO 引脚号
    uint8_t onoff; // 开关状态 (LED_ON / LED_OFF)
} led_msg_t;

#define TAG "BOARD"

struct _led_state led_state[3] = {
    { LED_OFF, LED_OFF, LED_R, "red"   },
    { LED_OFF, LED_OFF, LED_G, "green" },
    { LED_OFF, LED_OFF, LED_B, "blue"  },
};


void board_led_operation(uint8_t pin, uint8_t onoff)
{
    if (led_queue == NULL) return;
    
    led_msg_t msg = { .pin = pin, .onoff = onoff };
    xQueueSend(led_queue, &msg, 0);
}



static void board_led_init(void)
{
    for (int i = 0; i < 3; i++) {
        gpio_reset_pin(led_state[i].pin);
        gpio_set_direction(led_state[i].pin, GPIO_MODE_OUTPUT);
        gpio_set_level(led_state[i].pin, LED_OFF);
    }
}

void board_init(void)
{
    board_led_init();
    led_queue = xQueueCreate(5, sizeof(led_msg_t));  // 减小队列，中继节点简单
    xTaskCreate(led_task, "led_task", 2048, NULL, 5, &led_task_handle);
    
    ESP_LOGI(TAG, "WROOM-32 Relay Board initialized");
}



static void led_task(void *arg) {
    led_msg_t msg;
    while (1) {
        if (xQueueReceive(led_queue, &msg, portMAX_DELAY) == pdTRUE) {
            gpio_set_level(msg.pin, msg.onoff);
            // 更新所有LED状态（因为WROOM-32可能只用其中一个LED）
            for (int i = 0; i < 3; i++) {
                if (led_state[i].pin == msg.pin) {
                    led_state[i].previous = msg.onoff;
                }
            }
            ESP_LOGI(TAG, "LED %d set to %d", msg.pin, msg.onoff);
        }
    }
}



