/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * xcp_integration.c
 *
 * 目标板上把协议栈挂到任务和中断上的写法。这个文件只在主机和交叉编译器上编过，没有上板运行过。
 * 以 AURIX TC3xx 和 Cortex-R5 为例，编译协议栈时分别定义 MXCP_PORT_AURIX_TC3XX、MXCP_PORT_CORTEX_R5。
 */
#include "app_xcp.h"

#define APP_XCP_MASTER_ID 0x7E1u /* 上位机命令帧的 CAN ID，按工程的通信矩阵改 */
#define APP_XCP_SLAVE_ID 0x7E2u  /* 从站回复和测量帧的 CAN ID */

/* 启动阶段调用一次，之后任务和中断才开始用协议栈 */
void AppXcp_Startup(void)
{
    app_xcp_init(APP_XCP_MASTER_ID, APP_XCP_SLAVE_ID);
}

/*
 * CAN 接收：驱动的接收指示里每收到一帧调用一次。放在接收任务里或中断里都可以，
 * 收到帧的地方要唯一，不要在两个地方同时调用。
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

/* 10 毫秒周期任务 */
void AppXcp_Task10ms(void)
{
    app_xcp_task_10ms();
}
