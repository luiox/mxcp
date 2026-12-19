/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 会话管理测试：连接、状态、同步、标识信息、用户命令、断开、异步命令机制。
 */
#include "sim.h"
#include "test_util.h"

/* 当前锁着的资源 */
static uint8_t protected_now(void)
{
    return (uint8_t)(sim_resources() & (uint8_t)~MXCP_RES_CAL_PAG);
}

#if MXCP_ENABLE_CMD_PENDING
static mxcp_cmd_token_t job_token;

static uint8_t save_async(uint8_t request)
{
    CHECK_EQ(request, MXCP_SS_STORE_CAL_REQ);
    job_token = mxcp_cmd_token();
    return MXCP_PENDING;
}

static mxcp_cmd_token_t start_save(void)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    (void)sim_send();
    CHECK(job_token != 0u);
    CHECK(mxcp_cmd_token() == job_token);
    return job_token;
}

static void test_late_completion(void)
{
    uint8_t (*saved)(uint8_t) = sim_callbacks.on_request;
    mxcp_cmd_token_t first, second, third;
    sim_callbacks.on_request = save_async;
    sim_init(0u);
    sim_connect();
    first = start_save();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CHECK(mxcp_cmd_token() == 0u);
    second = start_save();
    CHECK_EQ(mxcp_advance_time(0u), MXCP_TIMEOUT_NONE);
    CHECK(second != first);
    sim_connect();
    sim_read_status(NULL, NULL);
    sim_tx_count = 0u;
    CHECK_EQ(mxcp_cmd_done_checked(first, MXCP_OK), 0u);
    CHECK_EQ(mxcp_cmd_done_checked(second, MXCP_PENDING), 0u);
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_cmd_done_checked(second, MXCP_ERR_GENERIC), 1u);
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    CHECK_EQ(mxcp_cmd_done_checked(second, MXCP_OK), 0u);
    CHECK_EQ(sim_tx_count, 1u);

    /* 重新初始化后的第一条命令也不能复用上一会话的编号。 */
    first = start_save();
    mxcp_disconnect();
    sim_init(0u);
    sim_connect();
    third = start_save();
    CHECK_EQ(mxcp_cmd_done_checked(first, MXCP_OK), 0u);
    CHECK_EQ(mxcp_cmd_done_checked(third, MXCP_OK), 1u);
    CHECK(mxcp_cmd_token() == 0u);
    /* 查状态和重复连接都不能延长等待期限；超时只结束原作业。 */
    first = start_save();
#if MXCP_CMD_TIMEOUT_MS > 0
    CHECK_EQ(mxcp_advance_time(MXCP_CMD_TIMEOUT_MS - 1u), MXCP_TIMEOUT_NONE);
    sim_connect();
    sim_read_status(NULL, NULL);
    sim_tx_count = 0u;
#if MXCP_CAN_CTO_QUEUE > 0
    sim_tx_busy = 1u;
#endif
    CHECK_EQ(mxcp_advance_time(1u), MXCP_TIMEOUT_COMMAND);
#if MXCP_CAN_CTO_QUEUE > 0
    CHECK_EQ(sim_tx_count, 0u);
    CHECK_EQ(mxcp_can_tx_pending(), 1u);
    mxcp_main_function();
#endif
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(mxcp_is_cmd_pending(), 0u);
    second = start_save();
    CHECK_EQ(mxcp_cmd_done_checked(first, MXCP_OK), 0u);
    CHECK_EQ(mxcp_cmd_done_checked(second, MXCP_OK), 1u);
    CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
    (void)start_save();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
#else
    CHECK_EQ(mxcp_advance_time(UINT32_MAX), MXCP_TIMEOUT_NONE);
    CHECK_EQ(mxcp_cmd_done_checked(first, MXCP_OK), 1u);
#endif
    sim_callbacks.on_request = saved;
}
#endif

