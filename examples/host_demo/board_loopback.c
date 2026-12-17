/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * board_loopback.c
 *
 * 主机演示用的假硬件，实现 board.h 里的接口。
 */
#include <string.h>

#include "mxcp/mxcp_def.h"

#include "app_xcp.h"
#include "board.h"
#include "board_loopback.h"

static loopbus_frame_t frames[LOOPBUS_FRAME_MAX];
static uint8_t frame_count;
static uint8_t busy_frames;
static uint8_t cal_store_count;

/* 假 Flash，擦除后是 0xFF，写入时只能把 1 变成 0 */
static uint8_t fake_flash[APP_FLASH_SIZE];
static uint8_t flash_erased; /* 1 = 擦过之后还没写进去数据 */

void loopbus_clear(void)
{
    (void)memset(frames, 0, sizeof(frames));
    frame_count = 0u;
}

uint8_t loopbus_count(void)
{
    return frame_count;
}

const loopbus_frame_t *loopbus_frame(uint8_t index)
{
    return (index < frame_count) ? &frames[index] : NULL;
}

void loopbus_set_busy(uint8_t n)
{
    busy_frames = n;
}

uint8_t *loopbus_flash(void)
{
    return fake_flash;
}

uint8_t loopbus_cal_store_count(void)
{
    return cal_store_count;
}

/* ---------------- board.h ---------------- */

uint8_t board_can_send(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd, uint8_t is_extended)
{
    (void)is_extended;
    if (busy_frames != 0u) {
        busy_frames--;
        return 1u;
    }
    if ((frame_count < LOOPBUS_FRAME_MAX) && (len <= LOOPBUS_DATA_MAX)) {
        loopbus_frame_t *f = &frames[frame_count];
        f->id = id;
        f->len = len;
        f->is_fd = is_fd;
        (void)memcpy(f->data, data, (size_t)len);
        frame_count++;
    }
    return 0u;
}

uint8_t board_flash_erase(uint32_t addr, uint32_t len)
{
    uint32_t offset = addr - APP_FLASH_ADDR;
    if ((addr < APP_FLASH_ADDR) || (offset > sizeof(fake_flash)) || (len > (sizeof(fake_flash) - offset))) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memset(&fake_flash[offset], 0xFF, (size_t)len);
    flash_erased = 1u;
    return MXCP_OK;
}

uint8_t board_flash_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    uint32_t offset = addr - APP_FLASH_ADDR;
    uint32_t i;
    if ((addr < APP_FLASH_ADDR) || (offset > sizeof(fake_flash)) || (len > (sizeof(fake_flash) - offset))) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    if (flash_erased == 0u) {
        return MXCP_ERR_ACCESS_DENIED; /* 没擦过就写，真实 Flash 驱动也会拒绝 */
    }
    for (i = 0u; i < len; i++) {
        fake_flash[offset + i] = (uint8_t)(fake_flash[offset + i] & data[i]);
    }
    return MXCP_OK;
}

uint8_t board_flash_prepare(void)
{
    return MXCP_OK;
}

void board_flash_done(void)
{
    flash_erased = 0u;
}

uint8_t board_cal_store(void)
{
    cal_store_count++;
    return MXCP_OK;
}
