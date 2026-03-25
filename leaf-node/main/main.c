/* main.c - Application main entry point */

/*
 * SPDX-FileCopyrightText: 2017 Intel Corporation
 * SPDX-FileContributor: 2018-2021 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include "esp_log.h"      // ESP32 日志系统头文件
#include "nvs_flash.h"    // 非易失性存储(NVS)头文件，用于存储配网信息

/* BLE Mesh 相关头文件 */
#include "esp_ble_mesh_defs.h"              // BLE Mesh 基础定义
#include "esp_ble_mesh_common_api.h"        // BLE Mesh 通用API
#include "esp_ble_mesh_networking_api.h"    // BLE Mesh 网络层API
#include "esp_ble_mesh_provisioning_api.h"  // BLE Mesh 配网API
#include "esp_ble_mesh_config_model_api.h"  // BLE Mesh 配置模型API
#include "esp_ble_mesh_generic_model_api.h" // BLE Mesh 通用模型API
#include "esp_ble_mesh_local_data_operation_api.h" // 本地数据操作API

#include "board.h"                    // 开发板硬件抽象层
#include "ble_mesh_example_init.h"    // BLE Mesh 初始化辅助函数

#define TAG "EXAMPLE"  // 日志标签

#define CID_ESP 0x02E5  // Espressif 公司ID，用于设备标识

/* 外部声明：LED状态数组，定义在 board.c 中 */
extern struct _led_state led_state[3];

/* 设备UUID，用于BLE Mesh配网时的设备识别
 * 前两个字节固定为 0xdd, 0xdd，其余字节将在 ble_mesh_get_dev_uuid() 中填充 */
static uint8_t dev_uuid[16] = { 0xdd, 0xdd };

/* ==========================================================================
 * BLE Mesh 配置服务器 (Configuration Server Model)
 * 这是BLE Mesh节点的必需模型，负责处理网络配置相关消息
 * ========================================================================== */
static esp_ble_mesh_cfg_srv_t config_server = {
    /* 网络传输参数：3次传输，间隔20ms
     * ESP_BLE_MESH_TRANSMIT(2, 20) 表示重传2次（共3次），间隔20ms */
    .net_transmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    
    /* 中继功能：禁用（此节点不转发其他节点的消息） */
    .relay = ESP_BLE_MESH_RELAY_DISABLED,
    
    /* 中继重传参数 */
    .relay_retransmit = ESP_BLE_MESH_TRANSMIT(2, 20),
    
    /* 安全网络信标：启用 */
    .beacon = ESP_BLE_MESH_BEACON_ENABLED,
    
#if defined(CONFIG_BLE_MESH_GATT_PROXY_SERVER)
    /* GATT代理：启用（允许通过手机等GATT设备访问Mesh网络） */
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_ENABLED,
#else
    .gatt_proxy = ESP_BLE_MESH_GATT_PROXY_NOT_SUPPORTED,
#endif

#if defined(CONFIG_BLE_MESH_FRIEND)
    /* 友谊功能：启用（可为低功耗节点缓存消息） */
    .friend_state = ESP_BLE_MESH_FRIEND_ENABLED,
#else
    .friend_state = ESP_BLE_MESH_FRIEND_NOT_SUPPORTED,
#endif

    /* 默认TTL：7（消息最多经过7跳） */
    .default_ttl = 7,
};

/* ==========================================================================
 * Generic OnOff Server Model 定义
 * 本项目定义了3个OnOff Server，分别对应3个LED
 * =============================================l============================ */

/* 定义模型发布上下文：消息长度2字节+3字节（Transition Time + Delay） */
ESP_BLE_MESH_MODEL_PUB_DEFINE(onoff_pub_0, 2 + 3, ROLE_NODE);

/* OnOff Server 0：完全自动响应（GET/SET都自动回复） */
static esp_ble_mesh_gen_onoff_srv_t onoff_server_0 = {
    .rsp_ctrl = {
        .get_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,  // GET请求自动回复
        .set_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,  // SET请求自动回复
    },
};

/* 定义模型发布上下文 */
ESP_BLE_MESH_MODEL_PUB_DEFINE(onoff_pub_1, 2 + 3, ROLE_NODE);

/* OnOff Server 1：应用层处理响应（用于演示手动处理消息） */
static esp_ble_mesh_gen_onoff_srv_t onoff_server_1 = {
    .rsp_ctrl = {
        .get_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,     // GET自动回复
        .set_auto_rsp = ESP_BLE_MESH_SERVER_RSP_BY_APP,   // SET由应用层处理
    },
};