void test_session(void)
{
    uint8_t name[14];
    uint8_t n;
    uint8_t optional = 0u;
    uint8_t max_bs = 0u;
    uint8_t status;
    uint8_t protection;
    uint8_t i;

#if MXCP_ENABLE_CMD_PENDING
    test_late_completion();
#else
    CHECK(mxcp_cmd_token() == 0u);
    CHECK_EQ(mxcp_cmd_done_checked(1u, MXCP_OK), 0u);
#endif
    (void)memcpy(name, "mxcp sim slave", 14u);

    /* 断开时忽略普通命令。 */
    sim_init(0u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    EXPECT_SILENT();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_LEVEL_1);
    CMD_U8(MXCP_CMD_GET_VERSION);
    EXPECT_SILENT();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_SILENT();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_SILENT();
    /* CONNECT 的 MODE 只有 0 和 1 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CONNECT);
    CMD_U8(0x02u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CHECK_EQ(mxcp_is_connected(), 0u);

    /* CONNECT 必须带 MODE。 */
    {
        static const uint8_t only_connect[] = {MXCP_CMD_CONNECT};
        sim_tx_count = 0u;
        mxcp_can_rx(SIM_MASTER_ID, only_connect, (uint8_t)sizeof(only_connect), 0u);
        EXPECT_ASYNC_ERR(MXCP_ERR_CMD_SYNTAX);
    }
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CONNECT);
    CMD_U8(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(sim_resources());
    EXP_U8((uint8_t)(MXCP_CMB_OPTIONAL | (MXCP_WIRE_BIG_ENDIAN ? MXCP_CMB_BYTE_ORDER_MOTOROLA : 0u)));
    EXP_U8((uint8_t)sim_max_cto());
    EXP_U16(sim_max_dto());
    EXP_U8(MXCP_VERSION_MAJOR);
    EXP_U8(1u);
    EXPECT_REPLY();
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_CONNECT);
    CHECK_EQ(mxcp_is_connected(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    CHECK_EQ(mxcp_is_connected(), 0u);

    /* CONNECT 回复的每个字段 */
    sim_connect();
    sim_connect();

    /* GET_VERSION */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_LEVEL_1);
    CMD_U8(MXCP_CMD_GET_VERSION);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(MXCP_VERSION_MAJOR);
    EXP_U8(MXCP_VERSION_MINOR);
    EXP_U8(1u);
    EXP_U8(0u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_LEVEL_1);
    CMD_U8(0x55u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);

    /* GET_STATUS：刚连上，没有待处理状态，资源都锁着 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(protected_now());
    EXP_U8(0u);
    EXP_U16(0u);
    EXPECT_REPLY();
    sim_read_status(&status, &protection);
    CHECK_EQ(status, 0u);
    CHECK_EQ(protection, protected_now());

    /* GET_COMM_MODE_INFO */
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    optional = MXCP_CMO_MASTER_BLOCK_MODE;
    max_bs = MXCP_BLOCK_MAX_BS;
#endif
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_COMM_MODE_INFO);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXP_U8(optional);
    EXP_U8(0u);
    EXP_U8(max_bs);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8((uint8_t)((MXCP_VERSION_MAJOR << 4) | MXCP_VERSION_MINOR));
    EXPECT_REPLY();

    /* GET_ID：放得进一条命令包就连文本一起回，放不下就放到传输地址让上位机取 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_ID);
    CMD_U8(MXCP_ID_ASCII_TEXT);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    if ((8u + 14u) <= sim_max_cto()) {
        EXP_U8(1u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U32(14u);
        EXP_BYTES(name, 14u);
        EXPECT_REPLY();
    } else {
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U8(0u);
        EXP_U32(14u);
        EXPECT_REPLY();
        n = (uint8_t)(sim_max_cto() - 1u);
        for (i = 0u; i < 14u; i = (uint8_t)(i + n)) {
            uint8_t left = (uint8_t)(14u - i);
            if (left > n) {
                left = n;
            }
            CMD_BEGIN();
            CMD_U8(MXCP_CMD_UPLOAD);
            CMD_U8(left);
            EXP_BEGIN();
            EXP_U8(MXCP_PID_RES);
            EXP_BYTES(&name[i], left);
            EXPECT_REPLY();
        }
        /* 传输地址里的内容读完了再读：ERR_ACCESS_DENIED */
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_UPLOAD);
        CMD_U8(1u);
        EXPECT_ERR(MXCP_ERR_ACCESS_DENIED);
        /* 传输地址指向协议栈内部的只读数据时不能写 */
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_ID);
        CMD_U8(MXCP_ID_ASCII_TEXT);
        (void)sim_send();
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_DOWNLOAD);
        CMD_U8(1u);
        CMD_U8(0u);
        EXPECT_ERR(MXCP_ERR_WRITE_PROTECTED);
    }
    /* 标识类型不存在 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_ID);
    CMD_U8(MXCP_ID_URL);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* 不认识的命令 */
    CMD_BEGIN();
    CMD_U8(0x77u);
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);

    /* 已连接时 SYNCH 照样回 ERR_CMD_SYNCH，连接不断 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CHECK_EQ(mxcp_is_connected(), 1u);

    /* USER 命令：应用回子命令码加原样数据。总线上帧补齐到 8 字节，所以数据带着补齐字节 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_USER);
    CMD_U8(0x12u);
    CMD_U8(1u);
    CMD_U8(2u);
    CMD_U8(3u);
#if MXCP_ENABLE_USER_CMD
    sim_user_count = 0u;
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0x12u);
    EXP_U8(1u);
    EXP_U8(2u);
    EXP_U8(3u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXP_U8(0u);
    EXPECT_REPLY();
    CHECK_EQ(sim_user_count, 1u);
    /* 只有命令码，没有子命令码。模拟总线总会把命令补齐到 8 字节，所以这里直接送一帧 */
    sim_tx_count = 0u;
    {
        static const uint8_t only_cmd[1] = {MXCP_CMD_USER};
        mxcp_can_rx(SIM_MASTER_ID, only_cmd, 1u, 0u);
    }
    EXP_BEGIN();
    EXP_U8(MXCP_PID_ERR);
    EXP_U8(MXCP_ERR_CMD_SYNTAX);
    EXPECT_ASYNC_REPLY();
