/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * 测试用的模拟环境，说明见 sim.h。
 */
#include "sim.h"
#include "test_util.h"

uint8_t sim_ram[SIM_RAM_SIZE];
uint8_t sim_flash[SIM_FLASH_SIZE];
sim_frame_t sim_tx[64];
uint8_t sim_extended;
uint8_t sim_tx_count;
uint8_t sim_tx_busy;
uint8_t sim_irq_enabled;
uint32_t sim_time;
uint8_t sim_pending_mode;
uint8_t sim_notify_last;
uint8_t sim_notify_count;
uint32_t sim_requests;
uint8_t sim_ecu_page;
uint8_t sim_set_page_count;
uint8_t sim_copy_count;
uint8_t sim_copy_src_seg;
uint8_t sim_copy_src_page;
uint8_t sim_copy_dst_seg;
uint8_t sim_copy_dst_page;
uint8_t sim_seg_mode;
uint8_t sim_user_count;
uint8_t sim_pgm_start_count;
uint8_t sim_pgm_reset_count;
uint8_t sim_clear_count;
mxcp_addr_t sim_clear_addr;
uint32_t sim_clear_len;
uint8_t sim_program_count;
uint32_t sim_program_bytes;
uint8_t sim_prepare_count;

uint8_t sim_cto[64];
uint16_t sim_cto_len;
uint8_t sim_exp[64];
uint16_t sim_exp_len;

static uint8_t sim_is_fd;
static mxcp_can_cfg_t can_cfg;

static const mxcp_event_cfg_t sim_events[] = {
    {1u, MXCP_TIME_UNIT_1MS, 1u, 4u, "1ms"},
    {10u, MXCP_TIME_UNIT_1MS, 0u, 2u, "10ms"},
};

static const mxcp_id_cfg_t sim_ids[] = {
    {MXCP_ID_ASCII_TEXT, "mxcp sim slave"},
    {MXCP_ID_FILE_TO_UPLOAD, "sim"},
};

static const mxcp_addr_t sim_seg0_pages[] = {
    {SIM_SEG0_PAGE0, 0u},
    {SIM_SEG0_PAGE1, 0u},
};

static const mxcp_addr_t sim_seg1_pages[] = {
    {SIM_SEG1_PAGE0, 0u},
};

/* 每个标定段的第 0 页在 sim_ram 里的下标 */
#define SIM_SEG0_PAGE0_INDEX 0u
#define SIM_SEG0_PAGE1_INDEX SIM_SEG_LEN
#define SIM_SEG1_PAGE0_INDEX (2u * SIM_SEG_LEN)

static const mxcp_segment_cfg_t sim_segments[] = {
    {"cal", 2u, 0u, (uint8_t)(MXCP_PAGE_ECU_WITH | MXCP_PAGE_XCP_READ_WITH | MXCP_PAGE_XCP_WRITE_WITHOUT), sim_seg0_pages, SIM_SEG_LEN},
    {"rob", 1u, 0u, (uint8_t)(MXCP_PAGE_ECU_WITH | MXCP_PAGE_XCP_READ_WITH | MXCP_PAGE_XCP_WRITE_WITH), sim_seg1_pages, SIM_SEG_LEN},
};

static const mxcp_sector_cfg_t sim_sectors[] = {
    {{SIM_FLASH_BASE, 0u}, 512u, "flash0"},
    {{SIM_FLASH_BASE + 512u, 0u}, 512u, "flash1"},
};

/* ---------------- 应用回调 ---------------- */

/*
 * 地址落在哪块存储器里：1 = RAM，2 = Flash，0 = 都不在。
 * 先过一遍软件换页，和真实应用里的用法一样。
 */
