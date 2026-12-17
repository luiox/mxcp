/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * demo_main.c
 *
 * 主机上能跑的演示：一个脚本扮演上位机，按顺序把协议栈走一遍，每一步打印收到的回复。
 *   连接、查状态、读标识
 *   读变量（SET_MTA、UPLOAD）
 *   改标定参数（DOWNLOAD、SET_CAL_PAGE、GET_CAL_PAGE、COPY_CAL_PAGE）
 *   解锁测量资源（GET_SEED、UNLOCK），配置并启动测量，收几帧测量数据
 *   解锁刷写资源，擦除、编程，退出刷写后检查 Flash 里的内容
 * 多字节字段按报文字节序写，和协议栈的配置保持一致。
 */
#include <stdio.h>
#include <string.h>

#include "mxcp/mxcp_def.h"
#include "mxcp/mxcp_types.h"

#include "app_xcp.h"
#include "board_loopback.h"

#define MASTER_ID 0x7E1u
#define SLAVE_ID 0x7E2u

static uint8_t cmd[8];
static uint8_t cmd_len;
static int failures;

static void put_u8(uint8_t v)
{
    cmd[cmd_len++] = v;
}

static void put_u16(uint16_t v)
{
    mxcp_put_u16(&cmd[cmd_len], v);
    cmd_len = (uint8_t)(cmd_len + 2u);
}

static void put_u32(uint32_t v)
{
    mxcp_put_u32(&cmd[cmd_len], v);
    cmd_len = (uint8_t)(cmd_len + 4u);
}

static void put_bytes(const uint8_t *p, uint8_t n)
{
    (void)memcpy(&cmd[cmd_len], p, (size_t)n);
    cmd_len = (uint8_t)(cmd_len + n);
}

/* 组命令：begin() 填命令码，put_xxx() 填参数，然后 command() 发出去 */
static void begin(uint8_t code)
{
    cmd_len = 0u;
    put_u8(code);
}

static void dump_frame(const char *arrow, uint32_t id, const uint8_t *data, uint8_t len)
{
    uint8_t i;
    printf("    %s ID 0x%03lX:", arrow, (unsigned long)id);
    for (i = 0u; i < len; i++) {
        printf(" %02X", data[i]);
    }
    printf("\n");
}

/*
 * 发命令，打印命令和回复。要求回复以 FF 开头，否则记一次失败。
 * 返回回复帧，没有回复时返回 NULL。
 */
static const loopbus_frame_t *command(const char *title)
{
    const loopbus_frame_t *f;
    printf("%s\n", title);
    while (cmd_len < 8u) {
        put_u8(0u); /* 经典 CAN 命令帧补满 8 字节 */
    }
    loopbus_clear();
    dump_frame("->", MASTER_ID, cmd, cmd_len);
    app_xcp_can_rx(MASTER_ID, cmd, 8u, 0u);
    f = loopbus_frame(0u);
    if (f == NULL) {
        printf("    没有回复\n");
        failures++;
    } else {
        dump_frame("<-", f->id, f->data, f->len);
        if (f->data[0] != MXCP_PID_RES) {
            failures++;
        }
    }
    return f;
}

/* 要一件事成立，不成立记一次失败 */
static void expect(int ok, const char *what)
{
    if (ok == 0) {
        printf("    不符合预期：%s\n", what);
        failures++;
    }
}

static void set_mta(uint32_t addr)
{
    begin(MXCP_CMD_SET_MTA);
    put_u8(0u);
    put_u8(0u);
    put_u8(0u); /* 地址扩展 */
    put_u32(addr);
    (void)command("SET_MTA 设传输地址");
}

/* 取种子再给密钥，解开一个资源 */
static void unlock(uint8_t resource)
{
    const loopbus_frame_t *f;
    uint8_t key[4];
    uint8_t i;
    uint8_t n;

    begin(MXCP_CMD_GET_SEED);
    put_u8(0u);
    put_u8(resource);
    f = command("GET_SEED 取种子");
    if ((f == NULL) || (f->data[0] != MXCP_PID_RES)) {
        return;
    }
    n = f->data[1]; /* 已经解锁的资源回长度 0 */
    if (n > sizeof(key)) {
        n = (uint8_t)sizeof(key);
    }
    for (i = 0u; i < n; i++) {
        key[i] = (uint8_t)(f->data[2u + i] ^ 0x5Au); /* 和 app_xcp.c 里的示例算法一致 */
    }
    begin(MXCP_CMD_UNLOCK);
    put_u8(n);
    put_bytes(key, n);
    (void)command("UNLOCK 给密钥");
}

