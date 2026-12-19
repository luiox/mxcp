/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_pag.c
 *
 * 标定页管理（PAG）。一个标定段有若干页，每页有自己的起始地址。
 *
 * 协议栈记着每个段当前给 XCP 用的页号。ECU 自己用哪一页、怎么切换，由应用的回调决定。
 * 应用可以在自己的存储器访问回调里调用 mxcp_pag_translate() 做软件换页：
 * 地址落在段的第 0 页范围里时，换成当前给 XCP 用的页上的对应地址。
 */
#include "mxcp_priv.h"

#if MXCP_ENABLE_PAG

static const mxcp_segment_cfg_t *find_segment(uint8_t segment)
{
    if ((segment < mxcp.cfg->segment_count) && (mxcp.cfg->segments != NULL)) {
        return &mxcp.cfg->segments[segment];
    }
    return NULL;
}

/* 段号或页号不合法时返回对应错误码 */
static uint8_t check_page(uint8_t segment, uint8_t page)
{
    const mxcp_segment_cfg_t *s = find_segment(segment);
    if (s == NULL) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    if (page >= s->page_count) {
        return MXCP_ERR_PAGE_NOT_VALID;
    }
    return MXCP_OK;
}

void mxcp_pag_reset(void)
{
    (void)memset(mxcp.xcp_page, 0, sizeof(mxcp.xcp_page));
    (void)memset(mxcp.seg_mode, 0, sizeof(mxcp.seg_mode));
    mxcp.pag_pending = 0u;
}

void mxcp_pag_finish(uint8_t err)
{
    if ((err == MXCP_OK) && (mxcp.pag_pending != 0u)) {
        if (mxcp.pag_pending == 1u) {
            mxcp.xcp_page[mxcp.pag_seg] = mxcp.pag_value;
        } else {
            mxcp.seg_mode[mxcp.pag_seg] = mxcp.pag_value;
        }
    }
    mxcp.pag_pending = 0u;
}

void mxcp_pag_translate(mxcp_addr_t addr, mxcp_addr_t *out)
{
    uint8_t i;
    if (out == NULL) {
        return;
    }
    *out = addr;
    if ((mxcp.cfg == NULL) || (mxcp.cfg->segments == NULL)) {
        return;
    }
    for (i = 0u; i < mxcp.cfg->segment_count; i++) {
        const mxcp_segment_cfg_t *s = &mxcp.cfg->segments[i];
        uint32_t base;
        uint32_t offset;
        uint8_t page;
        if ((s->page_addr == NULL) || (s->page_count == 0u) || (s->length == 0u)) {
            continue;
        }
        base = s->page_addr[0].addr;
        if ((addr.addr < base) || ((addr.addr - base) >= s->length)) {
            continue;
        }
        page = mxcp.xcp_page[i];
        if ((page == 0u) || (page >= s->page_count)) {
            return;
        }
        offset = addr.addr - base;
        out->addr = s->page_addr[page].addr + offset;
        return;
    }
}

