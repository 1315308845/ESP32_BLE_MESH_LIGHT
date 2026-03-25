/* board.c - Board-specific hooks */
/* 开发板硬件抽象层实现 - 包含LED控制、光敏传感器、按键中断等功能 */

/*
 * SPDX-FileCopyrightText: 2017 Intel Corporation
 * SPDX-FileContributor: 2018-2021 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>

#include "driver/gpio.h"   // GPIO驱动头文件
#include "esp_log.h"       // ESP32日志系统
#include "board.h"         // 开发板头文件
#include "driver/ledc.h"  // LEDC驱动头文件

#include "freertos/FreeRTOS.h"   // FreeRTOS核心头文件
#include "freertos/queue.h"      // FreeRTOS队列
#include "freertos/task.h"       // FreeRTOS任务
#include "freertos/timers.h"     // FreeRTOS软件定时器

#include "esp_adc/adc_oneshot.h" // ESP32 ADC单次采集驱动（ESP-IDF v5.0+）

/* ==========================================================================
 * LED 控制相关定义
 * ========================================================================== */

/* LED消息队列句柄，用于在任务间传递LED控制命令 */
static QueueHandle_t led_queue = NULL;

/* LED任务句柄 */
static TaskHandle_t led_task_handle = NULL;

/* LED消息结构体：用于队列传输 */
typedef struct {
    uint8_t pin;   // GPIO 引脚号
    uint8_t onoff; // 开关状态 (LED_ON / LED_OFF)
    uint8_t brightness; 
} led_msg_t;

#define TAG "BOARD"  // 日志标签

/* LED状态数组，包含3个LED（红、绿、蓝）
 * 注意：ESP32-C3开发板通常只有一个RGB LED或单色LED
 * 这里为了代码通用性定义了3个 */
 struct _led_state led_state[3] = {
    { LED_OFF, LED_OFF, BRIGHTNESS_LOW,    LED_R, "low"   },  // 红色LED
    { LED_OFF, LED_OFF, BRIGHTNESS_MEDIUM, LED_G, "medium" },  // 绿色LED
    { LED_OFF, LED_OFF, BRIGHTNESS_HIGH,   LED_B, "high"  },  // 蓝色LED
};

/* 全局LED实际状态（用于按键、光敏、Mesh共享状态） */
static volatile uint8_t g_led_actual_state = LED_OFF;  // 当前实际状态
static SemaphoreHandle_t g_led_state_mutex = NULL;     // 保护状态互斥锁

/* ==========================================================================
 * 光敏传感器相关定义
 * 使用ADC读取光敏电阻值，实现自动灯光控制
 * ========================================================================== */

#define LIGHT_SENSOR_ADC_UNIT     ADC_UNIT_1      // 使用ADC1
#define LIGHT_SENSOR_ADC_CHANNEL   ADC_CHANNEL_4   // GPIO4对应ADC1_CH4
#define LIGHT_SENSOR_GPIO          GPIO_NUM_4      // 实际GPIO引脚号

// 光照阈值（需要根据实际测试调整）
// ADC值范围：0-4095（12位精度）
// 光敏电阻特性：光线越暗，电阻越大，ADC值越小
#define LIGHT_THRESHOLD_DARK       1000    // 低于此值判定为"暗"（需要开灯）
#define LIGHT_THRESHOLD_BRIGHT     2000    // 高于此值判定为"亮"（需要关灯）
#define LIGHT_HYSTERESIS           200     // 滞回区间，避免频繁抖动

// 任务相关配置
#define LIGHT_TASK_STACK_SIZE      3072    // 光控任务栈大小（字节）
#define LIGHT_TASK_PRIORITY        5       // 光控任务优先级
#define LIGHT_CHECK_INTERVAL_MS    500     // 每500ms检查一次光照

// 光照状态枚举
typedef enum {
    LIGHT_STATE_BRIGHT,  // 光照充足
    LIGHT_STATE_DARK     // 光照不足
} light_state_t;