#else
    EXPECT_ERR(MXCP_ERR_CMD_UNKNOWN);
#endif

    /* SET_REQUEST：请求保存标定，应用同步做完 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    EXPECT_OK();
    CHECK_EQ(sim_requests, (uint32_t)MXCP_SS_STORE_CAL_REQ);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
    /* 带了不认识的位 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(0x40u);
    EXPECT_ERR(MXCP_ERR_CMD_SYNTAX);

#if MXCP_ENABLE_CMD_PENDING
    /* 应用回 MXCP_PENDING：先收 EV_CMD_PENDING，期间其他命令回忙，做完才收到回复 */
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_CMD_PENDING);
    EXPECT_REPLY();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, (uint8_t)MXCP_SS_STORE_CAL_REQ);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_COMM_MODE_INFO);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_LEVEL_1);
    CMD_U8(MXCP_CMD_GET_VERSION);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_ERR(MXCP_ERR_CMD_BUSY);
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXPECT_ASYNC_REPLY();
    CHECK_EQ(mxcp_is_cmd_pending(), 0u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
    /* 做完时报错：回错误包，状态位清掉 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    (void)sim_send();
    sim_tx_count = 0u;
    mxcp_cmd_done(0x31u);
    EXPECT_ASYNC_ERR(MXCP_ERR_GENERIC);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
    /* 没有等待中的命令时调用没有反应 */
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    CHECK_EQ(sim_tx_count, 0u);
    /* SYNCH 放弃等待中的命令 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    EXPECT_ERR(MXCP_ERR_CMD_SYNCH);
    CHECK_EQ(mxcp_is_cmd_pending(), 0u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
    /* 重复 CONNECT 不覆盖异步命令的应答。 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CONNECT);
    CMD_U8(0x00u);
    (void)sim_send();
    CHECK_EQ(mxcp_is_cmd_pending(), 1u);
    CHECK_EQ(mxcp_is_connected(), 1u);
    sim_tx_count = 0u;
    mxcp_cmd_done(0u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXPECT_ASYNC_REPLY();
    CHECK_EQ(mxcp_is_cmd_pending(), 0u);
#else
    /* 关闭异步功能时，回调误报 PENDING 也不能卡住会话。 */
    sim_pending_mode = 1u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_REQUEST);
    CMD_U8(MXCP_SS_STORE_CAL_REQ);
    EXPECT_ERR(MXCP_ERR_GENERIC);
    CHECK_EQ(mxcp_is_cmd_pending(), 0u);
    sim_read_status(&status, NULL);
    CHECK_EQ(status, 0u);
#endif
    sim_pending_mode = 0u;

    /* 应用主动发事件 */
    sim_tx_count = 0u;
    mxcp_send_event(MXCP_EV_USER, name, 3u);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_USER);
    EXP_BYTES(name, 3u);
    EXPECT_ASYNC_REPLY();

    /* DISCONNECT */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_DISCONNECT);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    EXPECT_SILENT();

    /* 应用主动终止会话：发 EV_SESSION_TERMINATED */
    sim_connect();
    sim_tx_count = 0u;
    mxcp_disconnect();
    EXP_BEGIN();
    EXP_U8(MXCP_PID_EV);
    EXP_U8(MXCP_EV_SESSION_TERMINATED);
    EXPECT_ASYNC_REPLY();
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_DISCONNECT);
    /* 没连接时调用没有反应 */
    sim_tx_count = 0u;
    mxcp_disconnect();
    CHECK_EQ(sim_tx_count, 0u);

#if MXCP_ENABLE_DAQ
    /* 重复 CONNECT 保留解锁状态，新会话重新上锁。 */
    sim_connect();
    sim_unlock(MXCP_RES_DAQ);
    sim_read_status(NULL, &protection);
    CHECK_EQ(protection, (uint8_t)(protected_now() & (uint8_t)~MXCP_RES_DAQ));
    sim_connect();
    sim_read_status(NULL, &protection);
    CHECK_EQ(protection, (uint8_t)(protected_now() & (uint8_t)~MXCP_RES_DAQ));
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    EXPECT_OK();
    sim_connect();
    sim_read_status(NULL, &protection);
    CHECK_EQ(protection, protected_now());
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_DISCONNECT);
    (void)sim_send();
#endif
}
