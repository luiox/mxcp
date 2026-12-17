/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * AURIX TC3xx 的临界区。TASKING、TriCore GCC 和 HighTec LLVM。
 *
 * 进入时读中断控制寄存器 ICR，再关全局中断。退出时只在进入前中断是开着的情况下重新打开，
 * 所以从中断里调用协议栈时（进中断时全局中断已经关了）不会把中断错误地打开。
 * 只管当前这个核，多个核同时调用协议栈时要另外加锁。
 */
#ifndef MXCP_PORT_AURIX_TC3XX_H
#define MXCP_PORT_AURIX_TC3XX_H

#include <stdint.h>

/* ICR 的地址，和它里面全局中断使能位 IE 的位置 */
#define MXCP_PORT_ICR 0xFE2Cu
#define MXCP_PORT_ICR_IE 0x8000u

#define mxcp_critical_t uint32_t

#if defined(__TASKING__)
#define MXCP_PORT_READ_ICR() __mfcr(MXCP_PORT_ICR)
#define MXCP_PORT_DISABLE() __disable()
#define MXCP_PORT_ENABLE() __enable()
#define MXCP_CRITICAL_ENTER(state) \
    do { \
        (state) = (uint32_t)MXCP_PORT_READ_ICR(); \
        MXCP_PORT_DISABLE(); \
    } while (0)
#elif defined(__GNUC__) || defined(__clang__)
/* GCC 和 LLVM 共用 TriCore 指令，避免依赖不同发行版的 C 库头文件。 */
#define MXCP_CRITICAL_ENTER(state) \
    do { \
        __asm__ volatile ("mfcr %0,%1\n\tdisable" \
                          : "=d" (state) : "i" (MXCP_PORT_ICR) : "memory"); \
    } while (0)
#define MXCP_PORT_ENABLE() __asm__ volatile ("enable" : : : "memory")
#else
#error "Select a TriCore compiler or provide custom critical-section macros"
#endif

#define MXCP_CRITICAL_LEAVE(state) \
    do { \
        if (((state) & MXCP_PORT_ICR_IE) != 0u) { \
            MXCP_PORT_ENABLE(); \
        } \
    } while (0)

#endif /* MXCP_PORT_AURIX_TC3XX_H */
