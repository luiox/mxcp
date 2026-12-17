/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * board_loopback.h
 *
 * 主机演示用的假硬件：发出去的 CAN 帧记在一个数组里当总线，Flash 是一块内存。
 */
#ifndef BOARD_LOOPBACK_H
#define BOARD_LOOPBACK_H

#include <stdint.h>

#define LOOPBUS_FRAME_MAX 64u
#define LOOPBUS_DATA_MAX 64u

typedef struct {
    uint32_t id;
    uint8_t len;
    uint8_t is_fd;
    uint8_t data[LOOPBUS_DATA_MAX];
} loopbus_frame_t;

/* 清掉总线上记录的帧 */
void loopbus_clear(void);
/* 总线上记录了多少帧，取第 index 帧 */
uint8_t loopbus_count(void);
const loopbus_frame_t *loopbus_frame(uint8_t index);
/* 让 CAN 驱动接下来 n 帧都回忙，模拟发送邮箱满 */
void loopbus_set_busy(uint8_t n);

/* 假 Flash 的内容，下标 0 对应 app_xcp.c 里 APP_FLASH_ADDR */
uint8_t *loopbus_flash(void);
/* board_cal_store() 被调用过的次数 */
uint8_t loopbus_cal_store_count(void);

#endif /* BOARD_LOOPBACK_H */
