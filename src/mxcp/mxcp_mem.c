/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_mem.c
 *
 * 存储器访问命令：SET_MTA、UPLOAD、SHORT_UPLOAD、DOWNLOAD 系列、MODIFY_BITS、BUILD_CHECKSUM。
 * 地址粒度固定为字节。
 */
#include "mxcp_priv.h"

#if (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_11) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_12) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_14) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_22) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_24) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_ADD_44) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_CRC_16) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_CRC_16_CITT) && (MXCP_CHECKSUM_TYPE != MXCP_CKSUM_CRC_32)
#error "MXCP_CHECKSUM_TYPE must be one of the MXCP_CKSUM_xxx values"
#endif

/* BUILD_CHECKSUM 每次读多少字节 */
#define CKSUM_CHUNK 64u

/* 没有注册回调时，直接按地址访问 */
static uint8_t direct_read(mxcp_addr_t addr, uint8_t *dst, uint32_t len)
{
#if MXCP_DIRECT_MEMORY_ACCESS
    if (addr.ext != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memcpy(dst, (const void *)(uintptr_t)addr.addr, (size_t)len);
    return MXCP_OK;
#else
    MXCP_UNUSED(addr);
    MXCP_UNUSED(dst);
    MXCP_UNUSED(len);
    return MXCP_ERR_ACCESS_DENIED;
#endif
}

static uint8_t direct_write(mxcp_addr_t addr, const uint8_t *src, uint32_t len)
{
#if MXCP_DIRECT_MEMORY_ACCESS
    if (addr.ext != 0u) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memcpy((void *)(uintptr_t)addr.addr, src, (size_t)len);
    return MXCP_OK;
#else
    MXCP_UNUSED(addr);
    MXCP_UNUSED(src);
    MXCP_UNUSED(len);
    return MXCP_ERR_ACCESS_DENIED;
#endif
}

uint8_t mxcp_mem_read(mxcp_addr_t addr, uint8_t *dst, uint32_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    if ((cb != NULL) && (cb->read_mem != NULL)) {
        return cb->read_mem(addr, dst, len);
    }
    return direct_read(addr, dst, len);
}

uint8_t mxcp_mem_write(mxcp_addr_t addr, const uint8_t *src, uint32_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    if ((cb != NULL) && (cb->write_mem != NULL)) {
        return cb->write_mem(addr, src, len);
    }
    return direct_write(addr, src, len);
}

/* ---------------- 传输地址 ---------------- */

void mxcp_mta_set(mxcp_addr_t addr)
{
    mxcp.mta.is_ptr = 0u;
    mxcp.mta.addr = addr;
}

void mxcp_mta_set_ptr(const uint8_t *ptr, uint32_t len)
{
    mxcp.mta.is_ptr = 1u;
    mxcp.mta.ptr = ptr;
    mxcp.mta.ptr_len = len;
}

void mxcp_mta_skip(uint32_t len)
{
    if (mxcp.mta.is_ptr != 0u) {
        if (len >= mxcp.mta.ptr_len) {
            mxcp.mta.ptr_len = 0u;
        } else {
            mxcp.mta.ptr = &mxcp.mta.ptr[len];
            mxcp.mta.ptr_len -= len;
        }
    } else {
        mxcp.mta.addr.addr += len;
    }
}

uint8_t mxcp_mta_read(uint8_t *dst, uint32_t len)
{
    uint8_t r;
    if (len == 0u) {
        return MXCP_OK;
    }
    if (mxcp.mta.is_ptr != 0u) {
        if (len > mxcp.mta.ptr_len) {
            return MXCP_ERR_ACCESS_DENIED;
        }
        (void)memcpy(dst, mxcp.mta.ptr, (size_t)len);
        mxcp_mta_skip(len);
        return MXCP_OK;
    }
    r = mxcp_mem_read(mxcp.mta.addr, dst, len);
    if (r == MXCP_OK) {
        mxcp_mta_skip(len);
    }
    return r;
}

uint8_t mxcp_mta_write(const uint8_t *src, uint32_t len)
{
    uint8_t r;
    if (len == 0u) {
        return MXCP_OK;
    }
    if (mxcp.mta.is_ptr != 0u) {
        return MXCP_ERR_WRITE_PROTECTED;
    }
    r = mxcp_mem_write(mxcp.mta.addr, src, len);
    if (r == MXCP_OK) {
        mxcp_mta_skip(len);
    }
    return r;
}

void mxcp_mem_reset(void)
{
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    mxcp.block_next = 0u;
    mxcp.block_remaining = 0u;
#endif
    (void)memset(&mxcp.mta, 0, sizeof(mxcp.mta));
}

/* ---------------- 主机块模式 ---------------- */

/* N 为首包的总长度或续包的长度上限。只把有效数据交给应用，不写入帧尾填充。 */
uint8_t mxcp_chunk_size(const uint8_t *cto, uint16_t len, uint16_t *size)
{
    uint16_t available;
    uint8_t n;
    if (len < 2u) {
#if MXCP_ENABLE_MASTER_BLOCK_MODE
        mxcp.block_next = 0u;
#endif
        return MXCP_ERR_CMD_SYNTAX;
    }
    n = cto[1];
    available = (uint16_t)(len - 2u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    if ((cto[0] == MXCP_CMD_DOWNLOAD_NEXT) || (cto[0] == MXCP_CMD_PROGRAM_NEXT)) {
        if (mxcp.block_next != cto[0]) {
            return MXCP_ERR_SEQUENCE;
        }
        if ((n != 0u) && (n < available)) {
            available = n;
        }
        if (available > mxcp.block_remaining) {
            available = mxcp.block_remaining;
        }
        if (available == 0u) {
            mxcp.block_next = 0u;
            return MXCP_ERR_CMD_SYNTAX;
        }
        *size = available;
        return MXCP_OK;
    }
    if (n > (mxcp.cfg->transport->max_cto - 2u)) {
        if (available == 0u) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        mxcp.block_next = (cto[0] == MXCP_CMD_DOWNLOAD) ? MXCP_CMD_DOWNLOAD_NEXT : MXCP_CMD_PROGRAM_NEXT;
        mxcp.block_remaining = n;
        *size = available;
        return MXCP_OK;
    }
#endif
    if (available < n) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    *size = n;
    return MXCP_OK;
}

int mxcp_chunk_result(uint8_t err, uint16_t size)
{
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    if (mxcp.block_next != 0u) {
        if ((err == MXCP_OK) && (size < mxcp.block_remaining)) {
            mxcp.block_remaining = (uint8_t)(mxcp.block_remaining - size);
#if MXCP_BLOCK_TIMER
            mxcp.remaining_ms = MXCP_BLOCK_TIMEOUT_MS;
#endif
            return MXCP_PROC_NO_REPLY;
        }
        mxcp.block_next = 0u;
    }
#else
    MXCP_UNUSED(size);
#endif
    return (int)err;
}

/* ---------------- 命令 ---------------- */

/* SET_MTA: [F6][保留][保留][地址扩展][地址 4 字节] */
static int cmd_set_mta(const uint8_t *cto, uint16_t len)
{
    mxcp_addr_t a;
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    a.ext = cto[3];
    a.addr = mxcp_get_u32(&cto[4]);
    mxcp_mta_set(a);
    return MXCP_PROC_OK;
}

/* UPLOAD 和 SHORT_UPLOAD 的回复都是 CTO，不占用 DAQ 的 DTO 配额。 */
static uint8_t upload_fits(uint16_t n)
{
    return (uint8_t)((n <= MXCP_MAX_UPLOAD) && (n <= mxcp_resp_room()));
}

/* UPLOAD: [F5][元素个数]，数据从传输地址读出 */
static int cmd_upload(const uint8_t *cto, uint16_t len)
{
    uint8_t n;
    uint8_t r;
    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    n = cto[1];
    if (upload_fits(n) == 0u) {
        return MXCP_ERR_OUT_OF_RANGE; /* 回复一帧装不下 */
    }
    r = mxcp_mta_read(&mxcp.resp[mxcp.resp_len], n);
    if (r != MXCP_OK) {
        return (int)r;
    }
    mxcp.resp_len = (uint16_t)(mxcp.resp_len + n);
    return MXCP_PROC_OK;
}

/* SHORT_UPLOAD: [F4][元素个数][保留][地址扩展][地址 4 字节] */
static int cmd_short_upload(const uint8_t *cto, uint16_t len)
{
    mxcp_addr_t a;
    uint8_t n;
    uint8_t r;
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    n = cto[1];
    if (upload_fits(n) == 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    a.ext = cto[3];
    a.addr = mxcp_get_u32(&cto[4]);
    r = mxcp_mem_read(a, &mxcp.resp[mxcp.resp_len], n);
    if (r != MXCP_OK) {
        return (int)r;
    }
    /* 读完把传输地址指到这块数据后面 */
    a.addr += n;
    mxcp_mta_set(a);
    mxcp.resp_len = (uint16_t)(mxcp.resp_len + n);
    return MXCP_PROC_OK;
}

/* DOWNLOAD / DOWNLOAD_NEXT: [F0 / EF][N][数据] */
static int cmd_download(const uint8_t *cto, uint16_t len)
{
    uint16_t size;
    uint8_t err = mxcp_chunk_size(cto, len, &size);
    if (err != MXCP_OK) {
        return (int)err;
    }
    err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err == MXCP_OK) {
        err = mxcp_mta_write(&cto[2], size);
    }
    return mxcp_chunk_result(err, size);
}

/* DOWNLOAD_MAX: [EE][数据]，固定 max_cto - 1 字节 */
static int cmd_download_max(const uint8_t *cto, uint16_t len)
{
    uint16_t n = (uint16_t)(mxcp.cfg->transport->max_cto - 1u);
    uint8_t r;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < (uint16_t)(1u + n)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    r = mxcp_mta_write(&cto[1], n);
    return (r != MXCP_OK) ? (int)r : MXCP_PROC_OK;
}

/* SHORT_DOWNLOAD: [ED][N][保留][地址扩展][地址 4 字节][数据] */
static int cmd_short_download(const uint8_t *cto, uint16_t len)
{
    mxcp_addr_t a;
    uint8_t n;
    uint8_t r;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    n = cto[1];
    if ((n > (uint16_t)(mxcp.cfg->transport->max_cto - 8u)) || ((uint16_t)(len - 8u) < n)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    a.ext = cto[3];
    a.addr = mxcp_get_u32(&cto[4]);
    r = mxcp_mem_write(a, &cto[8], n);
    if (r != MXCP_OK) {
        return (int)r;
    }
    a.addr += n;
    mxcp_mta_set(a);
    return MXCP_PROC_OK;
}

/*
 * MODIFY_BITS: [EC][移位][与掩码 2 字节][异或掩码 2 字节]
 * 新值 = (原值 & (与掩码 << 移位)) ^ (异或掩码 << 移位)，按 4 字节处理。
 * 与掩码为 1 的位保留原值，为 0 的位清零；异或掩码为 1 的位翻转。
 */
static int cmd_modify_bits(const uint8_t *cto, uint16_t len)
{
    uint8_t buf[4];
    uint8_t sh;
    uint16_t ma;
    uint16_t mx;
    uint32_t a;
    uint32_t mask;
    uint8_t r;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 6u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    sh = cto[1];
    if (sh > 16u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    if (mxcp.mta.is_ptr != 0u) {
        return MXCP_ERR_WRITE_PROTECTED;
    }
    ma = mxcp_get_u16(&cto[2]);
    mx = mxcp_get_u16(&cto[4]);
    r = mxcp_mem_read(mxcp.mta.addr, buf, 4u);
    if (r != MXCP_OK) {
        return (int)r;
    }
    a = mxcp_get_u32(buf);
    mask = (uint32_t)ma << sh;
    a = (a & mask) ^ ((uint32_t)mx << sh);
    mxcp_put_u32(buf, a);
    r = mxcp_mem_write(mxcp.mta.addr, buf, 4u);
    return (r != MXCP_OK) ? (int)r : MXCP_PROC_OK;
}

/*
 * BUILD_CHECKSUM: [F3][保留 3 字节][块长度 4 字节]
 * 回复: [FF][算法][保留 2 字节][校验结果 4 字节]。算完传输地址不变。
 */
static int cmd_build_checksum(const uint8_t *cto, uint16_t len)
{
#if MXCP_ENABLE_CHECKSUM
    uint8_t buf[CKSUM_CHUNK];
    uint32_t remaining;
    uint32_t n;
    uint8_t r;
    mxcp_mta_t saved;
    mxcp_cksum_t c;

    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    remaining = mxcp_get_u32(&cto[4]);
    saved = mxcp.mta;
    mxcp_cksum_init(&c, MXCP_CHECKSUM_TYPE);
    while (remaining != 0u) {
        n = (remaining > CKSUM_CHUNK) ? CKSUM_CHUNK : remaining;
        r = mxcp_mta_read(buf, n);
        if (r != MXCP_OK) {
            mxcp.mta = saved;
            return (int)r;
        }
        mxcp_cksum_update(&c, buf, n);
        remaining -= n;
    }
    mxcp.mta = saved;
    mxcp_resp_u8(MXCP_CHECKSUM_TYPE);
    mxcp_resp_u16(0u);
    mxcp_resp_u32(mxcp_cksum_value(&c));
    return MXCP_PROC_OK;
#else
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    return MXCP_ERR_CMD_UNKNOWN;
#endif
}

int mxcp_mem_cmd(const uint8_t *cto, uint16_t len)
{
    switch (cto[0]) {
    case MXCP_CMD_SET_MTA:
        return cmd_set_mta(cto, len);
    case MXCP_CMD_UPLOAD:
        return cmd_upload(cto, len);
    case MXCP_CMD_SHORT_UPLOAD:
        return cmd_short_upload(cto, len);
    case MXCP_CMD_DOWNLOAD:
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    case MXCP_CMD_DOWNLOAD_NEXT:
#endif
        return cmd_download(cto, len);
    case MXCP_CMD_DOWNLOAD_MAX:
        return cmd_download_max(cto, len);
    case MXCP_CMD_SHORT_DOWNLOAD:
        return cmd_short_download(cto, len);
    case MXCP_CMD_MODIFY_BITS:
        return cmd_modify_bits(cto, len);
    case MXCP_CMD_BUILD_CHECKSUM:
        return cmd_build_checksum(cto, len);
    default:
        return MXCP_ERR_CMD_UNKNOWN;
    }
}