/* 定义模型发布上下文 */
ESP_BLE_MESH_MODEL_PUB_DEFINE(onoff_pub_2, 2 + 3, ROLE_NODE);

/* OnOff Server 2：混合模式 */
static esp_ble_mesh_gen_onoff_srv_t onoff_server_2 = {
    .rsp_ctrl = {
        .get_auto_rsp = ESP_BLE_MESH_SERVER_AUTO_RSP,     // GET自动回复
        .set_auto_rsp = ESP_BLE_MESH_SERVER_RSP_BY_APP,   // SET由应用层处理
    },
};

/* ==========================================================================
 * 元素(Elements)和模型(Models)定义
 * BLE Mesh节点可以包含多个元素，每个元素包含多个模型
 * ========================================================================== */

/* 根元素（主元素）包含：配置服务器 + OnOff Server 0 */
static esp_ble_mesh_model_t root_models[] = {
    ESP_BLE_MESH_MODEL_CFG_SRV(&config_server),                    // 配置服务器
    ESP_BLE_MESH_MODEL_GEN_ONOFF_SRV(&onoff_pub_0, &onoff_server_0), // OnOff Server 0
};

/* 扩展元素0：包含 OnOff Server 1 */
static esp_ble_mesh_model_t extend_model_0[] = {
    ESP_BLE_MESH_MODEL_GEN_ONOFF_SRV(&onoff_pub_1, &onoff_server_1),
};

/* 扩展元素1：包含 OnOff Server 2 */
static esp_ble_mesh_model_t extend_model_1[] = {
    ESP_BLE_MESH_MODEL_GEN_ONOFF_SRV(&onoff_pub_2, &onoff_server_2),
};

/* 元素数组：共3个元素 */
static esp_ble_mesh_elem_t elements[] = {
    ESP_BLE_MESH_ELEMENT(0, root_models, ESP_BLE_MESH_MODEL_NONE),     // 元素0
    ESP_BLE_MESH_ELEMENT(0, extend_model_0, ESP_BLE_MESH_MODEL_NONE),  // 元素1
    ESP_BLE_MESH_ELEMENT(0, extend_model_1, ESP_BLE_MESH_MODEL_NONE),  // 元素2
};

/* 设备组成数据：包含公司ID和元素信息 */
static esp_ble_mesh_comp_t composition = {
    .cid = CID_ESP,                              // 公司ID
    .element_count = ARRAY_SIZE(elements),       // 元素数量
    .elements = elements,                        // 元素数组
};

/* ==========================================================================
 * 配网(Provisioning)配置
 * 定义设备如何通过配网器加入Mesh网络
 * ========================================================================== */
static esp_ble_mesh_prov_t provision = {
    .uuid = dev_uuid,  // 设备UUID
    
    /* 禁用OOB安全（为了兼容SILabs Android App）
     * 生产环境应启用OOB安全！ */
#if 0
    .output_size = 4,
    .output_actions = ESP_BLE_MESH_DISPLAY_NUMBER,
    .input_size = 4,
    .input_actions = ESP_BLE_MESH_PUSH,
#else
    .output_size = 0,   // 无输出能力
    .output_actions = 0,
#endif
};

/* ==========================================================================
 * 配网完成回调函数
 * 当设备成功加入Mesh网络后被调用
 * ========================================================================== */
static void prov_complete(uint16_t net_idx, uint16_t addr, uint8_t flags, uint32_t iv_index)
{
    ESP_LOGI(TAG, "net_idx: 0x%04x, addr: 0x%04x", net_idx, addr);
    ESP_LOGI(TAG, "flags: 0x%02x, iv_index: 0x%08" PRIx32, flags, iv_index);

    /* 配网成功后关闭LED（表示配网完成） */
    /* 使用元素1（中亮度）的关灯命令，亮度会被忽略 */
    board_led_operation(1, LED_OFF);
}

/* ==========================================================================
 * LED状态控制函数
 * 根据收到的Mesh消息控制对应的LED
 * 三个元素对应不同亮度：元素0=33%, 元素1=66%, 元素2=100%
 * ========================================================================== */
