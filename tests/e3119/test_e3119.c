/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 与 E3119 台架使用同一份单镜像配置和适配代码，不依赖板级 SDK。
 */
#include "e3119_xcp.h"
#include "../test_util.h"

int test_checks;
int test_failures;
static uint8_t busy;
static uint8_t tx[16][8];
static unsigned sent;
static const uint8_t (*rx)[8];
static unsigned left;
static e3119_sample_t sample = {0x11223344u, 0x12345678u, 0xABCDu};

static uint8_t receive(mxcp_can_frame_t *frame)
{
    if (left == 0u) {
        return 0u;
    }
    frame->id = E3119_XCP_RX_ID;
    frame->len = 8u;
    frame->is_fd = 0u;
    frame->is_extended = 0u;
    frame->data = *rx++;
    left--;
    return 1u;
}

static uint8_t send_frame(const mxcp_can_frame_t *frame)
{
    CHECK_EQ(frame->id, E3119_XCP_TX_ID);
    CHECK_EQ(frame->len, 8u);
    CHECK_EQ(frame->is_fd, 0u);
    CHECK_EQ(frame->is_extended, 0u);
    if (busy != 0u) {
        return 1u;
    }
    CHECK(sent < 16u);
    if ((sent < 16u) && (frame->len == 8u)) {
        memcpy(tx[sent++], frame->data, 8u);
    }
    return 0u;
}

static void load(const uint8_t (*frames)[8], unsigned n)
{
    rx = frames;
    left = n;
    sent = 0u;
}

static void test_poll(void)
{
    static const uint8_t requests[][8] = {
        {0xFF, 0}, {0xFD}, {0xF4, 6, 0, 0, 0, 0, 1, 0}, {0xF4, 2, 0, 0, 5, 0, 1, 0},
        {0xF4, 1, 0, 1, 0, 0, 1, 0}, {0xF0, 1, 0xA5}, {0xD2}, {0xDA},
        {0xF4, 2, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF}
    };
    static const uint8_t connect[] = {0xFF, 5, 0x80, 8, 8, 0, 1, 1};
    static const uint8_t status[] = {0xFF, 0, 1, 0, 0, 0, 0xCC, 0xCC};
    static const uint8_t upload[] = {0xFF, 0x78, 0x56, 0x34, 0x12, 0xCD, 0xAB, 0xCC};
    CHECK_EQ(e3119_xcp_init(NULL, send_frame), 0u);
    CHECK_EQ(e3119_xcp_init(receive, NULL), 0u);
    CHECK_EQ(e3119_xcp_init(receive, send_frame), 1u);
    load(requests, 9u);
    busy = 1u;
    CHECK_EQ(e3119_xcp_step(sample), 1u);
    CHECK_EQ(left, 8u);
    CHECK_EQ(e3119_xcp_step(sample), 1u);
    CHECK_EQ(left, 8u);
    CHECK_EQ(sent, 0u);
    busy = 0u;
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(left, 4u);
    CHECK_EQ(mxcp_can_stats().cto_busy, 2u);
    CHECK_EQ(mxcp_can_stats().rx_blocked, 0u);
    CHECK_EQ(mxcp_can_stats().cto_dropped, 0u);
    CHECK_EQ(sent, 5u);
    CHECK_MEM(tx[0], connect, 8u);
    CHECK_MEM(tx[1], status, 8u);
    CHECK_MEM(tx[2], upload, 8u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 9u);
    CHECK_EQ(tx[3][0], 0xFEu);
    CHECK_EQ(tx[3][1], MXCP_ERR_ACCESS_DENIED);
    CHECK_EQ(tx[4][1], MXCP_ERR_ACCESS_DENIED);
    CHECK_EQ(tx[5][1], MXCP_ERR_ACCESS_LOCKED);
    CHECK_EQ(tx[6][1], MXCP_ERR_CMD_UNKNOWN);
    CHECK_EQ(tx[7][0], MXCP_PID_RES);
    CHECK_EQ(tx[7][1] & MXCP_DAQ_PROP_PID_OFF, 0u);
    CHECK_EQ(tx[8][1], MXCP_ERR_ACCESS_DENIED);
}

/* 给离线工具生成含时间戳和周期计数回绕的真实编码 DTO。总线时间是模拟值。 */
static void test_counter_trace(int emit)
{
    unsigned i;
    if (emit) {
        puts("bus_us,can_id,data");
    }
    sample.time_us = UINT32_MAX - 1500u;
    sample.cycle = 65534u;
    for (i = 0u; i < 128u; i++) {
        unsigned j;
        sent = 0u;
        sample.value = (uint16_t)(sample.cycle ^ 0x5A5Au);
        CHECK_EQ(e3119_xcp_step(sample), 0u);
        CHECK_EQ(sent, 1u);
        CHECK_EQ(tx[0][0], 0u);
        CHECK_EQ(mxcp_le32(&tx[0][1]), sample.time_us);
        CHECK_EQ(mxcp_le16(&tx[0][5]), sample.value);
        if (emit) {
            printf("%u,0x%X,", i * 1000u, E3119_XCP_TX_ID);
            for (j = 0u; j < 8u; j++) {
                printf("%02X", (unsigned)tx[0][j]);
            }
            putchar('\n');
        }
        sample.time_us += 1000u;
        sample.cycle++;
    }
}

