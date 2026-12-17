/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * app_xcp.c
 *
 * 应用层示例。协议栈本身只处理报文，存储器怎么访问、种子密钥怎么算、Flash 怎么擦写，
 * 都由这里的回调函数和 board.h 里的硬件接口决定。
 */
#include <stdint.h>
#include <string.h>

#include "mxcp/mxcp_can.h"

#include "app_xcp.h"
#include "board.h"

/* 1 表示用 CAN FD（测量帧最长 64 字节），0 表示经典 CAN（最长 8 字节） */
#ifndef APP_XCP_CAN_FD
#define APP_XCP_CAN_FD 0
#endif

volatile uint32_t app_ms_counter;
volatile float app_voltage;
volatile uint8_t app_state;

/* 协议栈最近一次发来的通知，取值 MXCP_NOTIFY_xxx */
uint8_t app_xcp_last_notify;

/* 标定数据两页：第 0 页是 ECU 平时用的，第 1 页给上位机在线调整，调好了再复制到第 0 页 */
static uint8_t cal_data[APP_CAL_PAGE_COUNT][APP_CAL_SIZE];
static uint8_t cal_ecu_page; /* ECU 当前用哪一页 */

/* 时间戳是微秒计数，由 1 毫秒任务累加 */
static volatile uint32_t time_us;

/* ---------------- 可以被上位机访问的存储区 ---------------- */

typedef struct {
    uint32_t addr; /* 上位机看到的起始地址 */
    void *mem;     /* 这块数据在存储器里的位置 */
    uint32_t len;
    uint8_t writable;
} region_t;

#define APP_REGION_COUNT 5u
static region_t regions[APP_REGION_COUNT];
static mxcp_addr_t cal_pages[APP_CAL_PAGE_COUNT];

static void add_region(uint8_t index, uint32_t addr, void *mem, uint32_t len, uint8_t writable)
{
    regions[index].addr = addr;
    regions[index].mem = mem;
    regions[index].len = len;
    regions[index].writable = writable;
}

/*
 * 找出 addr 开始的 len 字节落在哪块存储区里。先过一遍软件换页：地址落在标定段第 0 页时，
 * 换成 XCP 当前页上的对应地址。找不到返回 MXCP_ERR_ACCESS_DENIED。
 */
