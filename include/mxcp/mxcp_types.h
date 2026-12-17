/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_types.h
 *
 * 编译器和 CPU 适配：固定宽度整数、字节序读写、编译期检查。
 * 支持的编译器：MSVC、GCC（含 HighTec 和 AURIX Development Studio 的 TriCore 版本、
 * Arm GNU Toolchain）、Clang、TASKING。
 */
#ifndef MXCP_TYPES_H
#define MXCP_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mxcp_cfg.h"

/* 编译器识别，值为 1 表示当前编译器 */
#if defined(__TASKING__)
#define MXCP_COMPILER_TASKING 1
#else
#define MXCP_COMPILER_TASKING 0
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define MXCP_COMPILER_MSVC 1
#else
#define MXCP_COMPILER_MSVC 0
#endif

#if defined(__clang__)
#define MXCP_COMPILER_CLANG 1
#else
#define MXCP_COMPILER_CLANG 0
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define MXCP_COMPILER_GCC 1
#else
#define MXCP_COMPILER_GCC 0
#endif

/* CPU 识别，值为 1 表示当前 CPU */
#if defined(__tricore__)
#define MXCP_CPU_TRICORE 1
#else
#define MXCP_CPU_TRICORE 0
#endif

#if defined(__arm__) || defined(_M_ARM) || defined(_M_ARM64) || defined(__aarch64__)
#define MXCP_CPU_ARM 1
#else
#define MXCP_CPU_ARM 0
#endif

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#define MXCP_CPU_X86 1
#else
#define MXCP_CPU_X86 0
#endif

/* 指针宽度是否不超过 32 位，决定能否把指针直接放进协议里的 32 位地址 */
#if UINTPTR_MAX <= 0xFFFFFFFFu
#define MXCP_PTR_FITS_32BIT 1
#else
#define MXCP_PTR_FITS_32BIT 0
#endif

/*
 * CPU 字节序：1 = 小端。优先看编译器的预定义宏，没有宏的编译器（如 TASKING）
 * 由配置头文件里的 MXCP_CPU_LITTLE_ENDIAN 指定，默认按小端。
 */
#ifndef MXCP_CPU_LITTLE_ENDIAN
#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define MXCP_CPU_LITTLE_ENDIAN 1
#else
#define MXCP_CPU_LITTLE_ENDIAN 0
#endif
#elif defined(__LITTLE_ENDIAN__) || defined(__ARMEL__) || defined(__i386__) || defined(__x86_64__) || MXCP_COMPILER_MSVC
#define MXCP_CPU_LITTLE_ENDIAN 1
#elif defined(__BIG_ENDIAN__) || defined(__ARMEB__) || defined(__MIPSEB__) || defined(__sparc__)
#define MXCP_CPU_LITTLE_ENDIAN 0
#else
#define MXCP_CPU_LITTLE_ENDIAN 1
#endif
#endif

/*
 * 报文字节序是协议参数，就是 CONNECT 回复里告诉上位机的 BYTE_ORDER。多字节字段按它收发，
 * 校验里的按字求和也按它解释。小端 CPU 上一般配 0，测试时可以配 1 来覆盖大端代码。
 */

#define MXCP_INLINE static inline

/* 没用到的参数，用来消除警告 */
#define MXCP_UNUSED(x) ((void)(x))

/* 编译期检查，所有编译器都能用 */
#define MXCP_STATIC_ASSERT_CONCAT_(a, b) a##b
#define MXCP_STATIC_ASSERT_CONCAT(a, b) MXCP_STATIC_ASSERT_CONCAT_(a, b)
#define MXCP_STATIC_ASSERT(cond) typedef char MXCP_STATIC_ASSERT_CONCAT(mxcp_static_assert_, __LINE__)[(cond) ? 1 : -1]

/* 不允许对齐的结构体做任何假设：协议栈所有报文都按下面的函数逐字节读写 */

MXCP_INLINE uint16_t mxcp_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

MXCP_INLINE uint32_t mxcp_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

MXCP_INLINE uint16_t mxcp_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

MXCP_INLINE uint32_t mxcp_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

MXCP_INLINE void mxcp_le16_put(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

MXCP_INLINE void mxcp_le32_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

MXCP_INLINE void mxcp_be16_put(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

MXCP_INLINE void mxcp_be32_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

/* 按报文字节序读写，下面 4 个是协议栈内部统一使用的入口 */
#if MXCP_WIRE_BIG_ENDIAN
#define mxcp_get_u16 mxcp_be16
#define mxcp_get_u32 mxcp_be32
#define mxcp_put_u16 mxcp_be16_put
#define mxcp_put_u32 mxcp_be32_put
#else
#define mxcp_get_u16 mxcp_le16
#define mxcp_get_u32 mxcp_le32
#define mxcp_put_u16 mxcp_le16_put
#define mxcp_put_u32 mxcp_le32_put
#endif

#endif /* MXCP_TYPES_H */
