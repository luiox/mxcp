/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * app_xcp.h
 *
 * 应用层示例：把协议栈接到应用上。要改的地方都在 app_xcp.c 顶部的几个宏和回调函数里。
 */
#ifndef APP_XCP_H
#define APP_XCP_H

#include <stdint.h>

/* 被测量的变量 */
extern volatile uint32_t app_ms_counter; /* 开机以来的毫秒数 */
extern volatile float app_voltage;       /* 比如采到的电压 */
extern volatile uint8_t app_state;       /* 状态机的当前状态 */

/*
 * 上位机看到的地址，A2L 里填的就是这些值。它和变量在存储器里的真实位置无关，
 * 对应关系在 app_xcp.c 的存储区表里。32 位单片机上也可以直接填变量的真实地址
 */
#define APP_ADDR_MS_COUNTER 0x00010000u
#define APP_ADDR_VOLTAGE (APP_ADDR_MS_COUNTER + 4u)
#define APP_ADDR_STATE (APP_ADDR_VOLTAGE + 4u)
#define APP_ADDR_CAL_BASE 0x00010100u

#define APP_CAL_SIZE 64u      /* 一页标定数据的字节数 */
#define APP_CAL_PAGE_COUNT 2u /* 标定页数 */

/* 刷写用的扇区，地址和大小按工程里的 Flash 分区改 */
#ifndef APP_FLASH_ADDR
#define APP_FLASH_ADDR 0x80000000u
#endif
#ifndef APP_FLASH_SIZE
#define APP_FLASH_SIZE 4096u
#endif

/* 协议栈最近一次发来的通知，取值 MXCP_NOTIFY_xxx，比如收到 MXCP_NOTIFY_PGM_END 后可以复位 */
extern uint8_t app_xcp_last_notify;

/* 第 page 页标定数据的地址。写 A2L 和组命令时用，页号不对返回 0 */
uint32_t app_xcp_cal_addr(uint8_t page);

/* 初始化协议栈。master_id 是上位机命令帧的 CAN ID，slave_id 是从站回复和测量帧的 CAN ID */
void app_xcp_init(uint32_t master_id, uint32_t slave_id);

/* 放在 1 毫秒任务里：更新时间、把发送队列里的测量帧发出去、触发 1 毫秒测量事件 */
void app_xcp_task_1ms(void);
/* 放在 10 毫秒任务里：触发 10 毫秒测量事件 */
void app_xcp_task_10ms(void);

/* 收到一帧 CAN 时调用，ID 不是 master_id 的帧会被忽略 */
void app_xcp_can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd);

#endif /* APP_XCP_H */
