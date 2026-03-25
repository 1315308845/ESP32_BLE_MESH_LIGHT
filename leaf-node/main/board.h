/* board.h - Board-specific hooks */
/* 开发板硬件抽象层头文件 - 定义LED、GPIO等硬件相关配置 */

/*
 * SPDX-FileCopyrightText: 2017 Intel Corporation
 * SPDX-FileContributor: 2018-2021 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef _BOARD_H_
#define _BOARD_H_

#ifdef __cplusplus
extern "C" {
#endif /**< __cplusplus */

#include "driver/gpio.h"  // ESP32 GPIO驱动头文件

//PWM 配置
#define LED_PWM_GPIO GPIO_NUM_7
#define LED_PWM_CHANNEL LEDC_CHANNEL_0///选择LEDC通道0
#define LED_PWM_TIMER LEDC_TIMER_0 //选择LEDC定时器0
#define LED_PWM_FREQ_HZ 5000//PWM频率
#define LED_PWM_RES  LEDC_TIMER_8_BIT//8位分辨率

// 亮度等级定义
#define BRIGHTNESS_LOW      84  // 33%
#define BRIGHTNESS_MEDIUM   170  // 66%
#define BRIGHTNESS_HIGH     255  // 100%




/* ==========================================================================
 * LED GPIO 引脚定义
 * 根据开发板型号选择对应的GPIO配置
 * ========================================================================== */

#if defined(CONFIG_BLE_MESH_ESP_WROOM_32)
    /* ESP32-WROOM-32 开发板 */
    #define LED_R GPIO_NUM_25   // 红色LED - GPIO25
    #define LED_G GPIO_NUM_26   // 绿色LED - GPIO26
    #define LED_B GPIO_NUM_27   // 蓝色LED - GPIO27

#elif defined(CONFIG_BLE_MESH_ESP_WROVER)
    /* ESP32-WROVER 开发板 */
    #define LED_R GPIO_NUM_0    // 红色LED - GPIO0
    #define LED_G GPIO_NUM_2    // 绿色LED - GPIO2
    #define LED_B GPIO_NUM_4    // 蓝色LED - GPIO4

#elif defined(CONFIG_BLE_MESH_ESP32C3_DEV)
    /* ESP32-C3-DevKitM-1 开发板（本项目使用的开发板）
     * 注意：ESP32-C3 DevKit通常只有一个RGB LED或单色LED
     * 所有颜色都映射到同一个GPIO（GPIO7） */
    #define LED_R GPIO_NUM_7    // 红色LED - GPIO7
    #define LED_G GPIO_NUM_7    // 绿色LED - GPIO7
    #define LED_B GPIO_NUM_7    // 蓝色LED - GPIO7

#elif defined(CONFIG_BLE_MESH_ESP32S3_DEV)
    /* ESP32-S3-DevKitC-1 开发板 */
    #define LED_R GPIO_NUM_47   // 所有LED使用GPIO47
    #define LED_G GPIO_NUM_47
    #define LED_B GPIO_NUM_47

#elif defined(CONFIG_BLE_MESH_ESP32C6_DEV)
    /* ESP32-C6-DevKitC-1 开发板 */
    #define LED_R GPIO_NUM_8    // 所有LED使用GPIO8
    #define LED_G GPIO_NUM_8
    #define LED_B GPIO_NUM_8

#elif defined(CONFIG_BLE_MESH_ESP32C61_DEV)
    /* ESP32-C61 开发板 */
    #define LED_R GPIO_NUM_8
    #define LED_G GPIO_NUM_8
    #define LED_B GPIO_NUM_8

#elif defined(CONFIG_BLE_MESH_ESP32H2_DEV)
    /* ESP32-H2 开发板 */
    #define LED_R GPIO_NUM_8
    #define LED_G GPIO_NUM_8
    #define LED_B GPIO_NUM_8

#elif defined(CONFIG_BLE_MESH_ESP32C5_DEV)
    /* ESP32-C5 开发板 */
    #define LED_R GPIO_NUM_8
    #define LED_G GPIO_NUM_8
    #define LED_B GPIO_NUM_8
#endif

/* ==========================================================================
 * LED 状态定义
 * ========================================================================== */

#define LED_ON  1   // LED开启状态（高电平）
#define LED_OFF 0   // LED关闭状态（低电平）

/* ==========================================================================
 * LED 状态结构体
 * 用于跟踪每个LED的当前状态和之前的状态
 * ========================================================================== */
struct _led_state{
    uint8_t current;   // 当前状态（LED_ON 或 LED_OFF）
    uint8_t previous;  // 上一状态（用于检测状态变化）
    uint8_t brightness;   // 新增：亮度等级（0-255）
    uint8_t pin;       // GPIO引脚号
    char *name;        // LED名称（用于日志输出）
};

/* ==========================================================================
 * 函数声明
 * ========================================================================== */

/**
 * @brief LED操作函数（线程安全）
 * 
 * 通过消息队列将LED控制命令发送给LED任务
 * 非阻塞调用，如果队列满会立即返回失败
 * 
 * @param element_idx 元素索引（0=33%亮度, 1=66%亮度, 2=100%亮度）
 * @param onoff LED状态：LED_ON(1) 或 LED_OFF(0)
 */
void board_led_operation(uint8_t element_idx, uint8_t onoff);

/**
 * @brief LED操作函数（兼容旧接口，使用默认亮度）
 * 
 * @param pin   GPIO引脚号（未使用，仅兼容）
 * @param onoff LED状态：LED_ON(1) 或 LED_OFF(0)
 * @param element_idx 元素索引（0/1/2）
 */
void board_led_operation_by_element(uint8_t pin, uint8_t onoff, uint8_t element_idx);

/**
 * @brief 获取LED当前实际状态
 * 
 * @return LED_ON(1) 或 LED_OFF(0)
 */
uint8_t board_led_get_state(void);

/**
 * @brief 开发板初始化函数
 * 
 * 初始化所有硬件模块：
 * - LED GPIO和消息队列
 * - LED控制任务
 * - 光敏传感器ADC
 * - 光控任务
 * - 按键中断
 * 
 * 应在app_main()中优先调用
 */
void board_init(void);

/**
 * @brief LED任务
 * 
 * 从消息队列接收LED控制命令并执行实际的GPIO操作
 * 在board_init()中自动创建，无需手动调用
 * 
 * @param arg 任务参数（未使用）
 * 
 * @note 此任务无限循环，阻塞等待队列消息
 */
static void led_task(void *arg);

/**
 * @brief 光控任务
 * 
 * 周期性读取光敏传感器值，根据光照强度自动控制LED
 * 使用滞回比较避免频繁切换
 * 
 * @param pvParameters 任务参数（未使用）
 * 
 * @note 此任务在board_init()中自动创建
 *       检查间隔为500ms，可在board.c中修改LIGHT_CHECK_INTERVAL_MS
 */
static void light_control_task(void *pvParameters);

#ifdef __cplusplus
}
#endif /**< __cplusplus */

#endif /* _BOARD_H_ */
