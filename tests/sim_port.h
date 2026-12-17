/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 测试用的临界区：用 sim_irq_enabled 模拟全局中断使能位。进入时记下它再关掉，退出时恢复。
 * sim_send() 每发一条命令都会检查它回到了原来的值，测试里也可以先把它清 0，
 * 模拟从中断里调用协议栈的情况。
 */
#ifndef SIM_PORT_H
#define SIM_PORT_H

#define mxcp_critical_t uint8_t

extern uint8_t sim_irq_enabled;

#define MXCP_CRITICAL_ENTER(state) \
    do { \
        (state) = sim_irq_enabled; \
        sim_irq_enabled = 0u; \
    } while (0)

#define MXCP_CRITICAL_LEAVE(state) \
    do { \
        sim_irq_enabled = (state); \
    } while (0)

#endif /* SIM_PORT_H */
