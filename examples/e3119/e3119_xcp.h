/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 */
#ifndef E3119_XCP_H
#define E3119_XCP_H

#include "mxcp/mxcp_can.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 台架示例值，不是板级固定参数。 */
#define E3119_XCP_RX_ID 0x7E1u
#define E3119_XCP_TX_ID 0x7E2u
#define E3119_XCP_RX_BUDGET 4u
#define E3119_XCP_SAMPLE_BASE 0x10000u

typedef struct {
    uint32_t time_us;
    uint32_t cycle;
    uint16_t value;
} e3119_sample_t;

/* 驱动队列为空返回 0，成功返回 1。负载在下次取帧或本次 step 返回前保持有效。 */
typedef uint8_t (*e3119_receive_t)(mxcp_can_frame_t *frame);
/* 复制整帧后返回 0；当前未接收返回非零，不能在此等待邮箱空闲。 */
typedef uint8_t (*e3119_send_t)(const mxcp_can_frame_t *frame);

/* 单一任务启动时调用。缺失驱动回调返回 0，并停用原会话。 */
uint8_t e3119_xcp_init(e3119_receive_t receive, e3119_send_t send);
/* 同一个任务每毫秒传入一次完整快照。返回 1 表示应答仍待发送，0 表示无积压应答。 */
uint8_t e3119_xcp_step(e3119_sample_t sample);

#ifdef __cplusplus
}
#endif
#endif /* E3119_XCP_H */
