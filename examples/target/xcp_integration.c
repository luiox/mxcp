/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * xcp_integration.c
 *
 * 单镜像接入：所有入口都由同一任务调用，CAN 中断只操作驱动队列。这个文件只在主机和交叉编译器上编过，没有上板运行过。
 * 以 AURIX TC3xx 和 Cortex-R5 为例，编译协议栈时分别定义 MXCP_PORT_AURIX_TC3XX、MXCP_PORT_CORTEX_R5。
 */
#include "app_xcp.h"

#define APP_XCP_MASTER_ID 0x7E1u /* 上位机命令帧的 CAN ID，按工程的通信矩阵改 */
#define APP_XCP_SLAVE_ID 0x7E2u  /* 从站回复和测量帧的 CAN ID */

/* 启动阶段调用一次，其他核的独立固件不链接 mxcp */
void AppXcp_Startup(void)
{
    app_xcp_init(APP_XCP_MASTER_ID, APP_XCP_SLAVE_ID);
}

/*
 * CAN 接收：由协议任务（或裸机主循环）消费驱动队列时调用。
 * 从驱动取帧前先查 mxcp_can_tx_pending()，非零时留到下周期。
 * 接收、周期处理、测量事件和异步完成通知放在同一执行上下文。
 */
void AppXcp_CanRxIndication(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd)
{
    app_xcp_can_rx(id, data, len, is_fd);
}

/* 1 毫秒周期任务 */
void AppXcp_Task1ms(void)
{
    /* 应用自己的事：更新被测量的变量 */
    app_state = (uint8_t)((app_state + 1u) & 0x0Fu);
    /* 更新时间戳、发出发送队列里的测量帧、触发 1 毫秒测量事件 */
    app_xcp_task_1ms();
}

/* 同一个任务每 10 毫秒调用一次，不是另一个并行任务。 */
void AppXcp_Task10ms(void)
{
    app_xcp_task_10ms();
}