// 静态变量
static adc_oneshot_unit_handle_t adc_handle = NULL;  // ADC单元句柄
static light_state_t current_light_state = LIGHT_STATE_BRIGHT;  // 当前光照状态
static TaskHandle_t light_task_handle = NULL;  // 光控任务句柄

/* ==========================================================================
 * 按键相关定义
 * 使用GPIO中断+软件定时器实现按键去抖动
 * ========================================================================== */

#define BUTTON_GPIO         GPIO_NUM_5   // 按键使用 GPIO5
#define BUTTON_TASK_STACK   2048         // 按键任务栈大小
#define BUTTON_TASK_PRIO    5            // 按键任务优先级
#define BUTTON_DEBOUNCE_MS  50           // 去抖动时间 50ms

static TaskHandle_t button_task_handle = NULL;       // 按键任务句柄
static TimerHandle_t button_debounce_timer = NULL;   // 去抖动定时器句柄

/* ==========================================================================
 * 函数前置声明
 * ========================================================================== */
static esp_err_t light_sensor_init(void);
static void button_timer_callback(TimerHandle_t xTimer);
static void button_isr_handler(void *arg);
static void button_init(void);

/* ==========================================================================
 * LED 控制函数
 * ========================================================================== */

/**
 * @brief LED操作函数（线程安全）
 * 
 * 通过消息队列将LED控制命令发送给LED任务
 * 非阻塞调用，如果队列满会立即返回失败
 * 
 * @param pin   GPIO引脚号
 * @param onoff LED状态：LED_ON(1) 或 LED_OFF(0)
 */
void board_led_operation(uint8_t element_idx, uint8_t onoff)
{
    if (led_queue == NULL) {
        ESP_LOGE(TAG, "LED queue not initialized");
        return;
    }
    
    // 根据元素索引获取亮度（0=33%, 1=66%, 2=100%）
    uint8_t brightness = BRIGHTNESS_HIGH;  // 默认最高亮度
    if (element_idx < 3) {
        brightness = led_state[element_idx].brightness;
    }
    
    led_msg_t msg = { 
        .pin = LED_PWM_GPIO, 
        .onoff = onoff, 
        .brightness = brightness 
    };
    
    ESP_LOGI(TAG, "Element %d: %s, brightness=%d/255", 
             element_idx, onoff ? "ON" : "OFF", brightness);
    
    // 发送消息，不等待（队列满则立即返回失败）
    if (xQueueSend(led_queue, &msg, 0) != pdTRUE) {
        ESP_LOGE(TAG, "Failed to send LED command to queue");
    }
}

void board_led_operation_by_element(uint8_t pin, uint8_t onoff, uint8_t element_idx)
{
    (void)pin;  // 未使用，消除警告
    board_led_operation(element_idx, onoff);
}

/**
 * @brief 获取LED当前实际状态
 *
 * @return LED_ON(1) 或 LED_OFF(0)
 */
uint8_t board_led_get_state(void)
{
    uint8_t state;
    if (g_led_state_mutex != NULL) {
        xSemaphoreTake(g_led_state_mutex, portMAX_DELAY);
        state = g_led_actual_state;
        xSemaphoreGive(g_led_state_mutex);
    } else {
        state = g_led_actual_state;
    }
    return state;
}

/**
 * @brief LED硬件初始化
 * 
 * 配置GPIO为输出模式，初始化LED为关闭状态
 */
static void board_led_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LED_PWM_TIMER,
        .duty_resolution = LED_PWM_RES,
        .freq_hz = LED_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK
    };
    ledc_timer_config(&timer);

    ledc_channel_config_t channel = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LED_PWM_CHANNEL,
        .timer_sel = LED_PWM_TIMER,
        .intr_type = LEDC_INTR_DISABLE,
        .gpio_num = LED_PWM_GPIO,
        .duty = 0,
        .hpoint = 0
    };
    ledc_channel_config(&channel);
}