/* SET_CAL_PAGE: [EB][MODE][段号][页号] */
static int cmd_set_cal_page(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    uint8_t mode;
    uint8_t have_cb;
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    mode = cto[1];
    if ((mode == 0u) || ((mode & (uint8_t)~(MXCP_CAL_ECU | MXCP_CAL_XCP)) != 0u)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    err = check_page(cto[2], cto[3]);
    if (err != MXCP_OK) {
        return (int)err;
    }
    have_cb = (uint8_t)(((cb != NULL) && (cb->set_cal_page != NULL)) ? 1u : 0u);
    if (((mode & MXCP_CAL_ECU) != 0u) && (have_cb == 0u)) {
        return MXCP_ERR_MODE_NOT_VALID; /* ECU 页怎么切只有应用知道 */
    }
    if (have_cb != 0u) {
        err = cb->set_cal_page(cto[2], cto[3], mode);
        if ((err != MXCP_OK) && (err != MXCP_PENDING)) {
            return (int)err;
        }
    }
    if ((mode & MXCP_CAL_XCP) != 0u) {
        if (err == MXCP_PENDING) {
            /* 应用稍后才做完，先记下来，成功了再生效 */
            mxcp.pag_pending = 1u;
            mxcp.pag_seg = cto[2];
            mxcp.pag_value = cto[3];
        } else {
            mxcp.xcp_page[cto[2]] = cto[3];
        }
    }
    return (err == MXCP_PENDING) ? (int)MXCP_PENDING : MXCP_PROC_OK;
}

/*
 * GET_CAL_PAGE: [EA][MODE][段号]，回复 [FF][保留 2][页号]。
 * 查 XCP 用的页时协议栈自己答，查 ECU 用的页时问应用
 */
static int cmd_get_cal_page(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    const mxcp_segment_cfg_t *s;
    uint8_t mode;
    uint8_t page;
    if (len < 3u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    mode = cto[1];
    if ((mode != MXCP_CAL_ECU) && (mode != MXCP_CAL_XCP) && (mode != MXCP_CAL_ALL)) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    s = find_segment(cto[2]);
    if (s == NULL) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    if (mode == MXCP_CAL_XCP) {
        page = mxcp.xcp_page[cto[2]];
    } else {
        /* ECU 用哪一页只有应用知道 */
        if ((cb == NULL) || (cb->get_cal_page == NULL)) {
            return MXCP_ERR_MODE_NOT_VALID;
        }
        page = cb->get_cal_page(cto[2], mode);
        if (page >= s->page_count) {
            return MXCP_ERR_PAGE_NOT_VALID;
        }
    }
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(page);
    return MXCP_PROC_OK;
}

/* GET_PAG_PROCESSOR_INFO: [E9]，回复 [FF][最多段数][属性] */
static int cmd_get_pag_processor_info(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t prop = 0u;
    if ((cb != NULL) && (cb->set_segment_mode != NULL)) {
        prop |= MXCP_PAG_FREEZE_SUPPORTED;
    }
    mxcp_resp_u8(mxcp.cfg->segment_count);
    mxcp_resp_u8(prop);
    return MXCP_PROC_OK;
}

/*
 * GET_SEGMENT_INFO: [E8][MODE][段号][映射下标][映射类型]
 * MODE 0: 查页数和映射信息，MAPPING_INFO 是 1 字节的段号
 * MODE 1: 同上，另外给出地址扩展，MAPPING_INFO 是 4 字节
 * MODE 2: 给出段的起始地址
 * MODE 3: 给出段的长度
 * 四种模式下段名都放到传输地址。
 */
static int cmd_get_segment_info(const uint8_t *cto, uint16_t len)
{
    const mxcp_segment_cfg_t *s;
    const char *name;
    uint32_t name_len = 0u;
    uint8_t mode;
    if (len < 5u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    mode = cto[1];
    if (mode > 3u) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    if ((mode != 0u) && (mxcp.cfg->transport->max_cto < 12u)) {
        return MXCP_ERR_OUT_OF_RANGE; /* 这三种模式的回复有 12 字节，经典 CAN 一帧装不下 */
    }
    s = find_segment(cto[2]);
    if (s == NULL) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    mxcp_resp_u8((uint8_t)s->page_count);
    mxcp_resp_u8((mode == 1u) ? s->address_extension : 0u);
    mxcp_resp_u8(1u); /* MAX_MAPPING，每个段只有一个映射 */
    mxcp_resp_u8(0u); /* COMPRESSION_METHOD */
    mxcp_resp_u8(0u); /* ENCRYPTION_METHOD */
    if (mode <= 1u) {
        mxcp_resp_u8(0u);
        if (mode == 0u) {
            mxcp_resp_u8((cto[3] == 0u) ? cto[2] : 0u);
        } else {
            mxcp_resp_u32(0u);
        }
    } else {
        mxcp_resp_u8(0u);
        mxcp_resp_u8(0u);
        mxcp_resp_u32((mode == 2u) ? ((s->page_addr != NULL) ? s->page_addr[0].addr : 0u) : s->length);
    }

    name = s->name;
    if (name != NULL) {
        while (name[name_len] != '\0') {
            name_len++;
        }
    }
    mxcp_mta_set_ptr((const uint8_t *)name, name_len);
    return MXCP_PROC_OK;
}

/* GET_PAGE_INFO: [E7][保留][段号][页号]，回复 [FF][页属性][初始段号][初始页号] */
static int cmd_get_page_info(const uint8_t *cto, uint16_t len)
{
    const mxcp_segment_cfg_t *s;
    uint8_t err;
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    err = check_page(cto[2], cto[3]);
    if (err != MXCP_OK) {
        return (int)err;
    }
    s = find_segment(cto[2]);
    mxcp_resp_u8(s->page_properties);
    mxcp_resp_u8(cto[2]);
    mxcp_resp_u8(0u);
    return MXCP_PROC_OK;
}

/* SET_SEGMENT_MODE: [E6][MODE][段号] */
static int cmd_set_segment_mode(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 3u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (cto[1] > MXCP_SEGMENT_FREEZE) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    if (find_segment(cto[2]) == NULL) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    if ((cb == NULL) || (cb->set_segment_mode == NULL)) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    err = cb->set_segment_mode(cto[2], cto[1]);
    if ((err != MXCP_OK) && (err != MXCP_PENDING)) {
        return (int)err;
    }
    if (err == MXCP_PENDING) {
        mxcp.pag_pending = 2u;
        mxcp.pag_seg = cto[2];
        mxcp.pag_value = cto[1];
    } else {
        mxcp.seg_mode[cto[2]] = cto[1];
    }
    return (err == MXCP_PENDING) ? (int)MXCP_PENDING : MXCP_PROC_OK;
}

/* GET_SEGMENT_MODE: [E5][保留][段号]，回复 [FF][保留][MODE] */
static int cmd_get_segment_mode(const uint8_t *cto, uint16_t len)
{
    if (len < 3u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (find_segment(cto[2]) == NULL) {
        return MXCP_ERR_SEGMENT_NOT_VALID;
    }
    mxcp_resp_u8(0u);
    mxcp_resp_u8(mxcp.seg_mode[cto[2]]);
    return MXCP_PROC_OK;
}

/* COPY_CAL_PAGE: [E4][源段号][源页号][目标段号][目标页号] */
static int cmd_copy_cal_page(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint8_t err = mxcp_check_resource(MXCP_RES_CAL_PAG);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 5u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    err = check_page(cto[1], cto[2]);
    if (err != MXCP_OK) {
        return (int)err;
    }
    err = check_page(cto[3], cto[4]);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if ((cb == NULL) || (cb->copy_cal_page == NULL)) {
        return MXCP_ERR_CMD_UNKNOWN;
    }
    err = cb->copy_cal_page(cto[1], cto[2], cto[3], cto[4]);
    return (err == MXCP_OK) ? MXCP_PROC_OK : ((err == MXCP_PENDING) ? (int)MXCP_PENDING : (int)err);
}

int mxcp_pag_cmd(const uint8_t *cto, uint16_t len)
{
    switch (cto[0]) {
    case MXCP_CMD_SET_CAL_PAGE:
        return cmd_set_cal_page(cto, len);
    case MXCP_CMD_GET_CAL_PAGE:
        return cmd_get_cal_page(cto, len);
    case MXCP_CMD_GET_PAG_PROCESSOR_INFO:
        return cmd_get_pag_processor_info();
    case MXCP_CMD_GET_SEGMENT_INFO:
        return cmd_get_segment_info(cto, len);
    case MXCP_CMD_GET_PAGE_INFO:
        return cmd_get_page_info(cto, len);
    case MXCP_CMD_SET_SEGMENT_MODE:
        return cmd_set_segment_mode(cto, len);
    case MXCP_CMD_GET_SEGMENT_MODE:
        return cmd_get_segment_mode(cto, len);
    case MXCP_CMD_COPY_CAL_PAGE:
        return cmd_copy_cal_page(cto, len);
    default:
        return MXCP_ERR_CMD_UNKNOWN;
    }
}

#else
void mxcp_pag_reset(void)
{
}

void mxcp_pag_finish(uint8_t err)
{
    MXCP_UNUSED(err);
}

void mxcp_pag_translate(mxcp_addr_t addr, mxcp_addr_t *out)
{
    if (out != NULL) {
        *out = addr;
    }
}

int mxcp_pag_cmd(const uint8_t *cto, uint16_t len)
{
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    return MXCP_ERR_CMD_UNKNOWN;
}
#endif /* MXCP_ENABLE_PAG */