static int mem_region(mxcp_addr_t addr, uint32_t len, uint8_t **out)
{
    mxcp_addr_t a;
    uint32_t offset;
    mxcp_pag_translate(addr, &a);
    if (a.ext != 0u) {
        return 0;
    }
    if (a.addr >= SIM_RAM_BASE) {
        offset = a.addr - SIM_RAM_BASE;
        if (offset < SIM_RAM_SIZE) {
            if (len > (SIM_RAM_SIZE - offset)) {
                return 0; /* 超出 RAM 末尾 */
            }
            *out = &sim_ram[offset];
            return 1;
        }
        /* 比 RAM 高的地址接着看是不是 Flash */
    }
    if (a.addr >= SIM_FLASH_BASE) {
        offset = a.addr - SIM_FLASH_BASE;
        if ((offset < SIM_FLASH_SIZE) && (len <= (SIM_FLASH_SIZE - offset))) {
            *out = &sim_flash[offset];
            return 2;
        }
    }
    return 0;
}

static uint8_t cb_read_mem(mxcp_addr_t addr, uint8_t *dst, uint32_t len)
{
    uint8_t *p;
    if (mem_region(addr, len, &p) == 0) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memcpy(dst, p, (size_t)len);
    return MXCP_OK;
}

static uint8_t cb_write_mem(mxcp_addr_t addr, const uint8_t *src, uint32_t len)
{
    uint8_t *p;
    /* 只有 RAM 能直接写 */
    if (mem_region(addr, len, &p) != 1) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    (void)memcpy(p, src, (size_t)len);
    return MXCP_OK;
}

static uint32_t cb_timestamp(void)
{
    return sim_time;
}

static void cb_notify(uint8_t code)
{
    sim_notify_last = code;
    sim_notify_count++;
}