/**
 * @brief LED任务
 * 
 * 从队列接收LED控制消息并执行实际的GPIO操作
 * 采用任务方式可以避免在中断或回调中直接操作GPIO
 * 
 * @param arg 任务参数（未使用）
 */
static void led_task(void *arg) {
     led_msg_t msg;
    while (1) {
        if (xQueueReceive(led_queue, &msg, portMAX_DELAY)) {
            if (msg.onoff == LED_OFF) {
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LED_PWM_CHANNEL, 0);
                ESP_LOGI(TAG, "LED OFF");
            } else {
                ledc_set_duty(LEDC_LOW_SPEED_MODE, LED_PWM_CHANNEL, msg.brightness);//设置LED的PWM占空比
                ESP_LOGI(TAG, "LED ON, brightness=%d/255", msg.brightness);
            }
            ledc_update_duty(LEDC_LOW_SPEED_MODE, LED_PWM_CHANNEL);//更新LED的PWM占空比

            /* 更新全局LED状态 */
            if (g_led_state_mutex != NULL) {
                xSemaphoreTake(g_led_state_mutex, portMAX_DELAY);
                g_led_actual_state = msg.onoff;
                xSemaphoreGive(g_led_state_mutex);
            } else {
                g_led_actual_state = msg.onoff;
            }
        }
    }
}

/* ==========================================================================
 * 开发板初始化
 * ========================================================================== */

/**
 * @brief 开发板初始化（主入口）
 * 
 * 初始化所有硬件模块：
 * 1. LED GPIO和任务
 * 2. 光敏传感器ADC和光控任务
 * 3. 按键中断
 */
void board_init(void)
{
    // 1. 初始化LED硬件
    board_led_init();//这个函数
    
    // 2. 创建LED消息队列（深度10，每个消息大小为led_msg_t）
    led_queue = xQueueCreate(10, sizeof(led_msg_t));
    if (led_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create LED queue");
        return;
    }

    // 2.5 创建状态互斥锁
    g_led_state_mutex = xSemaphoreCreateMutex();
    if (g_led_state_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create LED state mutex");
    }

    // 3. 创建LED控制任务
    // 栈大小2048字，优先级10（较高优先级，确保及时响应）
    xTaskCreate(led_task, "led_task", 2048, NULL, 10, &led_task_handle);

    // 4. 初始化光敏传感器
    esp_err_t ret = light_sensor_init();
    if (ret != ESP_OK) {
        ESP_LOGE("LIGHT", "Light sensor init failed, auto light control disabled");
        return;
    }
    
    // 5. 创建光控任务
    xTaskCreate(light_control_task, "light_ctrl", 
                LIGHT_TASK_STACK_SIZE, NULL, 
                LIGHT_TASK_PRIORITY, &light_task_handle);
    
    ESP_LOGI("LIGHT", "Auto light control task created");
    
    // 6. 初始化按键中断
    button_init();
}

/* ==========================================================================
 * 光敏传感器相关函数
 * ========================================================================== */

/**
 * @brief 光敏传感器ADC初始化
 * 
 * 配置ADC单元和通道，用于读取光敏电阻值
 * 
 * @return ESP_OK 成功，其他值失败
 */
static esp_err_t light_sensor_init(void)
{
    esp_err_t ret;
    
  
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = LIGHT_SENSOR_ADC_UNIT,    // 使用ADC1
        .ulp_mode = ADC_ULP_MODE_DISABLE,    // 禁用ULP模式，超低功耗模式
    };//这个结构体配置了ADC1，禁用ULP模式
    ret = adc_oneshot_new_unit(&init_config, &adc_handle); //创建ADC单次采集单元句柄
    if (ret != ESP_OK) {
        ESP_LOGE("LIGHT", "Failed to initialize ADC unit: %d", ret);
        return ret;
    }
    
    // 2. 配置ADC通道参数
    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_12,           // 12位精度，范围0-4095
        .atten = ADC_ATTEN_DB_11,               // 11dB衰减，测量范围0-3.3V
    };
    ret = adc_oneshot_config_channel(adc_handle, LIGHT_SENSOR_ADC_CHANNEL, &config);//配置单次采集通道参数
    if (ret != ESP_OK) {
        ESP_LOGE("LIGHT", "Failed to configure ADC channel: %d", ret);
        adc_oneshot_del_unit(adc_handle);//删除ADC单次采集单元句柄
        return ret;
    }
    
    ESP_LOGI("LIGHT", "Light sensor initialized on GPIO%d", LIGHT_SENSOR_GPIO);
    return ESP_OK;
}

