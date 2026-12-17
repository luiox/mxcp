/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_pgm.c
 *
 * 刷写（PGM）。流程：
 *   PROGRAM_START 进入刷写状态
 *   SET_MTA 设地址，PROGRAM_CLEAR 擦除
 *   PROGRAM 或 PROGRAM_MAX 写数据，传输地址跟着往后走
 *   PROGRAM_PREPARE 让应用把缓冲的数据真正写下去
 *   PROGRAM_RESET 退出刷写状态，会话随之结束
 * 具体的擦除和写入由应用的回调做，协议栈只管状态和报文。
 */
#include "mxcp_priv.h"

#if MXCP_ENABLE_PGM

/* 应用有没有提供刷写回调 */
static uint8_t pgm_available(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    return (uint8_t)(((cb != NULL) && (cb->pgm_start != NULL)) ? 1u : 0u);
}

/* 调用应用的刷写结束回调并发通知 */
static void pgm_notify_end(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    if ((cb != NULL) && (cb->pgm_reset != NULL)) {
        (void)cb->pgm_reset();
    }
    mxcp_notify(MXCP_NOTIFY_PGM_END);
}

/* 会话结束时调用：刷写还在进行就通知应用 */
void mxcp_pgm_reset(void)
{
    mxcp.pgm_pending = 0u;
    if (mxcp.pgm_active == 0u) {
        return;
    }
    mxcp.pgm_active = 0u;
    pgm_notify_end();
}

void mxcp_pgm_finish(uint8_t err)
{
    if (mxcp.pgm_pending != 0u) {
        mxcp.pgm_pending = 0u;
        if (err == MXCP_OK) {
            mxcp.pgm_active = 1u;
            mxcp_notify(MXCP_NOTIFY_PGM_START);
        }
    }
}

/*
 * PROGRAM_START: [D2]
 * 回复 [FF][保留][COMM_MODE_PGM][MAX_CTO_PGM][MAX_BS_PGM][MIN_ST_PGM][QUEUE_SIZE_PGM]
 */
