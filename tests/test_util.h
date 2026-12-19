/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 极简的断言宏，测试程序用。
 */
#ifndef TEST_UTIL_H
#define TEST_UTIL_H

#include <stdio.h>
#include <string.h>

extern int test_checks;
extern int test_failures;

#define CHECK(cond) \
    do { \
        test_checks++; \
        if (!(cond)) { \
            test_failures++; \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        } \
    } while (0)

#define CHECK_EQ(a, b) \
    do { \
        unsigned long test_a_ = (unsigned long)(a); \
        unsigned long test_b_ = (unsigned long)(b); \
        test_checks++; \
        if (test_a_ != test_b_) { \
            test_failures++; \
            printf("  FAIL %s:%d: %s == %s, got 0x%lX expected 0x%lX\n", __FILE__, __LINE__, #a, #b, test_a_, test_b_); \
        } \
    } while (0)

#define CHECK_MEM(ptr, expected, n) \
    do { \
        test_checks++; \
        if (memcmp((ptr), (expected), (size_t)(n)) != 0) { \
            unsigned test_i_; \
            test_failures++; \
            printf("  FAIL %s:%d: %s != %s (%u bytes)\n", __FILE__, __LINE__, #ptr, #expected, (unsigned)(n)); \
            printf("        actual  "); \
            for (test_i_ = 0u; test_i_ < (unsigned)(n); test_i_++) { \
                printf(" %02X", (unsigned)((const uint8_t *)(ptr))[test_i_]); \
            } \
            printf("\n        expected"); \
            for (test_i_ = 0u; test_i_ < (unsigned)(n); test_i_++) { \
                printf(" %02X", (unsigned)((const uint8_t *)(expected))[test_i_]); \
            } \
            printf("\n"); \
        } \
    } while (0)

void test_checksum(void);
void test_session(void);
void test_transport(void);
void test_dispatch(void);
void test_mem(void);
void test_seed(void);
void test_daq(void);
void test_stim(void);
void test_pag(void);
void test_pgm(void);
void test_can(void);

#endif /* TEST_UTIL_H */