/**
 * @brief 光控任务
 * 
 * 周期性读取光敏传感器值，根据光照强度自动控制LED
 * 使用滞回比较避免在临界值附近频繁切换
 * 
 * @param pvParameters 任务参数（未使用）
 */
static void light_control_task(void *pvParameters)
{
    int adc_raw = 0;
    esp_err_t ret;
    light_state_t new_state;
    
    // 确保队列已存在
    if (led_queue == NULL) {
        ESP_LOGE("LIGHT", "LED queue not initialized!");
        vTaskDelete(NULL);
        return;
    }
    
    while (1) {
        // 读取ADC原始值
        ret = adc_oneshot_read(adc_handle, LIGHT_SENSOR_ADC_CHANNEL, &adc_raw);
        if (ret != ESP_OK) {
            ESP_LOGE("LIGHT", "ADC read failed: %d", ret);
            vTaskDelay(pdMS_TO_TICKS(LIGHT_CHECK_INTERVAL_MS));
            continue;
        }
        
        // 根据光照强度判断状态（加入滞回比较，避免临界抖动）
        // 逻辑说明：
        // - ADC值小 = 光线暗 = 需要开灯
        // - ADC值大 = 光线亮 = 需要关灯
        if (adc_raw < LIGHT_THRESHOLD_DARK) {
            new_state = LIGHT_STATE_BRIGHT;  // 实际光线暗，但这里命名有点反直觉
        } else if (adc_raw > LIGHT_THRESHOLD_BRIGHT) {
            new_state = LIGHT_STATE_DARK;
        } else {
            // 在中间区域保持原有状态（滞回）
            new_state = current_light_state;
        }
        
        // 如果状态发生变化，通过LED队列控制灯
        if (new_state != current_light_state) {
            ESP_LOGI("LIGHT", "Light state changed: %s -> %s (ADC=%d)",
                     current_light_state == LIGHT_STATE_BRIGHT ? "BRIGHT" : "DARK",
                     new_state == LIGHT_STATE_BRIGHT ? "BRIGHT" : "DARK",
                     adc_raw);
            
            // 构造LED消息
            led_msg_t msg;
            msg.pin = LED_PWM_GPIO;  // 使用PWM GPIO
            
            // 注意：这里的逻辑和命名有些不一致
            // LIGHT_STATE_DARK 时开灯，LIGHT_STATE_BRIGHT 时关灯
            if (new_state == LIGHT_STATE_DARK) {
                msg.onoff = LED_ON;                    // 光线变暗，开灯
                msg.brightness = BRIGHTNESS_MEDIUM;    // 固定使用66%亮度
                ESP_LOGI("LIGHT", "Auto ON, brightness=66%% (MEDIUM)");
            } else {
                msg.onoff = LED_OFF;                   // 光线变亮，关灯
                msg.brightness = 0;
                ESP_LOGI("LIGHT", "Auto OFF");
            }
            
            // 发送到LED队列（非阻塞）
            if (xQueueSend(led_queue, &msg, 0) != pdTRUE) {
                ESP_LOGE("LIGHT", "Failed to send command to LED queue");
            }
            
            current_light_state = new_state;
        }
        
        // 等待下一次检查
        vTaskDelay(pdMS_TO_TICKS(LIGHT_CHECK_INTERVAL_MS));
    }
}

