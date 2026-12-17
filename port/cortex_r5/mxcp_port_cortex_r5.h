/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * ARM Cortex-R5 的临界区，用 Arm GNU Toolchain 的 GCC。
 *
 * 进入时读程序状态寄存器 CPSR，再屏蔽 IRQ 和 FIQ。退出时把保存下来的 CPSR 控制字段写回去，
 * 中断状态和进入前完全一样。
 */
#ifndef MXCP_PORT_CORTEX_R5_H
#define MXCP_PORT_CORTEX_R5_H

#include <stdint.h>

#if !defined(__GNUC__) || defined(__clang__)
#error "mxcp_port_cortex_r5.h 只支持 GCC"
#endif
#if !defined(__arm__)
#error "mxcp_port_cortex_r5.h 只能用在 ARM 上"
#endif

#define mxcp_critical_t uint32_t

#define MXCP_CRITICAL_ENTER(state) \
    do { \
        __asm__ volatile ("mrs %0, cpsr\n\tcpsid if" : "=r"(state) : : "memory"); \
    } while (0)

#define MXCP_CRITICAL_LEAVE(state) \
    do { \
        __asm__ volatile ("msr cpsr_c, %0" : : "r"(state) : "memory"); \
    } while (0)

#endif /* MXCP_PORT_CORTEX_R5_H */
