/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_port.h
 *
 * 移植层：临界区。协议栈改测量列表的状态、发送队列和激励暂存区时会进入临界区，
 * 防止任务和中断同时改同一块数据。
 *
 * 用哪个临界区实现，在包含协议栈头文件之前用宏选择：
 *   不指定                   临界区里什么也不做。只有一个上下文调用协议栈时够用
 *   MXCP_PORT_AURIX_TC3XX    英飞凌 AURIX TC3xx，TASKING 或 GCC
 *   MXCP_PORT_CORTEX_R5      ARM Cortex-R5，GCC
 * 也可以自己定义下面三项，比如用 RTOS 的接口或者多核之间的自旋锁：
 *   mxcp_critical_t             保存进入前状态用的类型
 *   MXCP_CRITICAL_ENTER(state)  保存状态并进入临界区
 *   MXCP_CRITICAL_LEAVE(state)  恢复 state 里的状态
 */
#ifndef MXCP_PORT_H
#define MXCP_PORT_H

#if defined(MXCP_PORT_AURIX_TC3XX)
#include "aurix_tc3xx/mxcp_port_aurix_tc3xx.h"
#elif defined(MXCP_PORT_CORTEX_R5)
#include "cortex_r5/mxcp_port_cortex_r5.h"
#endif

/* 什么也不做的默认实现 */
#ifndef mxcp_critical_t
#define mxcp_critical_t uint8_t
#endif
#ifndef MXCP_CRITICAL_ENTER
#define MXCP_CRITICAL_ENTER(state) ((void)(state))
#endif
#ifndef MXCP_CRITICAL_LEAVE
#define MXCP_CRITICAL_LEAVE(state) ((void)(state))
#endif

#endif /* MXCP_PORT_H */