static uint8_t cb_request(uint8_t request)
{
    sim_requests |= request;
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static void make_seed(uint8_t *seed)
{
    uint8_t i;
    for (i = 0u; i < SIM_SEED_LEN; i++) {
        seed[i] = (uint8_t)(0x10u + i);
    }
}

static uint8_t cb_get_seed(uint8_t resource, uint8_t *seed, uint8_t *len)
{
    MXCP_UNUSED(resource);
    make_seed(seed);
    *len = SIM_SEED_LEN;
    return MXCP_OK;
}

/* 密钥是种子每个字节异或 0xA5 */
static uint8_t cb_unlock(uint8_t resource, const uint8_t *key, uint8_t len)
{
    uint8_t seed[SIM_SEED_LEN];
    uint8_t i;
    MXCP_UNUSED(resource);
    make_seed(seed);
    if (len != SIM_SEED_LEN) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    for (i = 0u; i < SIM_SEED_LEN; i++) {
        if (key[i] != (uint8_t)(seed[i] ^ 0xA5u)) {
            return MXCP_ERR_ACCESS_DENIED;
        }
    }
    return MXCP_OK;
}

/* 用户命令：回子命令码，再把数据原样带回去 */
static uint8_t cb_user_cmd(uint8_t sub_cmd, const uint8_t *data, uint16_t len, uint8_t *resp, uint16_t *resp_len, uint16_t max_len)
{
    uint16_t n = len;
    sim_user_count++;
    if (n > (uint16_t)(max_len - 1u)) {
        n = (uint16_t)(max_len - 1u);
    }
    resp[0] = sub_cmd;
    (void)memcpy(&resp[1], data, n);
    *resp_len = (uint16_t)(1u + n);
    return MXCP_OK;
}

static uint8_t cb_set_cal_page(uint8_t segment, uint8_t page, uint8_t mode)
{
    MXCP_UNUSED(segment);
    sim_set_page_count++;
    if ((mode & MXCP_CAL_ECU) != 0u) {
        sim_ecu_page = page;
    }
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

/* 模拟应用只记了一个 ECU 页，所有段都回它 */
static uint8_t cb_get_cal_page(uint8_t segment, uint8_t mode)
{
    MXCP_UNUSED(segment);
    MXCP_UNUSED(mode);
    return sim_ecu_page;
}

static uint32_t page_index(uint8_t segment, uint8_t page)
{
    if (segment == 0u) {
        return (page == 0u) ? SIM_SEG0_PAGE0_INDEX : SIM_SEG0_PAGE1_INDEX;
    }
    return SIM_SEG1_PAGE0_INDEX;
}

static uint8_t cb_copy_cal_page(uint8_t src_segment, uint8_t src_page, uint8_t dst_segment, uint8_t dst_page)
{
    sim_copy_count++;
    sim_copy_src_seg = src_segment;
    sim_copy_src_page = src_page;
    sim_copy_dst_seg = dst_segment;
    sim_copy_dst_page = dst_page;
    (void)memcpy(&sim_ram[page_index(dst_segment, dst_page)], &sim_ram[page_index(src_segment, src_page)], SIM_SEG_LEN);
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_set_segment_mode(uint8_t segment, uint8_t mode)
{
    MXCP_UNUSED(segment);
    sim_seg_mode = mode;
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_pgm_start(void)
{
    sim_pgm_start_count++;
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_pgm_clear(mxcp_addr_t addr, uint32_t len)
{
    uint32_t start = 0u;
    sim_clear_count++;
    sim_clear_addr = addr;
    sim_clear_len = len;
    if (len == 0u) {
        /* 功能模式：按地址找出所在的扇区 */
        if (addr.addr < (SIM_FLASH_BASE + 512u)) {
            start = 0u;
            len = 512u;
        } else {
            start = 512u;
            len = 512u;
        }
    } else {
        if (addr.addr < SIM_FLASH_BASE) {
            return MXCP_ERR_ACCESS_DENIED;
        }
        start = addr.addr - SIM_FLASH_BASE;
        if ((start > SIM_FLASH_SIZE) || (len > (SIM_FLASH_SIZE - start))) {
            return MXCP_ERR_ACCESS_DENIED;
        }
    }
    (void)memset(&sim_flash[start], 0xFF, (size_t)len);
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_pgm_program(mxcp_addr_t addr, const uint8_t *data, uint32_t len)
{
    uint8_t *p;
    uint32_t i;
    if (mem_region(addr, len, &p) != 2) {
        return MXCP_ERR_ACCESS_DENIED;
    }
    /* 按 Flash 的性质，只能把 1 变成 0 */
    for (i = 0u; i < len; i++) {
        p[i] = (uint8_t)(p[i] & data[i]);
    }
    sim_program_count++;
    sim_program_bytes += len;
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_pgm_prepare(void)
{
    sim_prepare_count++;
    return (sim_pending_mode != 0u) ? (uint8_t)MXCP_PENDING : (uint8_t)MXCP_OK;
}

static uint8_t cb_pgm_reset(void)
{
    sim_pgm_reset_count++;
    return MXCP_OK;
}

/* 应用回调表。测试可以临时把某一项改成 NULL 再调 sim_config() */
mxcp_callbacks_t sim_callbacks = {
    cb_read_mem,
    cb_write_mem,
    cb_timestamp,
    cb_notify,
    cb_request,
    cb_get_seed,
    cb_unlock,
    cb_user_cmd,
    cb_set_cal_page,
    cb_get_cal_page,
    cb_copy_cal_page,
    cb_set_segment_mode,
    cb_pgm_start,
    cb_pgm_clear,
    cb_pgm_program,
    cb_pgm_prepare,
    cb_pgm_reset,
};

/* ---------------- 模拟 CAN 驱动 ---------------- */

static uint8_t sim_can_send(const mxcp_can_frame_t *frame)
{
    if (sim_tx_busy != 0u) {
        if (sim_tx_busy != 0xFFu) {
            sim_tx_busy--;
        }
        return 1u;
    }
    if ((sim_tx_count < 64u) && (frame->len <= 64u)) {
        sim_frame_t *t = &sim_tx[sim_tx_count];
        t->id = frame->id;
        t->len = frame->len;
        t->is_fd = frame->is_fd;
        t->is_extended = frame->is_extended;
        (void)memcpy(t->data, frame->data, frame->len);
        sim_tx_count++;
    }
    return 0u;
}

/* ---------------- 对外函数 ---------------- */

void sim_config(uint8_t is_fd, uint8_t pad_to_8, uint8_t daq_id_fixed, uint8_t protected_resources)
{
    (void)memset(&can_cfg, 0, sizeof(can_cfg));
    sim_is_fd = is_fd;
    can_cfg.xcp.callbacks = &sim_callbacks;
    can_cfg.xcp.events = sim_events;
    can_cfg.xcp.event_count = (uint16_t)(sizeof(sim_events) / sizeof(sim_events[0]));
    can_cfg.xcp.ids = sim_ids;
    can_cfg.xcp.id_count = (uint16_t)(sizeof(sim_ids) / sizeof(sim_ids[0]));
    can_cfg.xcp.segments = sim_segments;
    can_cfg.xcp.segment_count = (uint8_t)(sizeof(sim_segments) / sizeof(sim_segments[0]));
    can_cfg.xcp.sectors = sim_sectors;
    can_cfg.xcp.sector_count = (uint8_t)(sizeof(sim_sectors) / sizeof(sim_sectors[0]));
    can_cfg.xcp.protected_resources = protected_resources;
    can_cfg.master_id = SIM_MASTER_ID;
    can_cfg.slave_id = SIM_SLAVE_ID;
    can_cfg.is_fd = is_fd;
    can_cfg.is_extended = sim_extended;
    can_cfg.pad_to_8 = pad_to_8;
    can_cfg.pad_byte = 0xCCu;
    can_cfg.daq_id_fixed = daq_id_fixed;
    can_cfg.can_send = sim_can_send;
    can_cfg.broadcast_id = SIM_BROADCAST_ID;
    can_cfg.broadcast_enabled = 1u;
    mxcp_can_init(&can_cfg);
    sim_irq_enabled = 1u;
    sim_clear();
}

void sim_init(uint8_t is_fd)
{
    /* 默认：DAQ、STIM、PGM 需要种子密钥，标定页不需要 */
    sim_config(is_fd, 1u, 0u, (uint8_t)(sim_resources() & (uint8_t)~MXCP_RES_CAL_PAG));
}

void sim_clear(void)
{
    (void)memset(sim_ram, 0, sizeof(sim_ram));
    (void)memset(sim_flash, 0xFF, sizeof(sim_flash));
    (void)memset(sim_tx, 0, sizeof(sim_tx));
    sim_tx_count = 0u;
    sim_tx_busy = 0u;
    sim_time = 0u;
    sim_pending_mode = 0u;
    sim_notify_last = 0xFFu;
    sim_notify_count = 0u;
    sim_requests = 0u;
    sim_ecu_page = 0u;
    sim_set_page_count = 0u;
    sim_copy_count = 0u;
    sim_seg_mode = 0u;
    sim_user_count = 0u;
    sim_pgm_start_count = 0u;
    sim_pgm_reset_count = 0u;
    sim_clear_count = 0u;
    sim_program_count = 0u;
    sim_program_bytes = 0u;
    sim_prepare_count = 0u;
    (void)memset(&sim_clear_addr, 0, sizeof(sim_clear_addr));
    sim_clear_len = 0u;
}

uint8_t sim_resources(void)
{
    uint8_t res = MXCP_RES_CAL_PAG;
#if MXCP_ENABLE_DAQ
    res |= MXCP_RES_DAQ;
#if MXCP_ENABLE_STIM
    res |= MXCP_RES_STIM;
#endif
#endif
#if MXCP_ENABLE_PGM
    res |= MXCP_RES_PGM;
#endif
    return res;
}

uint16_t sim_max_cto(void)
{
    return (sim_is_fd != 0u) ? 64u : 8u;
}

uint16_t sim_max_dto(void)
{
#if MXCP_ENABLE_DAQ
    uint16_t max = sim_max_cto();
    return (max > MXCP_DAQ_FRAME_MAX) ? MXCP_DAQ_FRAME_MAX : max;
#else
    return 8u;
#endif
}

uint8_t sim_padding(void)
{
    return can_cfg.pad_to_8;
}

uint8_t sim_padded_len(uint8_t len)
{
    static const uint16_t lengths[] = {8u, 12u, 16u, 20u, 24u, 32u, 48u, 64u};
    uint8_t i;
    if ((sim_is_fd == 0u) && (len >= 8u)) {
        return len;
    }
    for (i = 0u; i < (uint8_t)(sizeof(lengths) / sizeof(lengths[0])); i++) {
        if (lengths[i] >= len) {
            return (uint8_t)lengths[i];
        }
    }
    return 64u;
}

sim_frame_t *sim_send(void)
{
    uint8_t buf[64];
    uint16_t len = sim_cto_len;
    uint8_t irq = sim_irq_enabled;
    if (sim_is_fd != 0u) {
        len = sim_padded_len((uint8_t)len);
    } else if (len < 8u) {
        len = 8u; /* 上位机发出的经典 CAN 帧都是 8 字节 */
    }
    (void)memset(buf, 0, sizeof(buf));
    (void)memcpy(buf, sim_cto, sim_cto_len);
    sim_tx_count = 0u;
    mxcp_can_rx(SIM_MASTER_ID, buf, (uint8_t)len, sim_is_fd);
    /* 协议栈进入过的临界区都退出来了，中断使能位要和进入前一样 */
    CHECK_EQ(sim_irq_enabled, irq);
    return (sim_tx_count != 0u) ? &sim_tx[0] : NULL;
}

int sim_check_frame(uint8_t index, uint32_t id)
{
    const sim_frame_t *f = &sim_tx[index];
    uint8_t i;
    uint8_t ok = 1u;
    if ((index >= sim_tx_count) || (f->id != id)) {
        ok = 0u;
    } else if (memcmp(f->data, sim_exp, sim_exp_len) != 0) {
        ok = 0u;
    } else if ((sim_padding() == 0u) && ((sim_is_fd == 0u) || (sim_exp_len <= 8u))) {
        ok = (f->len == sim_exp_len) ? 1u : 0u;
    } else {
        /* 后面只允许出现补齐字节 */
        if (f->len != sim_padded_len((uint8_t)sim_exp_len)) {
            ok = 0u;
        }
        for (i = (uint8_t)sim_exp_len; i < f->len; i++) {
            if (f->data[i] != 0xCCu) {
                ok = 0u;
            }
        }
    }
    if (ok == 0u) {
        /* 失败时把期望和实际都打出来 */
        printf("    frame %u: expected id 0x%lX len %u:", (unsigned)index, (unsigned long)id, (unsigned)sim_exp_len);
        for (i = 0u; i < sim_exp_len; i++) {
            printf(" %02X", sim_exp[i]);
        }
        if (index < sim_tx_count) {
            printf("\n               actual   id 0x%lX len %u:", (unsigned long)f->id, (unsigned)f->len);
            for (i = 0u; i < f->len; i++) {
                printf(" %02X", f->data[i]);
            }
        } else {
            printf("\n               actual   (no frame, %u frame(s) sent)", (unsigned)sim_tx_count);
        }
        printf("\n");
    }
    return ok;
}

int sim_check_reply(void)
{
    return sim_check_frame(0u, SIM_SLAVE_ID);
}

#if MXCP_ENABLE_DAQ
void sim_alloc_lists(uint16_t count, uint8_t odt_count, uint8_t entries)
{
    uint16_t i;
    uint8_t o;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_FREE_DAQ);
    EXPECT_OK();
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_ALLOC_DAQ);
    CMD_U8(0u);
    CMD_U16(count);
    EXPECT_OK();
    /* 协议规定先给所有列表分配 ODT，全部做完才开始分配元素 */
    for (i = 0u; i < count; i++) {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_ALLOC_ODT);
        CMD_U8(0u);
        CMD_U16(i);
        CMD_U8(odt_count);
        EXPECT_OK();
    }
    for (i = 0u; i < count; i++) {
        for (o = 0u; o < odt_count; o++) {
            CMD_BEGIN();
            CMD_U8(MXCP_CMD_ALLOC_ODT_ENTRY);
            CMD_U8(0u);
            CMD_U16(i);
            CMD_U8(o);
            CMD_U8(entries);
            EXPECT_OK();
        }
    }
}

void sim_set_daq_mode(uint16_t daq, uint8_t mode, uint16_t event, uint8_t prescaler)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_LIST_MODE);
    CMD_U8(mode);
    CMD_U16(daq);
    CMD_U16(event);
    CMD_U8(prescaler);
    CMD_U8(0u);
    EXPECT_OK();
}

void sim_set_daq_ptr(uint16_t daq, uint8_t odt, uint8_t idx)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_SET_DAQ_PTR);
    CMD_U8(0u);
    CMD_U16(daq);
    CMD_U8(odt);
    CMD_U8(idx);
    EXPECT_OK();
}