static uint8_t locate(mxcp_addr_t addr, uint32_t len, const region_t **region, uint32_t *offset)
{
    mxcp_addr_t a;
    uint8_t i;
    mxcp_pag_translate(addr, &a);
    if (a.ext != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    for (i = 0u; i < APP_REGION_COUNT; i++) {
        const region_t *r = &regions[i];
        if ((a.addr >= r->addr) && (len <= r->len) && ((a.addr - r->addr) <= (r->len - len))) {
            *region = r;
            *offset = a.addr - r->addr;
            return MXCP_OK;
        }
    }
    return MXCP_ERR_ACCESS_DENIED;
}

static uint8_t cb_read_mem(mxcp_addr_t addr, uint8_t *dst, uint32_t len)
{
    const region_t *r;
    uint32_t offset;
    uint8_t err = locate(addr, len, &r, &offset);
    if (err != MXCP_OK) {
        return err;
    }
    (void)memcpy(dst, (const uint8_t *)r->mem + offset, (size_t)len);
    return MXCP_OK;
}

static uint8_t cb_write_mem(mxcp_addr_t addr, const uint8_t *src, uint32_t len)
{
    const region_t *r;
    uint32_t offset;
    uint8_t err = locate(addr, len, &r, &offset);
    if (err != MXCP_OK) {
        return err;
    }
    if (r->writable == 0u) {
        return MXCP_ERR_WRITE_PROTECTED;
    }
    (void)memcpy((uint8_t *)r->mem + offset, src, (size_t)len);
    return MXCP_OK;
}

static uint32_t cb_timestamp(void)
{
    return time_us;
}

static void cb_on_notify(uint8_t notify)
{
    app_xcp_last_notify = notify;
}

/* SET_REQUEST：上位机要求把标定数据存起来 */
static uint8_t cb_on_request(uint8_t request)
{
    if ((request & MXCP_REQUEST_STORE_CAL) != 0u) {
        return board_cal_store();
    }
    return MXCP_OK; /* 测量配置只在 RAM 里，没有要保存的 */
}

/*
 * 种子和密钥的示例算法：种子是当前时间戳的 4 个字节，密钥是种子每个字节异或 0x5A。
 * 只用来说明回调怎么用，实际项目要换成自己的算法。
 */
#define APP_KEY_LEN 4u
#define APP_KEY_XOR 0x5Au
static uint32_t last_seed;

static uint8_t cb_get_seed(uint8_t resource, uint8_t *seed, uint8_t *len)
{
    uint32_t value = time_us ^ ((uint32_t)resource << 24);
    uint8_t i;
    for (i = 0u; i < APP_KEY_LEN; i++) {
        seed[i] = (uint8_t)(value >> (8u * i));
    }
    last_seed = value;
    *len = APP_KEY_LEN;
    return MXCP_OK;
}

static uint8_t cb_unlock(uint8_t resource, const uint8_t *key, uint8_t len)
{
    uint8_t i;
    (void)resource;
    if (len != APP_KEY_LEN) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    for (i = 0u; i < APP_KEY_LEN; i++) {
        if (key[i] != (uint8_t)(((last_seed >> (8u * i)) & 0xFFu) ^ APP_KEY_XOR)) {
            return MXCP_ERR_ACCESS_DENIED;
        }
    }
    return MXCP_OK;
}

/* 标定页：ECU 用哪一页由应用自己记着，切页后应用要用新页上的数据 */
static uint8_t cb_set_cal_page(uint8_t segment, uint8_t page, uint8_t mode)
{
    (void)segment;
    if (page >= APP_CAL_PAGE_COUNT) {
        return MXCP_ERR_PAGE_NOT_VALID;
    }
    if ((mode & MXCP_CAL_ECU) != 0u) {
        cal_ecu_page = page;
    }
    return MXCP_OK;
}

static uint8_t cb_get_cal_page(uint8_t segment, uint8_t mode)
{
    (void)segment;
    (void)mode;
    return cal_ecu_page;
}

static uint8_t cb_copy_cal_page(uint8_t src_segment, uint8_t src_page, uint8_t dst_segment, uint8_t dst_page)
{
    (void)src_segment;
    (void)dst_segment;
    if ((src_page >= APP_CAL_PAGE_COUNT) || (dst_page >= APP_CAL_PAGE_COUNT)) {
        return MXCP_ERR_PAGE_NOT_VALID;
    }
    (void)memcpy(cal_data[dst_page], cal_data[src_page], APP_CAL_SIZE);
    return MXCP_OK;
}

/* 刷写：具体的擦和写交给 board.h 里的 Flash 驱动接口 */
static uint8_t cb_pgm_start(void)
{
    return MXCP_OK;
}

static uint8_t cb_pgm_clear(mxcp_addr_t addr, uint32_t len)
{
    if (len == 0u) {
        /* 功能模式：擦地址所在的扇区，这个例子只有一个扇区 */
        if ((addr.addr < APP_FLASH_ADDR) || (addr.addr >= (APP_FLASH_ADDR + APP_FLASH_SIZE))) {
            return MXCP_ERR_ACCESS_DENIED;
        }
        len = APP_FLASH_SIZE;
    }
    return board_flash_erase(addr.addr, len);
}

static uint8_t cb_pgm_program(mxcp_addr_t addr, const uint8_t *data, uint32_t len)
{
    return board_flash_write(addr.addr, data, len);
}

static uint8_t cb_pgm_prepare(void)
{
    return board_flash_prepare();
}

static uint8_t cb_pgm_reset(void)
{
    board_flash_done();
    return MXCP_OK;
}

/* ---------------- 配置表 ---------------- */

/* 事件通道：下标就是 mxcp_event() 的参数 */
#define APP_EVENT_1MS 0u
#define APP_EVENT_10MS 1u
static const mxcp_event_cfg_t events[] = {
    {1u, MXCP_TIME_UNIT_1MS, 0u, 4u, "1ms"},
    {10u, MXCP_TIME_UNIT_1MS, 0u, 4u, "10ms"},
};

static const mxcp_id_cfg_t ids[] = {
    {MXCP_ID_ASCII_TEXT, "mxcp example"},
    {MXCP_ID_FILE_TO_UPLOAD, "mxcp_example.a2l"},
};

/* 标定段：两页。属性只是告诉上位机：ECU 访问的同时 XCP 可以读，不可以写 */
static const mxcp_segment_cfg_t segments[] = {
    {"cal", APP_CAL_PAGE_COUNT, 0u, (uint8_t)(MXCP_PAGE_ECU_WITH | MXCP_PAGE_XCP_READ_WITH | MXCP_PAGE_XCP_WRITE_WITHOUT), cal_pages, APP_CAL_SIZE},
};

static const mxcp_sector_cfg_t sectors[] = {
    {{APP_FLASH_ADDR, 0u}, APP_FLASH_SIZE, "app"},
};

static const mxcp_callbacks_t callbacks = {
    cb_read_mem,
    cb_write_mem,
    cb_timestamp,
    cb_on_notify,
    cb_on_request,
    cb_get_seed,
    cb_unlock,
    NULL, /* user_cmd：没有自定义命令 */
    cb_set_cal_page,
    cb_get_cal_page,
    cb_copy_cal_page,
    NULL, /* set_segment_mode：不支持冻结 */
    cb_pgm_start,
    cb_pgm_clear,
    cb_pgm_program,
    cb_pgm_prepare,
    cb_pgm_reset,
};

static mxcp_can_cfg_t can_cfg;

static uint8_t cb_can_send(const mxcp_can_frame_t *frame)
{
    return board_can_send(frame->id, frame->data, frame->len, frame->is_fd, frame->is_extended);
}

/* ---------------- 对外函数 ---------------- */

uint32_t app_xcp_cal_addr(uint8_t page)
{
    return (page < APP_CAL_PAGE_COUNT) ? (uint32_t)(APP_ADDR_CAL_BASE + ((uint32_t)page * APP_CAL_SIZE)) : 0u;
}

void app_xcp_init(uint32_t master_id, uint32_t slave_id)
{
    uint8_t i;

    (void)memset(cal_data, 0, sizeof(cal_data));
    cal_ecu_page = 0u;
    time_us = 0u;
    app_xcp_last_notify = 0xFFu;

    /* 测量变量只读，标定页可读可写。地址扩展一律是 0 */
    add_region(0u, APP_ADDR_MS_COUNTER, (void *)(uintptr_t)&app_ms_counter, (uint32_t)sizeof(app_ms_counter), 0u);
    add_region(1u, APP_ADDR_VOLTAGE, (void *)(uintptr_t)&app_voltage, (uint32_t)sizeof(app_voltage), 0u);
    add_region(2u, APP_ADDR_STATE, (void *)(uintptr_t)&app_state, (uint32_t)sizeof(app_state), 0u);
    for (i = 0u; i < APP_CAL_PAGE_COUNT; i++) {
        add_region((uint8_t)(3u + i), app_xcp_cal_addr(i), cal_data[i], APP_CAL_SIZE, 1u);
        cal_pages[i].addr = app_xcp_cal_addr(i);
        cal_pages[i].ext = 0u;
    }

    (void)memset(&can_cfg, 0, sizeof(can_cfg));
    can_cfg.xcp.callbacks = &callbacks;
    can_cfg.xcp.events = events;
    can_cfg.xcp.event_count = (uint16_t)(sizeof(events) / sizeof(events[0]));
    can_cfg.xcp.ids = ids;
    can_cfg.xcp.id_count = (uint16_t)(sizeof(ids) / sizeof(ids[0]));
    can_cfg.xcp.segments = segments;
    can_cfg.xcp.segment_count = (uint8_t)(sizeof(segments) / sizeof(segments[0]));
    can_cfg.xcp.sectors = sectors;
    can_cfg.xcp.sector_count = (uint8_t)(sizeof(sectors) / sizeof(sectors[0]));
    /* 测量、激励、刷写要种子密钥，标定页不要 */
    can_cfg.xcp.protected_resources = (uint8_t)(MXCP_RES_DAQ | MXCP_RES_STIM | MXCP_RES_PGM);

    can_cfg.master_id = master_id;
    can_cfg.slave_id = slave_id;
    can_cfg.is_fd = (uint8_t)APP_XCP_CAN_FD;
    can_cfg.is_extended = 0u; /* 标准帧 */
    can_cfg.pad_to_8 = 1u;
    can_cfg.pad_byte = 0xCCu;
    can_cfg.daq_id_fixed = 0u;
    can_cfg.can_send = cb_can_send;
    mxcp_can_init(&can_cfg);
}

void app_xcp_task_1ms(void)
{
    app_ms_counter++;
    time_us += 1000u;
    mxcp_main_function();
    mxcp_event(APP_EVENT_1MS);
}

void app_xcp_task_10ms(void)
{
    mxcp_event(APP_EVENT_10MS);
}

void app_xcp_can_rx(uint32_t id, const uint8_t *data, uint8_t len, uint8_t is_fd)
{
    mxcp_can_rx(id, data, len, is_fd);
}