static void example_change_led_state(esp_ble_mesh_model_t *model,
                                     esp_ble_mesh_msg_ctx_t *ctx, uint8_t onoff)
{
    /* 获取主元素地址 */
    uint16_t primary_addr = esp_ble_mesh_get_primary_element_address();
    /* 获取元素总数 */
    uint8_t elem_count = esp_ble_mesh_get_element_count();
    uint8_t i;

    /* 判断消息目标地址类型 */
    if (ESP_BLE_MESH_ADDR_IS_UNICAST(ctx->recv_dst)) {
        /* 单播地址：查找对应的元素索引 */
        for (i = 0; i < elem_count; i++) {
            if (ctx->recv_dst == (primary_addr + i)) {
                /* 直接传入元素索引，让 board_led_operation 根据索引选择亮度 */
                board_led_operation(i, onoff);
            }
        }
    } else if (ESP_BLE_MESH_ADDR_IS_GROUP(ctx->recv_dst)) {
        /* 组播地址：检查模型是否订阅了该组地址 */
        if (esp_ble_mesh_is_model_subscribed_to_group(model, ctx->recv_dst)) {
            uint8_t elem_idx = model->element->element_addr - primary_addr;
            board_led_operation(elem_idx, onoff);
        }
    } else if (ctx->recv_dst == 0xFFFF) {
        /* 广播地址：所有节点响应 */
        uint8_t elem_idx = model->element->element_addr - primary_addr;
        board_led_operation(elem_idx, onoff);
    }
}

/* ==========================================================================
 * Generic OnOff 消息处理函数
 * 处理GET/SET/SET_UNACK消息
 * ========================================================================== */
static void example_handle_gen_onoff_msg(esp_ble_mesh_model_t *model,
                                         esp_ble_mesh_msg_ctx_t *ctx,
                                         esp_ble_mesh_server_recv_gen_onoff_set_t *set)
{
    /* 获取模型用户数据（即OnOff Server结构体） */
    esp_ble_mesh_gen_onoff_srv_t *srv = (esp_ble_mesh_gen_onoff_srv_t *)model->user_data;

    /* 根据接收到的操作码处理 */
    switch (ctx->recv_op) {
    case ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_GET:
        /* 处理GET请求：回复当前OnOff状态 */
        esp_ble_mesh_server_model_send_msg(model, ctx,
            ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_STATUS, sizeof(srv->state.onoff), &srv->state.onoff);
        break;
        
    case ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET:
    case ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET_UNACK:
        /* 处理SET请求 */
        if (set->op_en == false) {
            /* 无过渡时间参数，直接设置状态 */
            srv->state.onoff = set->onoff;
        } else {
            /* TODO: 处理带过渡时间的状态转换 */
            srv->state.onoff = set->onoff;
        }
        
        /* 如果是SET（非UNACK），需要回复状态 */
        if (ctx->recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET) {
            esp_ble_mesh_server_model_send_msg(model, ctx,
                ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_STATUS, sizeof(srv->state.onoff), &srv->state.onoff);
        }
        
        /* 发布状态更新（如果配置了发布地址） */
        esp_ble_mesh_model_publish(model, ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_STATUS,
            sizeof(srv->state.onoff), &srv->state.onoff, ROLE_NODE);
        
        /* 更新LED状态 */
        example_change_led_state(model, ctx, srv->state.onoff);
        break;
        
    default:
        break;
    }
}

/* ==========================================================================
 * 配网事件回调函数
 * 处理配网过程中的各种事件
 * ========================================================================== */