/* 控制器恢复前，驱动先清旧帧，协议任务再重建会话。不能重放旧应答或测量帧。 */
static void test_recovery(void)
{
    static const uint8_t connect[][8] = {{0xFF}};
    static const uint8_t status[][8] = {{0xFD}, {0xFD}};
    unsigned i;
    /* 下一次带命令的 step 正好触发 10 分频采样。 */
    for (i = 0u; i < 9u; ++i) {
        sample.time_us += 1000u;
        CHECK_EQ(e3119_xcp_step(sample), 0u);
    }
    sample.time_us += 1000u;
    load(status, 2u);
    busy = 1u;
    CHECK_EQ(e3119_xcp_step(sample), 1u);
    CHECK_EQ(left, 1u);
    CHECK_EQ(mxcp_can_stats().depth, 1u);
    left = 0u;
    CHECK_EQ(e3119_xcp_init(receive, send_frame), 1u);
    busy = 0u;
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(mxcp_can_stats().depth, 0u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 0u);
    load(connect, 1u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 1u);
    CHECK_EQ(tx[0][0], MXCP_PID_RES);
    CHECK_EQ(tx[0][1], 5u);
    CHECK_EQ(mxcp_is_connected(), 1u);
}

static void test_measurement(int emit)
{
    static const uint8_t setup[][8] = {
        {0xD6}, {0xD5, 0, 1}, {0xD4, 0, 0, 0, 1}, {0xD3, 0, 0, 0, 0, 1},
        {0xE2}, {0xE1, 0, 2, 0, 4, 0, 1}, {0xE0, 0x20, 0, 0, 0, 0, 1}, {0xE0, 0x10, 0, 0, 0, 0, 1},
        {0xDE, 1}
    };
    static const uint8_t stop[][8] = {{0xDE, 0}, {0xFE}};
    static const uint8_t dto[] = {0, 0x44, 0x33, 0x22, 0x11, 0xCD, 0xAB, 0xCC};
    unsigned i;
    load(setup, 9u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 8u);
    for (i = 0; i < 8u; i++) {
        CHECK_EQ(tx[i][0], (i == 6u) ? MXCP_PID_ERR : MXCP_PID_RES);
    }
    CHECK_EQ(tx[6][1], MXCP_ERR_OUT_OF_RANGE);
    busy = 1u;
    CHECK_EQ(e3119_xcp_step(sample), 1u);
    CHECK_EQ(sent, 8u);
    /* 驱动恢复后必须先发启动应答，再发上个周期的完整 DTO，最后发本周期数据。 */
    busy = 0u;
    sample.value = 0x5678u;
    sample.time_us += 1000u;
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 11u);
    CHECK_EQ(tx[8][0], MXCP_PID_RES);
    CHECK_EQ(tx[8][1], 0u);
    CHECK_MEM(tx[9], dto, 8u);
    CHECK_EQ(mxcp_le32(&tx[10][1]), sample.time_us);
    CHECK_EQ(mxcp_le16(&tx[10][5]), sample.value);
    test_counter_trace(emit);
    /* 发送持续忙时保持采样，普通 DTO 只进 DAQ 队列。 */
    busy = 1u;
    for (i = 0; i < 5u; i++) {
        CHECK_EQ(e3119_xcp_step(sample), 0u);
    }
    CHECK_EQ(mxcp_daq_stats().daq_tx_dropped, 1u);
    busy = 0u;
    load(stop, 2u);
    CHECK_EQ(e3119_xcp_step(sample), 0u);
    CHECK_EQ(sent, 2u);
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(mxcp_daq_stats().daq_tx_dropped, 1u);
    CHECK_EQ(e3119_xcp_init(receive, send_frame), 1u);
    CHECK_EQ(mxcp_daq_stats().daq_tx_dropped, 0u);
    /* 重连后重新分配列表，同时检查 10 分频的首个采样周期。 */
    {
        static const uint8_t connect[][8] = {{0xFF}};
        static const uint8_t start[][8] = {{0xE0, 0x10, 0, 0, 0, 0, 10}, {0xDE, 1}};
        load(connect, 1u);
        CHECK_EQ(e3119_xcp_step(sample), 0u);
        load(setup, 6u);
        CHECK_EQ(e3119_xcp_step(sample), 0u);
        CHECK_EQ(e3119_xcp_step(sample), 0u);
        CHECK_EQ(sent, 6u);
        load(start, 2u);
        for (i = 1u; i <= 20u; ++i) {
            sample.time_us += 1000u;
            sample.value = (uint16_t)i;
            CHECK_EQ(e3119_xcp_step(sample), 0u);
            CHECK_EQ(sent, 2u + i / 10u);
        }
        CHECK_EQ(mxcp_le16(&tx[2][5]), 10u);
        CHECK_EQ(mxcp_le16(&tx[3][5]), 20u);
        CHECK_EQ(mxcp_le32(&tx[3][1]) - mxcp_le32(&tx[2][1]), 10000u);
    }
    test_recovery();
}

int main(int argc, char **argv)
{
    int emit = (argc == 2) && (strcmp(argv[1], "--trace") == 0);
    test_poll();
    test_measurement(emit);
    if (!emit || (test_failures != 0)) {
        printf("E3119 single image: %d checks, %d failures\n", test_checks, test_failures);
    }
    return (test_failures != 0) ? 1 : 0;
}
