/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * CAN 的 MAX_CTO 和 MAX_DTO 相同，用独立传输层覆盖两者不同的情况。
 */
#include "sim.h"
#include "test_util.h"

static uint8_t reply[16];
static uint16_t reply_len;

static void capture(const uint8_t *data, uint16_t len)
{
    reply_len = len;
    if (len <= sizeof(reply)) {
        (void)memcpy(reply, data, len);
    }
}

static uint8_t oversized_reply(const uint8_t *cto, uint16_t len, uint8_t *resp, uint16_t *n)
{
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    MXCP_UNUSED(resp);
    *n = 8u;
    return MXCP_OK;
}

#if MXCP_ENABLE_USER_CMD
static uint8_t user_reply(uint8_t sub, const uint8_t *data, uint16_t len, uint8_t *resp, uint16_t *n, uint16_t max_len)
{
    MXCP_UNUSED(sub);
    CHECK_EQ(max_len, 7u);
    return oversized_reply(data, len, resp, n);
}
#endif

static void expect_error(const uint8_t *cmd, uint16_t len, uint8_t err)
{
    reply_len = 0u;
    mxcp_rx(cmd, len);
    CHECK_EQ(reply_len, 2u);
    CHECK_EQ(reply[0], MXCP_PID_ERR);
    CHECK_EQ(reply[1], err);
}

void test_transport(void)
{
    static const uint8_t connect[] = {MXCP_CMD_CONNECT, 0u};
    static const uint8_t upload[] = {MXCP_CMD_UPLOAD, 8u};
    static const uint8_t tl_cmd[] = {MXCP_CMD_TRANSPORT_LAYER, 0u};
    mxcp_transport_t tl = {8u, 64u, 1u, 0u, capture, NULL, oversized_reply};
    mxcp_cfg_t cfg = {0};
    mxcp_callbacks_t cb = sim_callbacks;
    cfg.transport = &tl;
    cfg.callbacks = &cb;
    mxcp_init(&cfg);
    mxcp_rx(connect, sizeof(connect));
    CHECK_EQ(mxcp_is_connected(), 1u);
    {
        static const uint8_t long_cto[9] = {MXCP_CMD_GET_STATUS};
        static const uint8_t info[7] = {0};
        expect_error(long_cto, sizeof(long_cto), MXCP_ERR_CMD_SYNTAX);
        reply_len = 0u;
        mxcp_send_event(MXCP_EV_USER, info, sizeof(info));
        CHECK_EQ(reply_len, 0u);
        mxcp_send_event(MXCP_EV_USER, info, 6u);
        CHECK_EQ(reply_len, 8u);
    }
    sim_ram[0] = 0x5Au;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_MTA);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U8(0u);
    CMD_U32(SIM_RAM_BASE);
    mxcp_rx(sim_cto, sim_cto_len);
    expect_error(upload, sizeof(upload), MXCP_ERR_OUT_OF_RANGE);
    expect_error(tl_cmd, sizeof(tl_cmd), MXCP_ERR_OUT_OF_RANGE);
#if MXCP_ENABLE_USER_CMD
    {
        static const uint8_t user[] = {MXCP_CMD_USER, 0u};
        cb.user_cmd = user_reply;
        expect_error(user, sizeof(user), MXCP_ERR_OUT_OF_RANGE);
    }
#endif
    /* 拒绝过长请求，不能推进 MTA。 */
    {
        static const uint8_t one[] = {MXCP_CMD_UPLOAD, 1u};
        mxcp_rx(one, sizeof(one));
        CHECK_EQ(reply_len, 2u);
        CHECK_EQ(reply[0], MXCP_PID_RES);
        CHECK_EQ(reply[1], 0x5Au);
    }
    tl.max_cto = 16u;
    tl.max_dto = 8u;
    mxcp_init(&cfg);
    mxcp_rx(connect, sizeof(connect));
    mxcp_rx(sim_cto, sim_cto_len);
    mxcp_rx(upload, sizeof(upload));
    CHECK_EQ(reply_len, 9u);
    CHECK_EQ(reply[0], MXCP_PID_RES);
    CHECK_EQ(reply[1], 0x5Au);

#if !MXCP_DIRECT_MEMORY_ACCESS
    /* 缺失的内存回调默认拒绝，不把协议地址当作本机指针。 */
    {
        static const uint8_t download[] = {MXCP_CMD_DOWNLOAD, 1u, 0u};
        cb.read_mem = NULL;
        cb.write_mem = NULL;
        expect_error(upload, sizeof(upload), MXCP_ERR_ACCESS_DENIED);
        expect_error(download, sizeof(download), MXCP_ERR_ACCESS_DENIED);
    }
#endif
#if MXCP_ENABLE_PAG && (MXCP_PAG_MAX_SEGMENTS < 255)
    {
        static const mxcp_segment_cfg_t segments[MXCP_PAG_MAX_SEGMENTS + 1u] = {0};
        cfg.segment_count = MXCP_PAG_MAX_SEGMENTS + 1u;
        cfg.segments = segments;
        mxcp_init(&cfg);
        mxcp_rx(connect, sizeof(connect));
        CHECK_EQ(mxcp_is_connected(), 0u);
        cfg.segment_count = 0u;
    }
#endif
    tl.max_cto = 7u;
    mxcp_init(&cfg);
    mxcp_rx(connect, sizeof(connect));
    CHECK_EQ(mxcp_is_connected(), 0u);
    mxcp_init(NULL);
}