void sim_write_daq(uint8_t size, uint32_t addr)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_WRITE_DAQ);
    CMD_U8(0u);
    CMD_U8(size);
    CMD_U8(0u);
    CMD_U32(addr);
    EXPECT_OK();
}

void sim_daq_start(uint16_t daq, uint8_t first_pid)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_START);
    CMD_U16(daq);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(first_pid);
    EXPECT_REPLY();
}

void sim_daq_stop(uint16_t daq)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_START_STOP_DAQ_LIST);
    CMD_U8(MXCP_DAQ_STOP);
    CMD_U16(daq);
    EXPECT_OK();
}
#endif

void sim_connect(void)
{
    const uint8_t connected = mxcp_is_connected();
    const uint8_t notifications = sim_notify_count;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_CONNECT);
    CMD_U8(0x00);
    EXP_BEGIN();
    EXP_U8(MXCP_PID_RES);
    EXP_U8(sim_resources());
    EXP_U8((uint8_t)(MXCP_CMB_OPTIONAL | (MXCP_WIRE_BIG_ENDIAN ? MXCP_CMB_BYTE_ORDER_MOTOROLA : 0u)));
    EXP_U8((uint8_t)sim_max_cto());
    EXP_U16(sim_max_dto());
    EXP_U8(MXCP_VERSION_MAJOR);
    EXP_U8(1u);
    EXPECT_REPLY();
    if (connected == 0u) {
        CHECK_EQ(sim_notify_last, MXCP_NOTIFY_CONNECT);
    } else {
        CHECK_EQ(sim_notify_count, notifications);
    }
    CHECK_EQ(mxcp_is_connected(), 1u);
}

