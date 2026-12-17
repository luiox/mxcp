/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 种子和密钥测试：分段取种子、分段给密钥、密钥错误、各种顺序错误。
 */
#include "sim.h"
#include "test_util.h"

static uint8_t chunk; /* 一包里能放多少字节种子或密钥 */

static void make_seed(uint8_t *seed)
{
    uint8_t i;
    for (i = 0u; i < SIM_SEED_LEN; i++) {
        seed[i] = (uint8_t)(0x10u + i);
    }
}

/* 取一个资源的完整种子 */
static void get_seed(uint8_t resource)
{
    uint8_t seed[SIM_SEED_LEN];
    uint8_t pos;
    make_seed(seed);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(resource);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(SIM_SEED_LEN);
    EXP_BYTES(seed, chunk);
    EXPECT_REPLY();
    for (pos = chunk; pos < SIM_SEED_LEN; pos = (uint8_t)(pos + chunk)) {
        uint8_t n = (uint8_t)(SIM_SEED_LEN - pos);
        if (n > chunk) {
            n = chunk;
        }
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEED);
        CMD_U8(0x01u);
        EXP_BEGIN();
        EXP_U8(MXCP_PID_RES);
        EXP_U8(n);
        EXP_BYTES(&seed[pos], n);
        EXPECT_REPLY();
    }
}

/* 给一包密钥，length 是整段密钥的总长度 */
static void send_key(uint8_t length, const uint8_t *key, uint8_t n)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_UNLOCK);
    CMD_U8(length);
    CMD_BYTES(key, n);
}

/* 密钥还没收全时，每包都回当前的保护状态 */
static void expect_unlock(uint8_t protection)
{
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(protection);
    EXPECT_REPLY();
}

/* 密钥是种子每个字节异或 0xA5 */
static void make_key(uint8_t *key)
{
    uint8_t i;
    make_seed(key);
    for (i = 0u; i < SIM_SEED_LEN; i++) {
        key[i] = (uint8_t)(key[i] ^ 0xA5u);
    }
}

void test_seed(void)
{
    uint8_t status;
    uint8_t protection;
    uint8_t locked = 0u;

    sim_init(0u);
    chunk = (uint8_t)(sim_max_cto() - 2u);
    sim_connect();
    sim_read_status(&status, &protection);
    locked = protection;

#if MXCP_ENABLE_DAQ
    uint8_t key[SIM_SEED_LEN];

    /* 取 DAQ 的种子，分三段 */
    get_seed(MXCP_RES_DAQ);
    /* 种子发完再要：ERR_SEQUENCE */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x01u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);

    /* 不需要保护的资源回长度 0 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(MXCP_RES_CAL_PAG);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXPECT_REPLY();
    /* 资源不合法 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(0x03u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(0x00u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);

    /* 取了种子但密钥不对：断开并回 ERR_ACCESS_LOCKED，通知应用连接断开 */
    get_seed(MXCP_RES_DAQ);
    make_key(key);
    key[SIM_SEED_LEN - 1u] ^= 0xFFu;
    send_key(SIM_SEED_LEN, &key[0], chunk);
    expect_unlock(locked);
    send_key(SIM_SEED_LEN, &key[chunk], chunk);
    (void)sim_send();
    send_key(SIM_SEED_LEN, &key[2u * chunk], (uint8_t)(SIM_SEED_LEN - (2u * chunk)));
    EXPECT_ERR(MXCP_ERR_ACCESS_LOCKED);
    CHECK_EQ(mxcp_is_connected(), 0u);
    CHECK_EQ(sim_notify_last, MXCP_NOTIFY_DISCONNECT);

    /* 密钥正确：每一包都回保护状态，最后一包之后资源解锁 */
    sim_connect();
    get_seed(MXCP_RES_DAQ);
    make_key(key);
    send_key(SIM_SEED_LEN, &key[0], chunk);
    expect_unlock(locked);
    send_key(SIM_SEED_LEN, &key[chunk], chunk);
    expect_unlock(locked);
    send_key(SIM_SEED_LEN, &key[2u * chunk], (uint8_t)(SIM_SEED_LEN - (2u * chunk)));
    expect_unlock((uint8_t)(locked & (uint8_t)~MXCP_RES_DAQ));
    sim_read_status(&status, &protection);
    CHECK_EQ(protection, (uint8_t)(locked & (uint8_t)~MXCP_RES_DAQ));
    /* 已经解锁的资源再取种子回长度 0 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(MXCP_RES_DAQ);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXPECT_REPLY();
    /* 之后不给密钥直接再取另一个资源的种子 */
    get_seed(MXCP_RES_PGM);
    /* 密钥收满之后再多给一包：ERR_SEQUENCE */
    send_key(SIM_SEED_LEN, key, chunk);
    expect_unlock((uint8_t)(locked & (uint8_t)~MXCP_RES_DAQ));
    send_key(SIM_SEED_LEN, &key[chunk], chunk);
    expect_unlock((uint8_t)(locked & (uint8_t)~MXCP_RES_DAQ));
    send_key(SIM_SEED_LEN, &key[2u * chunk], (uint8_t)(SIM_SEED_LEN - (2u * chunk)));
    expect_unlock((uint8_t)(locked & (uint8_t)~(MXCP_RES_DAQ | MXCP_RES_PGM)));
    send_key(SIM_SEED_LEN, &key[0], 1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);

    /* 没取种子直接给密钥：ERR_SEQUENCE */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    (void)sim_send();
    send_key(SIM_SEED_LEN, key, chunk);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
#if MXCP_ENABLE_STIM
    /* PGM 已经解锁，后面的顺序错误用还锁着的 STIM。密钥总长度为 0：ERR_SEQUENCE */
    get_seed(MXCP_RES_STIM);
    send_key(0u, key, 1u);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    /* 取种子和给密钥之间被 SYNCH 打断 */
    get_seed(MXCP_RES_STIM);
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SYNCH);
    (void)sim_send();
    send_key(SIM_SEED_LEN, key, chunk);
    EXPECT_ERR(MXCP_ERR_SEQUENCE);
    /* 已解锁的资源再取种子回长度 0 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(MXCP_RES_PGM);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXPECT_REPLY();
#endif
#else
    /* 没有需要保护的资源时，所有资源都回长度 0 */
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(MXCP_RES_CAL_PAG);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(0u);
    EXPECT_REPLY();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00u);
    CMD_U8(0x05u);
    EXPECT_ERR(MXCP_ERR_OUT_OF_RANGE);
#endif
}