/* ==========================================================================
 * 按键相关函数
 * ========================================================================== */

/**
 * @brief 按键初始化
 * 
 * 配置GPIO为输入模式，启用上拉电阻，设置下降沿中断
 * 创建软件定时器用于按键去抖动
 */
static void button_init(void)
{
    // 创建去抖动定时器（一次性定时器，自动重载为pdFALSE）
    button_debounce_timer = xTimerCreate("btn_timer",
                                         pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS),
                                         pdFALSE, // 一次性，不自动重载
                                         NULL,
                                         button_timer_callback);
    if (button_debounce_timer == NULL) {
        ESP_LOGE("BUTTON", "Failed to create debounce timer");
        return;
    }

    // 配置GPIO为输入模式，启用内部上拉
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BUTTON_GPIO),    // 配置BUTTON_GPIO
        .mode = GPIO_MODE_INPUT,                   // 输入模式
        .pull_up_en = GPIO_PULLUP_ENABLE,          // 启用上拉
        .pull_down_en = GPIO_PULLDOWN_DISABLE,     // 禁用下拉
        .intr_type = GPIO_INTR_NEGEDGE             // 下降沿触发（按下时）
    };
    gpio_config(&io_conf);

    // 安装GPIO中断服务（如果尚未安装）
    // 参数0表示使用默认配置
    gpio_install_isr_service(0);
    
    // 添加中断处理程序
    gpio_isr_handler_add(BUTTON_GPIO, button_isr_handler, NULL);//注册按键中断服务程序

    ESP_LOGI("BUTTON", "Button interrupt initialized on GPIO%d", BUTTON_GPIO);
}

/**
 * @brief 按键去抖动定时器回调函数
 *
 * 在中触发后50ms执行，确认按键是否真的被按下
 * 实现LED状态切换功能
 *
 * @param xTimer 定时器句柄（未使用）
 */
static void button_timer_callback(TimerHandle_t xTimer)
{
    // 读取按键当前电平
    int level = gpio_get_level(BUTTON_GPIO);
    if (level == 0) { // 按下状态（低电平）
        ESP_LOGI("BUTTON", "Button pressed (debounced)");

        // 获取LED当前实际状态（由Mesh、光敏或按键共同维护）
        uint8_t current_state = board_led_get_state();

        // 切换状态
        uint8_t new_state = (current_state == LED_OFF) ? LED_ON : LED_OFF;

        // 构造消息
        led_msg_t msg;
        msg.pin = LED_PWM_GPIO;
        msg.onoff = new_state;

        if (new_state == LED_ON) {
            msg.brightness = BRIGHTNESS_HIGH;  // 按键开灯使用100%亮度
            ESP_LOGI("BUTTON", "Button toggle: OFF -> ON, brightness=100%% (HIGH)");
        } else {
            msg.brightness = 0;
            ESP_LOGI("BUTTON", "Button toggle: ON -> OFF");
        }

        // 发送到LED队列
        if (xQueueSend(led_queue, &msg, 0) != pdTRUE) {
            ESP_LOGE("BUTTON", "Failed to send command");
        }
    }
}

/**
 * @brief 按键中断服务程序（ISR）
 * 
 * 在GPIO下降沿触发时执行
 * 使用FreeRTOS软件定时器实现去抖动
 * 
 * @param arg 中断参数（未使用）
 * 
 * @note 此函数在ISR上下文中执行，必须尽快完成
 *       使用FromISR后缀的FreeRTOS API
 */
static void IRAM_ATTR button_isr_handler(void *arg)
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    // 停止定时器（如果正在运行）
    xTimerStopFromISR(button_debounce_timer, &xHigherPriorityTaskWoken);
    
    // 重新启动定时器（50ms后触发）
    xTimerStartFromISR(button_debounce_timer, &xHigherPriorityTaskWoken);

    // 如果定时器唤醒了更高优先级的任务，执行上下文切换
    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}