static int cmd_program_start(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (pgm_available() == 0u) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    if (mxcp.pgm_active != 0u) {
        return MXCP_ERR_PGM_ACTIVE;
    }
    /* 回复内容先准备好，回调返回 MXCP_PENDING 时等应用做完再发 */
    mxcp_resp_u8(0u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    mxcp_resp_u8(MXCP_PGM_COMM_MASTER_BLOCK_MODE);
    mxcp_resp_u8((uint8_t)mxcp.cfg->transport->max_cto);
    mxcp_resp_u8(255u); /* MAX_BS_PGM */
    mxcp_resp_u8(0u);   /* MIN_ST_PGM */
    mxcp_resp_u8(0u);   /* QUEUE_SIZE_PGM */
#else
    mxcp_resp_u8(0u);
    mxcp_resp_u8((uint8_t)mxcp.cfg->transport->max_cto);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
#endif
    err = cb->pgm_start();
    if ((err != MXCP_OK) && (err != MXCP_PENDING)) {
        return (int)err;
    }
    if (err == MXCP_PENDING) {
        mxcp.pgm_pending = 1u; /* 应用报成功后才进入刷写状态 */
        return (int)MXCP_PENDING;
    }
    mxcp.pgm_active = 1u;
    mxcp_notify(MXCP_NOTIFY_PGM_START);
    return MXCP_PROC_OK;
}

/* PROGRAM_CLEAR: [D1][MODE][保留 2][长度 4]。MODE 0 从传输地址擦 length 字节，1 擦传输地址所在的扇区 */
static int cmd_program_clear(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    uint32_t size;
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp.pgm_active == 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (cto[1] > MXCP_PGM_CLEAR_FUNCTIONAL) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    if (mxcp.mta.is_ptr != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    size = mxcp_get_u32(&cto[4]);
    if ((cto[1] == MXCP_PGM_CLEAR_ABSOLUTE) && (size == 0u)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (cb->pgm_clear == NULL) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    /* 功能模式下长度填 0，由应用按地址找出要擦的扇区 */
    err = cb->pgm_clear(mxcp.mta.addr, (cto[1] == MXCP_PGM_CLEAR_ABSOLUTE) ? size : 0u);
    return (err == MXCP_OK) ? MXCP_PROC_OK : ((err == MXCP_PENDING) ? (int)MXCP_PENDING : (int)err);
}

/*
 * PROGRAM / PROGRAM_NEXT: [D0 / CA][N][数据]
 * 主机块模式的规则和 DOWNLOAD 一样：第一条的 N 是整块总字节数，后面用 PROGRAM_NEXT 接着发。
 */
static int cmd_program(const uint8_t *cto, uint16_t len, uint8_t is_next)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    const uint16_t max_data = (uint16_t)(mxcp.cfg->transport->max_cto - 2u);
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    uint8_t n;
    uint16_t got;
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp.pgm_active == 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    if ((cb == NULL) || (cb->pgm_program == NULL)) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp.mta.is_ptr != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
#if !MXCP_ENABLE_MASTER_BLOCK_MODE
    MXCP_UNUSED(is_next); /* 不开块模式时 PROGRAM_NEXT 在入口就被拒了，到不了这里 */
#endif
    n = cto[1];
    got = (uint16_t)(len - 2u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    if (is_next != 0u) {
        if (mxcp.block_active == 0u) {
            return MXCP_ERR_SEQUENCE;
        }
        got = mxcp_block_take(n, got);
        if (got == 0u) {
            mxcp.block_active = 0u; /* 这一包没有数据，块作废 */
            return MXCP_ERR_CMD_SYNTAX;
        }
    } else if (n > max_data) {
        /* 新的块，N 是整块总字节数 */
        if (got > n) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        mxcp_block_start(n, 0u);
    } else
#endif
    {
        /* 总线上帧可能被补齐过，数据长度以 N 为准 */
        if ((got < n) || (n > max_data)) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        got = n;
    }
    if (got != 0u) {
        err = cb->pgm_program(mxcp.mta.addr, &cto[2], got);
        if ((err != MXCP_OK) && (err != MXCP_PENDING)) {
            mxcp_block_cancel();
            return (int)err;
        }
        /* 传输地址跟着数据往后走，包括应用稍后才做完的情况 */
        mxcp_mta_skip(got);
    }
    if (err == MXCP_PENDING) {
        mxcp_block_cancel();
        return (int)MXCP_PENDING;
    }
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    if (mxcp.block_active != 0u) {
        return (mxcp_block_progress(got) != 0u) ? MXCP_PROC_OK : MXCP_PROC_NO_REPLY;
    }
#endif
    return MXCP_PROC_OK;
}

/* PROGRAM_MAX: [C9][数据]，固定 max_cto - 1 字节 */
static int cmd_program_max(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint16_t n = (uint16_t)(mxcp.cfg->transport->max_cto - 1u);
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp.pgm_active == 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    if ((cb == NULL) || (cb->pgm_program == NULL)) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if (len < (uint16_t)(1u + n)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp.mta.is_ptr != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    err = cb->pgm_program(mxcp.mta.addr, &cto[1], n);
    if (err != MXCP_OK) {
        return (err == MXCP_PENDING) ? (int)MXCP_PENDING : (int)err;
    }
    mxcp_mta_skip(n);
    return MXCP_PROC_OK;
}

/*
 * PROGRAM_RESET: [CF]
 * 回复发出去之后会话就结束，上位机要重新 CONNECT。应用可以在 pgm_reset 回调里复位 ECU。
 */
static int cmd_program_reset(void)
{
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp.pgm_active == 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    mxcp.pgm_active = 0u;
    /* 回复先发出去，后面应用可能会复位 */
    mxcp_resp_send();
    pgm_notify_end();
    mxcp_disconnect();
    return MXCP_PROC_NO_REPLY;
}

/* GET_PGM_PROCESSOR_INFO: [CE]，回复 [FF][属性][最多扇区数] */
static int cmd_get_pgm_processor_info(void)
{
    uint8_t prop = 0u;
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    if (pgm_available() == 0u) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if ((cb != NULL) && (cb->pgm_clear != NULL)) {
        prop |= MXCP_PGM_PROP_ABSOLUTE;
        if (mxcp.cfg->sector_count != 0u) {
            prop |= MXCP_PGM_PROP_FUNCTIONAL;
        }
    }
    mxcp_resp_u8(prop);
    mxcp_resp_u8(mxcp.cfg->sector_count);
    return MXCP_PROC_OK;
}

/*
 * GET_SECTOR_INFO: [CD][MODE][扇区号]
 * MODE 0 回扇区起始地址，MODE 1 回扇区长度。回复 [FF][擦除序列号][编程序列号][编程方法][信息 4 字节]
 */
static int cmd_get_sector_info(const uint8_t *cto, uint16_t len)
{
    const mxcp_sector_cfg_t *sector;
    if (pgm_available() == 0u) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    if (len < 3u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (cto[1] > 1u) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    if ((cto[2] >= mxcp.cfg->sector_count) || (mxcp.cfg->sectors == NULL)) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    sector = &mxcp.cfg->sectors[cto[2]];
    mxcp_resp_u8(1u); /* CLEAR_SEQUENCE_NUMBER，只有一种擦除方法 */
    mxcp_resp_u8(1u); /* PGM_SEQUENCE_NUMBER */
    mxcp_resp_u8(1u); /* PGM_METHOD */
    mxcp_resp_u32((cto[1] == 0u) ? sector->addr.addr : sector->length);
    return MXCP_PROC_OK;
}

/* PROGRAM_PREPARE: [CC][保留][长度 2] */
static int cmd_program_prepare(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_PGM);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp.pgm_active == 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    if ((cb != NULL) && (cb->pgm_prepare != NULL)) {
        err = cb->pgm_prepare();
        if (err != MXCP_OK) {
            return (err == MXCP_PENDING) ? (int)MXCP_PENDING : (int)err;
        }
    }
    return MXCP_PROC_OK;
}

int mxcp_pgm_cmd(const uint8_t *cto, uint16_t len)
{
    if (len < 1u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    switch (cto[0]) {
    case MXCP_CMD_PROGRAM_START:
        return cmd_program_start();
    case MXCP_CMD_PROGRAM_CLEAR:
        return cmd_program_clear(cto, len);
    case MXCP_CMD_PROGRAM:
        return cmd_program(cto, len, 0u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    case MXCP_CMD_PROGRAM_NEXT:
        return cmd_program(cto, len, 1u);
#endif
    case MXCP_CMD_PROGRAM_MAX:
        return cmd_program_max(cto, len);
    case MXCP_CMD_PROGRAM_RESET:
        return cmd_program_reset();
    case MXCP_CMD_GET_PGM_PROCESSOR_INFO:
        return cmd_get_pgm_processor_info();
    case MXCP_CMD_GET_SECTOR_INFO:
        return cmd_get_sector_info(cto, len);
    case MXCP_CMD_PROGRAM_PREPARE:
        return cmd_program_prepare();
    default:
        return MXCP_ERR_CMD_UNKNOWN;
    }
}

#else
void mxcp_pgm_reset(void)
{
}

void mxcp_pgm_finish(uint8_t err)
{
    MXCP_UNUSED(err);
}

int mxcp_pgm_cmd(const uint8_t *cto, uint16_t len)
{
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    return MXCP_ERR_CMD_UNKNOWN;
}
#endif /* MXCP_ENABLE_PGM */