static void example_ble_mesh_provisioning_cb(esp_ble_mesh_prov_cb_event_t event,
                                             esp_ble_mesh_prov_cb_param_t *param)
{
    switch (event) {
    case ESP_BLE_MESH_PROV_REGISTER_COMP_EVT:
        /* 配网回调注册完成 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_PROV_REGISTER_COMP_EVT, err_code %d", param->prov_register_comp.err_code);
        break;
        
    case ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT:
        /* 节点配网功能启用完成 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_PROV_ENABLE_COMP_EVT, err_code %d", param->node_prov_enable_comp.err_code);
        break;
        
    case ESP_BLE_MESH_NODE_PROV_LINK_OPEN_EVT:
        /* 配网链接建立 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_PROV_LINK_OPEN_EVT, bearer %s",
            param->node_prov_link_open.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        break;
        
    case ESP_BLE_MESH_NODE_PROV_LINK_CLOSE_EVT:
        /* 配网链接关闭 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_PROV_LINK_CLOSE_EVT, bearer %s",
            param->node_prov_link_close.bearer == ESP_BLE_MESH_PROV_ADV ? "PB-ADV" : "PB-GATT");
        break;
        
    case ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT:
        /* 配网完成 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_PROV_COMPLETE_EVT");
        prov_complete(param->node_prov_complete.net_idx, param->node_prov_complete.addr,
            param->node_prov_complete.flags, param->node_prov_complete.iv_index);
        break;
        
    case ESP_BLE_MESH_NODE_PROV_RESET_EVT:
        /* 配网重置（节点被从网络中移除） */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_PROV_RESET_EVT");
        break;
        
    case ESP_BLE_MESH_NODE_SET_UNPROV_DEV_NAME_COMP_EVT:
        /* 设置未配网设备名称完成 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_NODE_SET_UNPROV_DEV_NAME_COMP_EVT, err_code %d", param->node_set_unprov_dev_name_comp.err_code);
        break;
        
    default:
        break;
    }
}

/* ==========================================================================
 * Generic Server 事件回调函数
 * 处理Generic模型相关的服务器事件
 * ========================================================================== */
static void example_ble_mesh_generic_server_cb(esp_ble_mesh_generic_server_cb_event_t event,
                                               esp_ble_mesh_generic_server_cb_param_t *param)
{
    esp_ble_mesh_gen_onoff_srv_t *srv;
    
    /* 打印事件信息 */
    ESP_LOGI(TAG, "event 0x%02x, opcode 0x%04" PRIx32 ", src 0x%04x, dst 0x%04x",
        event, param->ctx.recv_op, param->ctx.addr, param->ctx.recv_dst);

    switch (event) {
    case ESP_BLE_MESH_GENERIC_SERVER_STATE_CHANGE_EVT:
        /* 服务器状态变化事件 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_GENERIC_SERVER_STATE_CHANGE_EVT");
        if (param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET ||
            param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET_UNACK) {
            ESP_LOGI(TAG, "onoff 0x%02x", param->value.state_change.onoff_set.onoff);
            example_change_led_state(param->model, &param->ctx, param->value.state_change.onoff_set.onoff);
        }
        break;
        
    case ESP_BLE_MESH_GENERIC_SERVER_RECV_GET_MSG_EVT:
        /* 收到GET消息事件 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_GENERIC_SERVER_RECV_GET_MSG_EVT");
        if (param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_GET) {
            srv = (esp_ble_mesh_gen_onoff_srv_t *)param->model->user_data;
            ESP_LOGI(TAG, "onoff 0x%02x", srv->state.onoff);
            example_handle_gen_onoff_msg(param->model, &param->ctx, NULL);
        }
        break;
        
    case ESP_BLE_MESH_GENERIC_SERVER_RECV_SET_MSG_EVT:
        /* 收到SET消息事件 */
        ESP_LOGI(TAG, "ESP_BLE_MESH_GENERIC_SERVER_RECV_SET_MSG_EVT");
        if (param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET ||
            param->ctx.recv_op == ESP_BLE_MESH_MODEL_OP_GEN_ONOFF_SET_UNACK) {
            ESP_LOGI(TAG, "onoff 0x%02x, tid 0x%02x", param->value.set.onoff.onoff, param->value.set.onoff.tid);
            if (param->value.set.onoff.op_en) {
                /* 打印过渡时间和延迟参数 */
                ESP_LOGI(TAG, "trans_time 0x%02x, delay 0x%02x",
                    param->value.set.onoff.trans_time, param->value.set.onoff.delay);
            }
            example_handle_gen_onoff_msg(param->model, &param->ctx, &param->value.set.onoff);
        }
        break;
        
    default:
        ESP_LOGE(TAG, "Unknown Generic Server event 0x%02x", event);
        break;
    }
}

/* ==========================================================================
 * Configuration Server 事件回调函数
 * 处理配置模型相关的服务器事件
 * ========================================================================== */
static void example_ble_mesh_config_server_cb(esp_ble_mesh_cfg_server_cb_event_t event,
                                              esp_ble_mesh_cfg_server_cb_param_t *param)
{
    if (event == ESP_BLE_MESH_CFG_SERVER_STATE_CHANGE_EVT) {
        /* 配置服务器状态变化 */
        switch (param->ctx.recv_op) {
        case ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD:
            /* 应用密钥添加 */
            ESP_LOGI(TAG, "ESP_BLE_MESH_MODEL_OP_APP_KEY_ADD");
            ESP_LOGI(TAG, "net_idx 0x%04x, app_idx 0x%04x",
                param->value.state_change.appkey_add.net_idx,
                param->value.state_change.appkey_add.app_idx);
            ESP_LOG_BUFFER_HEX("AppKey", param->value.state_change.appkey_add.app_key, 16);
            break;
            
        case ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND:
            /* 模型与应用密钥绑定 */
            ESP_LOGI(TAG, "ESP_BLE_MESH_MODEL_OP_MODEL_APP_BIND");
            ESP_LOGI(TAG, "elem_addr 0x%04x, app_idx 0x%04x, cid 0x%04x, mod_id 0x%04x",
                param->value.state_change.mod_app_bind.element_addr,
                param->value.state_change.mod_app_bind.app_idx,
                param->value.state_change.mod_app_bind.company_id,
                param->value.state_change.mod_app_bind.model_id);
            break;
            
        case ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD:
            /* 模型订阅组地址 */
            ESP_LOGI(TAG, "ESP_BLE_MESH_MODEL_OP_MODEL_SUB_ADD");
            ESP_LOGI(TAG, "elem_addr 0x%04x, sub_addr 0x%04x, cid 0x%04x, mod_id 0x%04x",
                param->value.state_change.mod_sub_add.element_addr,
                param->value.state_change.mod_sub_add.sub_addr,
                param->value.state_change.mod_sub_add.company_id,
                param->value.state_change.mod_sub_add.model_id);
            break;
            
        default:
            break;
        }
    }
}

/* ==========================================================================
 * BLE Mesh 初始化函数
 * 注册回调函数并初始化Mesh协议栈
 * ========================================================================== */
static esp_err_t ble_mesh_init(void)
{
    esp_err_t err = ESP_OK;

    /* 注册配网回调函数 */
    esp_ble_mesh_register_prov_callback(example_ble_mesh_provisioning_cb);//注册配网回调函数，包括配网开始、配网成功、配网失败等
    /* 注册配置服务器回调 */
    esp_ble_mesh_register_config_server_callback(example_ble_mesh_config_server_cb);
    /* 注册Generic服务器回调 */
    esp_ble_mesh_register_generic_server_callback(example_ble_mesh_generic_server_cb);

    /* 初始化BLE Mesh协议栈 */
    err = esp_ble_mesh_init(&provision, &composition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize mesh stack (err %d)", err);
        return err;
    }

    /* 启用配网功能：支持PB-ADV和PB-GATT两种配网方式 */
    err = esp_ble_mesh_node_prov_enable((esp_ble_mesh_prov_bearer_t)(ESP_BLE_MESH_PROV_ADV | ESP_BLE_MESH_PROV_GATT));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable mesh node (err %d)", err);
        return err;
    }

    ESP_LOGI(TAG, "BLE Mesh Node initialized");

    /* 初始化完成后点亮绿灯（表示等待配网） */
    board_led_operation(LED_G, LED_ON);

    return err;
}

/* ==========================================================================
 * 应用程序主入口函数
 * ========================================================================== */
void app_main(void)
{
    esp_err_t err;//定义错误码变量

    ESP_LOGI(TAG, "Initializing...");

    /* 初始化开发板硬件（LED、光敏传感器、按键等） */
    board_init();//这个函数初始化了LED引脚（board_led_init()函数），创建了LED队列，创建了LED控制任务，初始化了光敏电阻传感器，创建了光控任务，初始化了按键中断

    /* 初始化NVS（非易失性存储） */
    err = nvs_flash_init();//初始化NVS分区，用先前定义的的错误码变量err读取初始化函数的返回值
    if (err == ESP_ERR_NVS_NO_FREE_PAGES) {//如果错误码是ESP_ERR_NVS_NO_FREE_PAGES，说明NVS分区已满
        /* NVS分区已满，执行擦除后重新初始化 */
        ESP_ERROR_CHECK(nvs_flash_erase());//执行NVS分区擦除操作，释放空间，顺便用ESP_ERROR_CHECK()检查是否成功,如果擦除失败，会触发断言失败
        err = nvs_flash_init();//重新初始化NVS分区，用先前定义的的错误码变量err读取初始化函数的返回值
    }
    ESP_ERROR_CHECK(err);//再看一下初始化成功没

    /* 初始化蓝牙控制器和主机协议栈 */
    err = bluetooth_init();//很重要，初始化蓝牙控制器和主机协议栈，主机协议栈使用的是NIMBLE协议栈
    if (err) {
        ESP_LOGE(TAG, "esp32_bluetooth_init failed (err %d)", err);
        return;
    }

    /* 获取设备UUID（基于MAC地址生成） */
    ble_mesh_get_dev_uuid(dev_uuid);//发送的广播消息包含uuid，所以这里需要给个设备uuid，这样配网器才能识别到这个设备，区别其他设备

    /* 初始化BLE Mesh子系统 */
    err = ble_mesh_init();//初始化BLE Mesh子系统，包括注册回调函数、初始化Mesh协议栈、启用配网功能等
    if (err) {
        ESP_LOGE(TAG, "Bluetooth mesh init failed (err %d)", err);
    }
}
