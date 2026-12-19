/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_port.h
 *
 * 这些临界区只保护部分 DAQ/STIM 操作，不能使协议层可重入。
 * 自带实现只屏蔽本核中断。跨核投递须另行提供 mxcp_dispatch_lock_t。
 *
 * 用哪个临界区实现，在包含协议栈头文件之前用宏选择：
 *   不指定                   临界区里什么也不做。只有一个上下文调用协议栈时够用
 *   MXCP_PORT_AURIX_TC3XX    英飞凌 AURIX TC3xx，TASKING、GCC 或 HighTec LLVM
 *   MXCP_PORT_CORTEX_R5      ARM Cortex-R5，GCC
 * 也可以自己定义下面三项，比如用 RTOS 的接口或者多核之间的自旋锁：
 *   mxcp_critical_t             保存进入前状态用的类型
 *   MXCP_CRITICAL_ENTER(state)  保存状态并进入临界区
 *   MXCP_CRITICAL_LEAVE(state)  恢复 state 里的状态
 */
#ifndef MXCP_PORT_H
#define MXCP_PORT_H

#include <stdint.h>

#if defined(mxcp_critical_t) || defined(MXCP_CRITICAL_ENTER) || defined(MXCP_CRITICAL_LEAVE)
#if !defined(mxcp_critical_t) || !defined(MXCP_CRITICAL_ENTER) || !defined(MXCP_CRITICAL_LEAVE)
#error "Custom critical sections require mxcp_critical_t, MXCP_CRITICAL_ENTER and MXCP_CRITICAL_LEAVE"
#endif
#elif defined(MXCP_PORT_AURIX_TC3XX)
#include "aurix_tc3xx/mxcp_port_aurix_tc3xx.h"
#elif defined(MXCP_PORT_CORTEX_R5)
#include "cortex_r5/mxcp_port_cortex_r5.h"
#else
/* 单执行上下文的默认实现。 */
#define mxcp_critical_t uint8_t
#define MXCP_CRITICAL_ENTER(state) ((state) = 0u)
#define MXCP_CRITICAL_LEAVE(state) ((void)(state))
#endif

#endif /* MXCP_PORT_H */