int main(void)
{
    const loopbus_frame_t *f;
    const uint32_t page0 = app_xcp_cal_addr(0u);
    const uint32_t page1 = app_xcp_cal_addr(1u);
    static const uint8_t new_value[4] = {0x00u, 0x00u, 0x80u, 0x3Fu}; /* 浮点数 1.0 */
    static const uint8_t image[4] = {0x12u, 0x34u, 0x56u, 0x78u};
    uint8_t ms;

    app_xcp_init(MASTER_ID, SLAVE_ID);

    /* 连接 */
    begin(MXCP_CMD_CONNECT);
    put_u8(0u);
    f = command("CONNECT");
    if (f != NULL) {
        expect(f->data[1] == (uint8_t)(MXCP_RES_CAL_PAG | MXCP_RES_DAQ | MXCP_RES_STIM | MXCP_RES_PGM), "CONNECT 回复的资源位");
    }
    begin(MXCP_CMD_GET_STATUS);
    f = command("GET_STATUS");
    if (f != NULL) {
        expect(f->data[2] == (uint8_t)(MXCP_RES_DAQ | MXCP_RES_STIM | MXCP_RES_PGM), "一开始测量、激励、刷写都锁着");
    }
    begin(MXCP_CMD_GET_ID);
    put_u8(MXCP_ID_ASCII_TEXT);
    f = command("GET_ID 读标识");
    if ((f != NULL) && (f->data[0] == MXCP_PID_RES)) {
        char text[64];
        uint32_t total = mxcp_get_u32(&f->data[4]); /* 文本总长度 */
        uint32_t got = 0u;
        if (total > sizeof(text)) {
            total = sizeof(text);
        }
        if (f->data[1] != 0u) {
            /* 文本跟着回复一起回来了 */
            (void)memcpy(text, &f->data[8], (size_t)total);
        } else {
            /* 回复里放不下，协议栈把文本放到传输地址，用 UPLOAD 分几次取 */
            while (got < total) {
                uint8_t n = (uint8_t)(((total - got) > 6u) ? 6u : (total - got));
                begin(MXCP_CMD_UPLOAD);
                put_u8(n);
                f = command("UPLOAD 取标识文本");
                if ((f == NULL) || (f->data[0] != MXCP_PID_RES)) {
                    break;
                }
                (void)memcpy(&text[got], &f->data[1], (size_t)n);
                got += n;
            }
        }
        printf("    标识：%.*s\n", (int)total, text); /* 标识文本不以 0 结尾，长度就是 GET_ID 回复里的那个数 */
    }

    /* 读变量 */
    set_mta(APP_ADDR_MS_COUNTER);
    begin(MXCP_CMD_UPLOAD);
    put_u8(4u);
    f = command("UPLOAD 读 4 字节");
    if ((f != NULL) && (f->data[0] == MXCP_PID_RES)) {
        printf("    读到 %lu\n", (unsigned long)mxcp_get_u32(&f->data[1]));
    }

    /* 改标定参数：先写到第 1 页，让 ECU 切到第 1 页，再复制回第 0 页 */
    set_mta(page1);
    begin(MXCP_CMD_DOWNLOAD);
    put_u8(4u);
    put_bytes(new_value, 4u);
    (void)command("DOWNLOAD 往第 1 页写 4 字节");
    begin(MXCP_CMD_SET_CAL_PAGE);
    put_u8((uint8_t)(MXCP_CAL_ECU | MXCP_CAL_XCP));
    put_u8(0u); /* 段号 */
    put_u8(1u); /* 页号 */
    (void)command("SET_CAL_PAGE 切到第 1 页");
    begin(MXCP_CMD_GET_CAL_PAGE);
    put_u8(MXCP_CAL_ECU);
    put_u8(0u);
    f = command("GET_CAL_PAGE 查 ECU 当前页");
    if (f != NULL) {
        expect(f->data[3] == 1u, "ECU 当前页是 1");
    }
    begin(MXCP_CMD_COPY_CAL_PAGE);
    put_u8(0u); /* 源段 */
    put_u8(1u); /* 源页 */
    put_u8(0u); /* 目标段 */
    put_u8(0u); /* 目标页 */
    (void)command("COPY_CAL_PAGE 把第 1 页复制到第 0 页");
    set_mta(page0);
    begin(MXCP_CMD_UPLOAD);
    put_u8(4u);
    f = command("UPLOAD 读第 0 页");
    if ((f != NULL) && (f->data[0] == MXCP_PID_RES)) {
        expect(memcmp(&f->data[1], new_value, 4u) == 0, "第 0 页已经是新值");
    }

    /* 测量。经典 CAN 一帧放不下两个 4 字节元素，所以每个 ODT 放一个元素，每毫秒发两帧 */
    unlock(MXCP_RES_DAQ);
    begin(MXCP_CMD_FREE_DAQ);
    (void)command("FREE_DAQ");
    begin(MXCP_CMD_ALLOC_DAQ);
    put_u8(0u);
    put_u16(1u);
    (void)command("ALLOC_DAQ 分配 1 个测量列表");
    begin(MXCP_CMD_ALLOC_ODT);
    put_u8(0u);
    put_u16(0u);
    put_u8(2u);
    (void)command("ALLOC_ODT 列表 0 用 2 个 ODT");
    begin(MXCP_CMD_ALLOC_ODT_ENTRY);
    put_u8(0u);
    put_u16(0u);
    put_u8(0u);
    put_u8(1u);
    (void)command("ALLOC_ODT_ENTRY ODT 0 放 1 个元素");
    begin(MXCP_CMD_ALLOC_ODT_ENTRY);
    put_u8(0u);
    put_u16(0u);
    put_u8(1u);
    put_u8(1u);
    (void)command("ALLOC_ODT_ENTRY ODT 1 放 1 个元素");
    begin(MXCP_CMD_SET_DAQ_PTR);
    put_u8(0u);
    put_u16(0u);
    put_u8(0u);
    put_u8(0u);
    (void)command("SET_DAQ_PTR 指到 ODT 0 的第 0 个元素");
    begin(MXCP_CMD_WRITE_DAQ);
    put_u8(0u); /* 位偏移 */
    put_u8(4u);
    put_u8(0u);
    put_u32(APP_ADDR_MS_COUNTER);
    (void)command("WRITE_DAQ 元素：app_ms_counter，4 字节");
    begin(MXCP_CMD_SET_DAQ_PTR);
    put_u8(0u);
    put_u16(0u);
    put_u8(1u);
    put_u8(0u);
    (void)command("SET_DAQ_PTR 指到 ODT 1 的第 0 个元素");
    begin(MXCP_CMD_WRITE_DAQ);
    put_u8(0u);
    put_u8(4u);
    put_u8(0u);
    put_u32(APP_ADDR_VOLTAGE);
    (void)command("WRITE_DAQ 元素：app_voltage，4 字节");
    begin(MXCP_CMD_SET_DAQ_LIST_MODE);
    put_u8(0u);  /* 模式位：带 ODT 编号，不带时间戳，方向是测量 */
    put_u16(0u); /* 列表 0 */
    put_u16(0u); /* 事件通道 0：1 毫秒 */
    put_u8(1u);  /* 分频 1 */
    put_u8(0u);  /* 优先级 */
    (void)command("SET_DAQ_LIST_MODE 挂到 1 毫秒事件");
    begin(MXCP_CMD_START_STOP_DAQ_LIST);
    put_u8(1u);
    put_u16(0u);
    f = command("START_STOP_DAQ_LIST 启动");
    if (f != NULL) {
        expect(f->data[1] == 0u, "这个列表的 ODT 编号从 0 开始");
    }
    printf("跑 5 毫秒，每毫秒两帧：[ODT 编号][数据 4 字节]\n");
    for (ms = 0u; ms < 5u; ms++) {
        const loopbus_frame_t *f0;
        const loopbus_frame_t *f1;
        app_voltage = (float)ms * 0.5f;
        loopbus_clear();
        app_xcp_task_1ms();
        f0 = loopbus_frame(0u);
        f1 = loopbus_frame(1u);
        if ((f0 == NULL) || (f1 == NULL)) {
            printf("    这一毫秒没发齐两帧\n");
            failures++;
        } else {
            float voltage;
            dump_frame("<-", f0->id, f0->data, f0->len);
            dump_frame("<-", f1->id, f1->data, f1->len);
            expect((f0->data[0] == 0u) && (f1->data[0] == 1u), "帧里的 ODT 编号是 0 和 1");
            (void)memcpy(&voltage, &f1->data[1], sizeof(voltage));
            printf("    app_ms_counter=%lu app_voltage=%.1f\n", (unsigned long)mxcp_get_u32(&f0->data[1]), (double)voltage);
        }
    }
    begin(MXCP_CMD_START_STOP_DAQ_LIST);
    put_u8(0u);
    put_u16(0u);
    (void)command("START_STOP_DAQ_LIST 停止");

    /* 刷写 */
    unlock(MXCP_RES_PGM);
    begin(MXCP_CMD_PROGRAM_START);
    (void)command("PROGRAM_START 进入刷写");
    set_mta(APP_FLASH_ADDR);
    begin(MXCP_CMD_PROGRAM_CLEAR);
    put_u8(MXCP_PGM_CLEAR_ABSOLUTE);
    put_u8(0u);
    put_u8(0u);
    put_u32(16u);
    (void)command("PROGRAM_CLEAR 从传输地址擦 16 字节");
    begin(MXCP_CMD_PROGRAM);
    put_u8(4u);
    put_bytes(image, 4u);
    (void)command("PROGRAM 写 4 字节");
    begin(MXCP_CMD_PROGRAM_PREPARE);
    put_u8(0u);
    put_u16(4u);
    (void)command("PROGRAM_PREPARE");
    /* 刷写期间存储器访问是锁着的，回读要等退出刷写以后 */
    begin(MXCP_CMD_PROGRAM_RESET);
    (void)command("PROGRAM_RESET 退出刷写，会话随之结束");
    f = loopbus_frame(1u);
    expect((f != NULL) && (f->data[0] == MXCP_PID_EV) && (f->data[1] == MXCP_EV_SESSION_TERMINATED), "之后收到会话结束事件");
    expect(memcmp(loopbus_flash(), image, sizeof(image)) == 0, "Flash 里的数据和写进去的一样");

    printf("\n%d 处不符合预期\n", failures);
    return (failures != 0) ? 1 : 0;
}