void sim_read_status(uint8_t *status, uint8_t *protection)
{
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_STATUS);
    (void)sim_send();
    /* 回复是 [FF][会话状态][保护状态][状态序号][配置 ID 2]，只检查帧本身，状态值交给调用者 */
    CHECK_EQ(sim_tx_count, 1u);
    CHECK_EQ(sim_tx[0].id, SIM_SLAVE_ID);
    CHECK_EQ(sim_tx[0].data[0], MXCP_PID_RES);
    CHECK_EQ(sim_tx[0].len, (sim_padding() != 0u) ? sim_padded_len(6u) : 6u);
    if (status != NULL) {
        *status = sim_tx[0].data[1];
    }
    if (protection != NULL) {
        *protection = sim_tx[0].data[2];
    }
}

void sim_unlock(uint8_t resource)
{
    uint8_t seed[SIM_SEED_LEN];
    uint8_t key[SIM_SEED_LEN];
    uint8_t chunk = (uint8_t)(sim_max_cto() - 2u);
    uint8_t pos;
    uint8_t n;
    uint8_t i;

    make_seed(seed);
    for (i = 0u; i < SIM_SEED_LEN; i++) {
        key[i] = (uint8_t)(seed[i] ^ 0xA5u);
    }

    pos = 0u;
    CMD_BEGIN();
    CMD_U8(MXCP_CMD_GET_SEED);
    CMD_U8(0x00);
    CMD_U8(resource);
    (void)sim_send();
    pos = chunk;
    while (pos < SIM_SEED_LEN) {
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_GET_SEED);
        CMD_U8(0x01);
        (void)sim_send();
        pos = (uint8_t)(pos + chunk);
    }

    pos = 0u;
    do {
        n = (uint8_t)(SIM_SEED_LEN - pos);
        if (n > chunk) {
            n = chunk;
        }
        CMD_BEGIN();
        CMD_U8(MXCP_CMD_UNLOCK);
        CMD_U8(SIM_SEED_LEN);
        CMD_BYTES(&key[pos], n);
        (void)sim_send();
        pos = (uint8_t)(pos + n);
    } while (pos < SIM_SEED_LEN);
}
