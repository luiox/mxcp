/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_daq.c
 *
 * 测量（DAQ）和激励（STIM）：动态配置命令、事件采样、发送队列、激励数据接收。
 *
 * 数据结构关系：
 *   测量列表挂在一个事件通道上，每次事件触发采样一遍。
 *   一个列表有若干 ODT，每个 ODT 是一次事件里装进一帧一起发送的一组元素。
 *   元素就是被测量的一个对象，记着地址、地址扩展和字节数。
 * 三者分别放在三个固定大小的池子里，ALLOC 系列命令按顺序从池子里分配。
 *
 * 测量帧的格式：[PID][时间戳][元素数据]。PID 是 ODT 的绝对编号，同一时刻运行中的 ODT
 * 编号不能重复。时间戳只在列表带时间戳标志时出现，放在第一个 ODT 的 PID 后面。
 *
 * 激励数据由上位机发来，帧格式和测量帧相同。开了暂存区时先暂存，等激励事件触发时才写进存储器。
 */
#include "mxcp_priv.h"

#if MXCP_ENABLE_DAQ

/* 还没分配到编号 */
#define PID_UNASSIGNED 0xFFu
/* 绝对编号的可用个数。252 到 255 是 PID 保留值，最高位留给丢帧指示 */
#if MXCP_DAQ_OVERLOAD_PID
#define PID_LIMIT 124u
#else
#define PID_LIMIT 252u
#endif

/* 激励数据是否先暂存 */
#if MXCP_ENABLE_STIM && (MXCP_STIM_QUEUE > 0)
#define STIM_STAGE 1
#else
#define STIM_STAGE 0
#endif

/* ---------------- 查找 ---------------- */

static mxcp_list_t *find_list(uint16_t daq)
{
    if (daq < mxcp.daq.list_count) {
        return &mxcp.daq.lists[daq];
    }
    return NULL;
}

static mxcp_odt_t *find_odt(const mxcp_list_t *l, uint8_t odt)
{
    if (odt < l->odt_count) {
        return &mxcp.daq.odts[l->first_odt + odt];
    }
    return NULL;
}

uint8_t mxcp_daq_is_running(void)
{
    return (mxcp.daq.running != 0u) ? 1u : 0u;
}

uint8_t mxcp_is_daq_running(void)
{
    return (mxcp.daq.running != 0u) ? 1u : 0u;
}

/* ODT 里所有元素的字节数之和 */
static uint16_t odt_size(const mxcp_odt_t *odt)
{
    uint16_t n = 0u;
    uint16_t i;
    for (i = 0u; i < odt->entry_count; i++) {
        n = (uint16_t)(n + mxcp.daq.entries[odt->first_entry + i].size);
    }
    return n;
}

/* 一帧里元素数据最多能占多少字节，已经扣掉 PID 和时间戳 */
static uint16_t max_odt_size(const mxcp_list_t *l, uint8_t odt_index)
{
    int32_t limit = (int32_t)mxcp.cfg->transport->max_dto;
    if (limit > (int32_t)MXCP_DAQ_FRAME_MAX) {
        limit = (int32_t)MXCP_DAQ_FRAME_MAX;
    }
    if ((l->flags & MXCP_DAQ_PID_OFF) == 0u) {
        limit -= 1;
    }
    if ((odt_index == 0u) && ((l->flags & MXCP_DAQ_TIMESTAMP) != 0u)) {
        limit -= MXCP_DAQ_TIMESTAMP_SIZE;
    }
    return (limit > 0) ? (uint16_t)limit : 0u;
}

/* ---------------- 绝对 ODT 编号分配 ---------------- */

static uint8_t pid_taken(uint16_t pid)
{
    return (uint8_t)((mxcp.daq.pid_used[pid >> 3] >> (pid & 7u)) & 1u);
}

static void pid_set(uint16_t pid, uint8_t taken)
{
    uint8_t mask = (uint8_t)(1u << (pid & 7u));
    if (taken != 0u) {
        mxcp.daq.pid_used[pid >> 3] |= mask;
    } else {
        mxcp.daq.pid_used[pid >> 3] = (uint8_t)(mxcp.daq.pid_used[pid >> 3] & (uint8_t)~mask);
    }
}

/* 找 count 个连续空闲的编号，找到就占用并返回首编号，找不到返回 PID_UNASSIGNED */
static uint8_t pid_alloc(uint8_t count)
{
    uint16_t start;
    uint16_t i;
    for (start = 0u; (start + count) <= PID_LIMIT; start++) {
        uint8_t free_ = 1u;
        for (i = 0u; i < count; i++) {
            if (pid_taken(start + i) != 0u) {
                free_ = 0u;
                break;
            }
        }
        if (free_ != 0u) {
            for (i = 0u; i < count; i++) {
                pid_set(start + i, 1u);
            }
            return (uint8_t)start;
        }
    }
    return PID_UNASSIGNED;
}

/* 列表用了编号就还回去 */
static void release_pid(mxcp_list_t *l)
{
    uint8_t i;
    if (l->first_pid != PID_UNASSIGNED) {
        for (i = 0u; i < l->odt_count; i++) {
            pid_set((uint16_t)l->first_pid + i, 0u);
        }
        l->first_pid = PID_UNASSIGNED;
    }
}

/* ---------------- 激励暂存区 ---------------- */

#if STIM_STAGE
/* 给 ODT 找一块暂存区。ODT 已经有暂存区时沿用，新数据覆盖旧数据。没有空闲的返回 0 */
static uint8_t stim_slot_alloc(mxcp_odt_t *odt)
{
    uint8_t s;
    if (odt->stim != 0u) {
        return odt->stim;
    }
    for (s = 0u; s < MXCP_STIM_QUEUE; s++) {
        if (mxcp.daq.stim_used[s] == 0u) {
            mxcp.daq.stim_used[s] = 1u;
            odt->stim = (uint8_t)(s + 1u);
            return odt->stim;
        }
    }
    return 0u;
}
#endif

static void stim_slot_free(mxcp_odt_t *odt)
{
#if STIM_STAGE
    if (odt->stim != 0u) {
        mxcp.daq.stim_used[odt->stim - 1u] = 0u;
        odt->stim = 0u;
    }
#else
    MXCP_UNUSED(odt);
#endif
}

#if STIM_STAGE
/* 把 ODT 暂存的激励数据按元素写进存储器。buf 是调用者给的至少 MXCP_DAQ_FRAME_MAX 字节的缓冲区 */
static void stim_commit(mxcp_odt_t *odt, uint8_t *buf)
{
    mxcp_critical_t saved;
    uint8_t s;
    uint16_t staged;
    uint16_t pos = 0u;
    uint16_t k;
    if (odt->stim == 0u) {
        return;
    }
    s = (uint8_t)(odt->stim - 1u);
    MXCP_CRITICAL_ENTER(saved);
    staged = mxcp.daq.stim_len[s];
    (void)memcpy(buf, mxcp.daq.stim_buf[s], staged);
    stim_slot_free(odt);
    MXCP_CRITICAL_LEAVE(saved);
    for (k = 0u; k < odt->entry_count; k++) {
        const mxcp_entry_t *e = &mxcp.daq.entries[odt->first_entry + k];
        if ((e->size != 0u) && ((uint16_t)(pos + e->size) <= staged)) {
            mxcp_addr_t a;
            a.addr = e->addr;
            a.ext = e->ext;
            (void)mxcp_mem_write(a, &buf[pos], e->size);
        }
        pos = (uint16_t)(pos + e->size);
    }
}
#endif

/* ---------------- 启停 ---------------- */

/* 重新数一遍正在运行的列表数 */
static void count_running(void)
{
    uint16_t i;
    uint8_t n = 0u;
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        if ((mxcp.daq.lists[i].flags & MXCP_DAQ_RUNNING) != 0u) {
            n++;
        }
    }
    mxcp.daq.running = n;
}

/* 启动前检查配置能不能用，有问题返回错误码 */
static uint8_t check_list(const mxcp_list_t *l)
{
    uint8_t i;
    uint8_t any = 0u;
    if (l->odt_count == 0u) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    if ((l->flags & MXCP_DAQ_DIRECTION_STIM) != 0u) {
#if MXCP_ENABLE_STIM
        if ((l->flags & MXCP_DAQ_PID_OFF) != 0u) {
            return MXCP_ERR_DAQ_CONFIG; /* 激励帧没有 PID 就认不出是哪个 ODT */
        }
#else
        return MXCP_ERR_MODE_NOT_VALID;
#endif
    }
    if (l->event_channel >= mxcp.cfg->event_count) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    for (i = 0u; i < l->odt_count; i++) {
        uint16_t size = odt_size(&mxcp.daq.odts[l->first_odt + i]);
        if (size != 0u) {
            any = 1u;
        }
        if (size > max_odt_size(l, i)) {
            return MXCP_ERR_DAQ_CONFIG;
        }
    }
    if (any == 0u) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    return MXCP_OK;
}

/*
 * 登记一个列表待启动：检查配置，需要编号的分配编号。真正置运行标志在回复发出之后，
 * 由 mxcp_daq_start_deferred() 做。返回错误时列表没有变化。
 */
static uint8_t list_arm(mxcp_list_t *l)
{
    uint8_t err = check_list(l);
    uint8_t pid;
    if (err != MXCP_OK) {
        return err;
    }
    if (((l->flags & MXCP_DAQ_PID_OFF) == 0u) && (l->first_pid == PID_UNASSIGNED)) {
        pid = pid_alloc(l->odt_count);
        if (pid == PID_UNASSIGNED) {
            return MXCP_ERR_MEMORY_OVERFLOW;
        }
        l->first_pid = pid;
    }
    return MXCP_OK;
}

void mxcp_daq_start_deferred(void)
{
    mxcp_critical_t saved;
    uint16_t i;
    if (mxcp.daq.start_mask == 0u) {
        return;
    }
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        mxcp_list_t *l = &mxcp.daq.lists[i];
        if ((mxcp.daq.start_mask & (uint16_t)(1u << i)) == 0u) {
            continue;
        }
        /* 计数先于运行标志就位。带分频的列表启动后第 n 次事件才第一次采样 */
        l->prescaler_cnt = (l->prescaler != 0u) ? l->prescaler : 1u;
        l->overload = 0u;
        MXCP_CRITICAL_ENTER(saved);
        l->flags = (uint8_t)((l->flags | MXCP_DAQ_RUNNING) & (uint8_t)~MXCP_DAQ_SELECTED);
        MXCP_CRITICAL_LEAVE(saved);
    }
    mxcp.daq.start_mask = 0u;
    count_running();
}

#if MXCP_DAQ_TX_QUEUE > 0
/* PID 可以在停表后立即复用。原地压紧环形队列，保留其他列表的帧序。 */
static void discard_queued(uint16_t list)
{
    mxcp_daq_t *d = &mxcp.daq;
    uint16_t i;
    uint8_t kept = 0u;
    for (i = 0u; i < d->q_count; i++) {
        uint8_t from = (uint8_t)((d->q_head + i) % MXCP_DAQ_TX_QUEUE);
        uint8_t to = (uint8_t)((d->q_head + kept) % MXCP_DAQ_TX_QUEUE);
        if (d->q_list[from] == list) {
            continue;
        }
        if (to != from) {
            d->q_list[to] = d->q_list[from];
            d->q_len[to] = d->q_len[from];
            (void)memcpy(d->q_frame[to], d->q_frame[from], d->q_len[from]);
        }
        kept++;
    }
    d->q_count = kept;
}
#endif

static void list_stop(mxcp_list_t *l)
{
    mxcp_critical_t saved;
    uint8_t o;
    MXCP_CRITICAL_ENTER(saved);
    l->flags = (uint8_t)(l->flags & (uint8_t)~(MXCP_DAQ_RUNNING | MXCP_DAQ_SELECTED));
#if MXCP_DAQ_TX_QUEUE > 0
    discard_queued((uint16_t)(l - mxcp.daq.lists));
#endif
    MXCP_CRITICAL_LEAVE(saved);
    l->overload = 0u;
    /* 还没等到事件的激励数据作废 */
    for (o = 0u; o < l->odt_count; o++) {
        MXCP_CRITICAL_ENTER(saved);
        stim_slot_free(&mxcp.daq.odts[l->first_odt + o]);
        MXCP_CRITICAL_LEAVE(saved);
    }
    release_pid(l);
    count_running();
}

void mxcp_daq_stop_all(void)
{
    uint16_t i;
#if MXCP_DAQ_TX_QUEUE > 0
    /* 全部停止时无需为每个列表重复搬移队列。 */
    mxcp.daq.q_count = 0u;
    mxcp.daq.q_head = 0u;
#endif
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        list_stop(&mxcp.daq.lists[i]);
    }
    mxcp.daq.start_mask = 0u;
    mxcp.daq.running = 0u;
}

/* 清空动态配置。测量在运行时不动 */
void mxcp_daq_clear_config(void)
{
    if (mxcp.daq.running != 0u) {
        return;
    }
    (void)memset(&mxcp.daq, 0, sizeof(mxcp.daq));
}

void mxcp_daq_reset(void)
{
    (void)memset(&mxcp.daq, 0, sizeof(mxcp.daq));
}

/* ---------------- 发送 ---------------- */

/* 发送一帧测量数据。发不出去就进队列，队列也满了就丢弃并记下丢帧 */
static void daq_tx(mxcp_list_t *l, const uint8_t *frame, uint16_t len, uint16_t index)
{
    const mxcp_transport_t *tl = mxcp.cfg->transport;
#if MXCP_DAQ_TX_QUEUE > 0
    mxcp_critical_t saved;
    /* 发送器恢复时，不能让新样本越过仍在等待重试的旧样本。 */
    if ((mxcp.daq.q_count == 0u) && (tl->send_daq != NULL) && (tl->send_daq(frame, len, index) == 0u)) {
        return;
    }
    MXCP_CRITICAL_ENTER(saved);
    if (mxcp.daq.q_count < MXCP_DAQ_TX_QUEUE) {
        uint8_t slot = (uint8_t)((mxcp.daq.q_head + mxcp.daq.q_count) % MXCP_DAQ_TX_QUEUE);
        (void)memcpy(mxcp.daq.q_frame[slot], frame, len);
        mxcp.daq.q_len[slot] = (uint8_t)len;
        mxcp.daq.q_list[slot] = (uint8_t)index;
        mxcp.daq.q_count++;
        MXCP_CRITICAL_LEAVE(saved);
        return;
    }
    MXCP_CRITICAL_LEAVE(saved);
#else
    if ((tl->send_daq != NULL) && (tl->send_daq(frame, len, index) == 0u)) {
        return;
    }
#endif
#if MXCP_DAQ_OVERLOAD_PID
    l->overload = 1u;
#else
    MXCP_UNUSED(l);
#endif
}

void mxcp_daq_flush(void)
{
#if MXCP_DAQ_TX_QUEUE > 0
    const mxcp_transport_t *tl = mxcp.cfg->transport;
    mxcp_critical_t saved;
    while ((mxcp.daq.q_count != 0u) && (tl->send_daq != NULL)) {
        uint8_t head = mxcp.daq.q_head;
        if (tl->send_daq(mxcp.daq.q_frame[head], mxcp.daq.q_len[head], mxcp.daq.q_list[head]) != 0u) {
            break;
        }
        MXCP_CRITICAL_ENTER(saved);
        /* 发送期间可能又进了帧，只把发出去的这一帧出队 */
        if (mxcp.daq.q_count != 0u) {
            mxcp.daq.q_head = (uint8_t)((mxcp.daq.q_head + 1u) % MXCP_DAQ_TX_QUEUE);
            mxcp.daq.q_count--;
        }
        MXCP_CRITICAL_LEAVE(saved);
    }
#endif
}

/* ---------------- 采样 ---------------- */

/* 时间戳按报文字节序写 */
static void put_timestamp(uint8_t *dst, uint32_t now)
{
#if MXCP_DAQ_TIMESTAMP_SIZE == 1
    dst[0] = (uint8_t)now;
#elif MXCP_DAQ_TIMESTAMP_SIZE == 2
    mxcp_put_u16(dst, (uint16_t)now);
#else
    mxcp_put_u32(dst, now);
#endif
}

/* 采样一个 ODT 到 frame，返回帧长度 */
static uint16_t sample_odt(mxcp_list_t *l, uint8_t odt_index, uint32_t now, uint8_t *frame)
{
    const mxcp_odt_t *odt = &mxcp.daq.odts[l->first_odt + odt_index];
    uint16_t n = 0u;
    uint16_t i;

    if ((l->flags & MXCP_DAQ_PID_OFF) == 0u) {
        frame[0] = (uint8_t)(l->first_pid + odt_index);
#if MXCP_DAQ_OVERLOAD_PID
        if (l->overload != 0u) {
            frame[0] |= 0x80u; /* 告诉上位机：上一帧丢了 */
            l->overload = 0u;
        }
#endif
        n = 1u;
    }
    if ((odt_index == 0u) && ((l->flags & MXCP_DAQ_TIMESTAMP) != 0u)) {
        put_timestamp(&frame[n], now);
        n = (uint16_t)(n + MXCP_DAQ_TIMESTAMP_SIZE);
    }
    for (i = 0u; i < odt->entry_count; i++) {
        const mxcp_entry_t *e = &mxcp.daq.entries[odt->first_entry + i];
        if (((uint32_t)n + e->size) > MXCP_DAQ_FRAME_MAX) {
            break;
        }
        if (e->size != 0u) {
            mxcp_addr_t a;
            a.addr = e->addr;
            a.ext = e->ext;
            if (mxcp_mem_read(a, &frame[n], e->size) != MXCP_OK) {
                (void)memset(&frame[n], 0, e->size);
            }
        }
        n = (uint16_t)(n + e->size);
    }
    return n;
}

void mxcp_event(uint16_t event_channel)
{
    uint8_t frame[MXCP_DAQ_FRAME_MAX];
    uint32_t now = 0u;
    uint8_t have_now = 0u;
    uint16_t i;

    if ((mxcp.cfg == NULL) || (mxcp.daq.running == 0u)) {
        return;
    }
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        mxcp_list_t *l = &mxcp.daq.lists[i];
        uint8_t o;
        if (((l->flags & MXCP_DAQ_RUNNING) == 0u) || (l->event_channel != event_channel)) {
            continue;
        }
        /* 分频：每 prescaler 次事件采样一次 */
        l->prescaler_cnt--;
        if (l->prescaler_cnt != 0u) {
            continue;
        }
        l->prescaler_cnt = (l->prescaler != 0u) ? l->prescaler : 1u;
        if ((l->flags & MXCP_DAQ_DIRECTION_STIM) != 0u) {
            /* 激励列表：事件触发时把暂存的激励数据写进存储器 */
#if STIM_STAGE
            for (o = 0u; o < l->odt_count; o++) {
                stim_commit(&mxcp.daq.odts[l->first_odt + o], frame);
            }
#endif
#if !MXCP_STIM_EVENT_FRAME
            continue;
#endif
        }
        if ((have_now == 0u) && ((l->flags & MXCP_DAQ_TIMESTAMP) != 0u)) {
            const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
            now = ((cb != NULL) && (cb->get_timestamp != NULL)) ? cb->get_timestamp() : 0u;
            have_now = 1u;
        }
        for (o = 0u; o < l->odt_count; o++) {
            uint16_t len = sample_odt(l, o, now, frame);
            if (len != 0u) {
                daq_tx(l, frame, len, i);
            }
        }
    }
}

/* ---------------- 激励接收 ---------------- */

/* 收到一帧激励数据：匹配运行中的激励 ODT，放进暂存区或者直接写进存储器 */
uint8_t mxcp_stim_rx(const uint8_t *dto, uint16_t len)
{
    uint16_t i;
    uint8_t pid;

    if ((mxcp.cfg == NULL) || (dto == NULL) || (len < 1u) || (mxcp.daq.running == 0u)) {
        return 0u;
    }
    pid = dto[0];
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        mxcp_list_t *l = &mxcp.daq.lists[i];
        mxcp_odt_t *odt;
        uint16_t odt_index;
        uint16_t pos = 1u;
        uint16_t size;
        if (((l->flags & (MXCP_DAQ_RUNNING | MXCP_DAQ_DIRECTION_STIM)) != (MXCP_DAQ_RUNNING | MXCP_DAQ_DIRECTION_STIM)) || (l->first_pid == PID_UNASSIGNED) || (pid < l->first_pid)) {
            continue;
        }
        odt_index = (uint16_t)(pid - l->first_pid);
        if (odt_index >= l->odt_count) {
            continue;
        }
        odt = &mxcp.daq.odts[l->first_odt + odt_index];
        if ((odt_index == 0u) && ((l->flags & MXCP_DAQ_TIMESTAMP) != 0u)) {
            pos = (uint16_t)(pos + MXCP_DAQ_TIMESTAMP_SIZE); /* 跳过第一个 ODT 的时间戳位置 */
        }
        size = odt_size(odt);
        if (len < (uint16_t)(pos + size)) {
            return 0u; /* 长度不对，不是给这个 ODT 的 */
        }
#if STIM_STAGE
        {
            mxcp_critical_t saved;
            uint8_t slot;
            MXCP_CRITICAL_ENTER(saved);
            slot = stim_slot_alloc(odt);
            if (slot != 0u) {
                mxcp.daq.stim_len[slot - 1u] = (uint8_t)size;
                (void)memcpy(mxcp.daq.stim_buf[slot - 1u], &dto[pos], size);
            }
            MXCP_CRITICAL_LEAVE(saved); /* 没有暂存区时这帧丢掉 */
        }
#else
        {
            uint16_t k;
            for (k = 0u; k < odt->entry_count; k++) {
                const mxcp_entry_t *e = &mxcp.daq.entries[odt->first_entry + k];
                if (e->size != 0u) {
                    mxcp_addr_t a;
                    a.addr = e->addr;
                    a.ext = e->ext;
                    (void)mxcp_mem_write(a, &dto[pos], e->size);
                    pos = (uint16_t)(pos + e->size);
                }
            }
        }
#endif
        return 1u;
    }
    return 0u;
}

/* ---------------- 配置命令 ---------------- */

/* 还没有分配过列表 */
static uint8_t no_config(void)
{
    return (mxcp.daq.list_count == 0u) ? 1u : 0u;
}

/* GET_DAQ_PROCESSOR_INFO: [DA]，回复 [FF][属性][最多列表数 2][最多事件通道数 2][MIN_DAQ][标识字段类型] */
static int cmd_get_processor_info(void)
{
    uint8_t prop = MXCP_DAQ_PROP_CONFIG_TYPE | MXCP_DAQ_PROP_PRESCALER;
#if MXCP_DAQ_TIMESTAMP_SIZE > 0
    prop |= MXCP_DAQ_PROP_TIMESTAMP;
#endif
#if MXCP_DAQ_PID_OFF
    prop |= MXCP_DAQ_PROP_PID_OFF;
#endif
#if MXCP_DAQ_OVERLOAD_PID
    prop |= MXCP_DAQ_PROP_OVERLOAD_PID;
#endif
    mxcp_resp_u8(prop);
    mxcp_resp_u16(MXCP_DAQ_MAX_LISTS);
    mxcp_resp_u16(mxcp.cfg->event_count);
    mxcp_resp_u8(0u);
    mxcp_resp_u8((uint8_t)(MXCP_DAQ_KEY_ID_FIELD_ODT | MXCP_DAQ_KEY_ADDR_EXT_FREE | MXCP_DAQ_KEY_OPT_DEFAULT));
    return MXCP_PROC_OK;
}

/* GET_DAQ_RESOLUTION_INFO: [D9] */
static int cmd_get_resolution_info(void)
{
    uint8_t ts_mode = (uint8_t)(MXCP_DAQ_TIMESTAMP_UNIT << MXCP_TS_MODE_UNIT_SHIFT);
    ts_mode |= (uint8_t)(MXCP_DAQ_TIMESTAMP_SIZE & MXCP_TS_MODE_SIZE);
    mxcp_resp_u8(1u); /* 元素长度粒度，测量 */
    mxcp_resp_u8(MXCP_DAQ_MAX_ENTRY_SIZE);
    mxcp_resp_u8(1u); /* 元素长度粒度，激励 */
    mxcp_resp_u8(MXCP_DAQ_MAX_ENTRY_SIZE);
    mxcp_resp_u8(ts_mode);
    mxcp_resp_u16(MXCP_DAQ_TIMESTAMP_TICKS);
    return MXCP_PROC_OK;
}

/* GET_DAQ_LIST_INFO: [D8][保留][列表编号 2] */
static int cmd_get_list_info(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    uint16_t free_odts;
    uint16_t free_entries;
    uint8_t prop = MXCP_DAQ_LIST_DIR_DAQ;
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    free_odts = (uint16_t)(MXCP_DAQ_MAX_ODTS - mxcp.daq.odt_used + l->odt_count);
    free_entries = (uint16_t)(MXCP_DAQ_MAX_ENTRIES - mxcp.daq.entry_used);
#if MXCP_ENABLE_STIM
    prop |= MXCP_DAQ_LIST_DIR_STIM;
#endif
    mxcp_resp_u8(prop);
    mxcp_resp_u8((free_odts > 255u) ? 255u : (uint8_t)free_odts);
    mxcp_resp_u8((free_entries > 255u) ? 255u : (uint8_t)free_entries);
    mxcp_resp_u16(0u); /* FIXED_EVENT，事件通道可以改 */
    return MXCP_PROC_OK;
}

/* GET_DAQ_EVENT_INFO: [D7][保留][事件通道 2]，名字放到传输地址等上位机取 */
static int cmd_get_event_info(const uint8_t *cto, uint16_t len)
{
    const mxcp_event_cfg_t *ev;
    uint16_t ch;
    uint32_t name_len = 0u;
    uint8_t prop = MXCP_DAQ_EVENT_DAQ;
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    ch = mxcp_get_u16(&cto[2]);
    if (ch >= mxcp.cfg->event_count) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    ev = &mxcp.cfg->events[ch];
    if (ev->name != NULL) {
        while ((ev->name[name_len] != '\0') && (name_len < 255u)) {
            name_len++;
        }
    }
#if MXCP_ENABLE_STIM
    prop |= MXCP_DAQ_EVENT_STIM;
#endif
    mxcp_resp_u8((uint8_t)(prop | MXCP_DAQ_EVENT_CONSISTENCY_ODT));
    mxcp_resp_u8(ev->max_daq_list);
    mxcp_resp_u8((uint8_t)name_len);
    mxcp_resp_u8((uint8_t)ev->time_cycle);
    mxcp_resp_u8(ev->time_unit);
    mxcp_resp_u8(ev->priority);
    mxcp_mta_set_ptr((const uint8_t *)ev->name, (uint16_t)name_len);
    return MXCP_PROC_OK;
}

/* FREE_DAQ: [D6] */
static int cmd_free_daq(void)
{
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    mxcp_daq_clear_config();
    return MXCP_PROC_OK;
}

/* ALLOC_DAQ: [D5][保留][列表数量 2] */
static int cmd_alloc_daq(const uint8_t *cto, uint16_t len)
{
    uint16_t count;
    uint16_t i;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    count = mxcp_get_u16(&cto[2]);
    if ((mxcp.daq.list_count != 0u) || (mxcp.daq.odt_used != 0u) || (mxcp.daq.entry_used != 0u)) {
        return MXCP_ERR_SEQUENCE; /* 已经分配过，要先 FREE_DAQ */
    }
    if (count == 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    if (count > MXCP_DAQ_MAX_LISTS) {
        return MXCP_ERR_MEMORY_OVERFLOW;
    }
    mxcp.daq.list_count = count;
    for (i = 0u; i < count; i++) {
        mxcp.daq.lists[i].prescaler = 1u;
        mxcp.daq.lists[i].first_pid = PID_UNASSIGNED;
    }
    return MXCP_PROC_OK;
}

/* ALLOC_ODT: [D4][保留][列表编号 2][ODT 数量] */
static int cmd_alloc_odt(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    uint8_t count;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 5u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    if ((mxcp.daq.list_count == 0u) || (mxcp.daq.entry_used != 0u)) {
        return MXCP_ERR_SEQUENCE; /* 还没分配列表，或者已经在分配元素了 */
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    count = cto[4];
    if (count == 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    if (l->odt_count != 0u) {
        return MXCP_ERR_SEQUENCE; /* 这个列表已经分过 ODT */
    }
    if (((uint16_t)mxcp.daq.odt_used + count > MXCP_DAQ_MAX_ODTS) || ((uint16_t)mxcp.daq.odt_used + count > PID_LIMIT)) {
        return MXCP_ERR_MEMORY_OVERFLOW;
    }
    l->first_odt = (uint8_t)mxcp.daq.odt_used;
    l->odt_count = count;
    mxcp.daq.odt_used = (uint16_t)(mxcp.daq.odt_used + count);
    return MXCP_PROC_OK;
}

/* ALLOC_ODT_ENTRY: [D3][保留][列表编号 2][ODT 编号][元素数量] */
static int cmd_alloc_odt_entry(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    mxcp_odt_t *odt;
    uint8_t count;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 6u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    if (no_config() != 0u) {
        return MXCP_ERR_SEQUENCE;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    odt = find_odt(l, cto[4]);
    if (odt == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    count = cto[5];
    if (count == 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    if (odt->entry_count != 0u) {
        return MXCP_ERR_SEQUENCE; /* 这个 ODT 已经分过元素 */
    }
    if (((uint32_t)mxcp.daq.entry_used + count) > MXCP_DAQ_MAX_ENTRIES) {
        return MXCP_ERR_MEMORY_OVERFLOW;
    }
    odt->first_entry = mxcp.daq.entry_used;
    odt->entry_count = count;
    mxcp.daq.entry_used = (uint16_t)(mxcp.daq.entry_used + count);
    return MXCP_PROC_OK;
}

/* SET_DAQ_PTR: [E2][保留][列表编号 2][ODT 编号][元素编号] */
static int cmd_set_daq_ptr(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    mxcp_odt_t *odt;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 6u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    odt = find_odt(l, cto[4]);
    if ((odt == NULL) || (cto[5] >= odt->entry_count)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    mxcp.daq.ptr_daq = (uint8_t)mxcp_get_u16(&cto[2]);
    mxcp.daq.ptr_odt = cto[4];
    mxcp.daq.ptr_entry = cto[5];
    mxcp.daq.ptr_valid = 1u;
    return MXCP_PROC_OK;
}

/*
 * 往当前指针位置写一个元素。成功后指针自动后移，到 ODT 末尾就跳到这个列表的下一个 ODT，
 * 写完最后一个元素指针失效。
 */
static uint8_t write_entry(uint8_t bit_offset, uint8_t size, uint32_t addr, uint8_t ext)
{
    mxcp_list_t *l;
    mxcp_odt_t *odt;
    mxcp_entry_t *e;
    if ((size == 0u) || (size > MXCP_DAQ_MAX_ENTRY_SIZE)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    if ((mxcp.daq.ptr_valid == 0u) || (no_config() != 0u)) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    l = &mxcp.daq.lists[mxcp.daq.ptr_daq];
    odt = &mxcp.daq.odts[l->first_odt + mxcp.daq.ptr_odt];
    if (mxcp.daq.ptr_entry >= odt->entry_count) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    e = &mxcp.daq.entries[odt->first_entry + mxcp.daq.ptr_entry];
    /* 同一个位置重复写时按覆盖后的长度算 */
    if ((uint32_t)(odt_size(odt) - e->size + size) > max_odt_size(l, mxcp.daq.ptr_odt)) {
        return MXCP_ERR_DAQ_CONFIG; /* 这个 ODT 一帧装不下 */
    }
    e->addr = addr;
    e->ext = ext;
    e->size = size;
    e->bit_offset = bit_offset;

    mxcp.daq.ptr_entry++;
    if (mxcp.daq.ptr_entry >= odt->entry_count) {
        if ((uint16_t)mxcp.daq.ptr_odt + 1u < l->odt_count) {
            mxcp.daq.ptr_odt++;
            mxcp.daq.ptr_entry = 0u;
        } else {
            mxcp.daq.ptr_valid = 0u;
        }
    }
    return MXCP_OK;
}

/* WRITE_DAQ: [E1][位偏移][长度][地址扩展][地址 4] */
static int cmd_write_daq(const uint8_t *cto, uint16_t len)
{
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    err = write_entry(cto[1], cto[2], mxcp_get_u32(&cto[4]), cto[3]);
    return (err != MXCP_OK) ? (int)err : MXCP_PROC_OK;
}

/*
 * WRITE_DAQ_MULTIPLE: [C7][元素个数][元素 × 个数]
 * 每个元素 8 字节：[位偏移][长度][地址 4 字节][地址扩展][保留]。
 * 任何一个元素出错，整个动态配置作废。
 */
static int cmd_write_daq_multiple(const uint8_t *cto, uint16_t len)
{
    uint8_t n;
    uint8_t i;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    n = cto[1];
    if ((uint32_t)len < (2u + ((uint32_t)n * 8u))) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    for (i = 0u; i < n; i++) {
        const uint8_t *p = &cto[2u + ((uint16_t)i * 8u)];
        err = write_entry(p[0], p[1], mxcp_get_u32(&p[2]), p[6]);
        if (err != MXCP_OK) {
            mxcp_daq_clear_config();
            return (int)err;
        }
    }
    return MXCP_PROC_OK;
}

/* READ_DAQ: [DB]，读当前指针位置的元素 */
static int cmd_read_daq(void)
{
    const mxcp_list_t *l;
    const mxcp_odt_t *odt;
    const mxcp_entry_t *e;
    if ((mxcp.daq.ptr_valid == 0u) || (no_config() != 0u)) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    l = &mxcp.daq.lists[mxcp.daq.ptr_daq];
    odt = &mxcp.daq.odts[l->first_odt + mxcp.daq.ptr_odt];
    if (mxcp.daq.ptr_entry >= odt->entry_count) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    e = &mxcp.daq.entries[odt->first_entry + mxcp.daq.ptr_entry];
    mxcp_resp_u8(e->bit_offset);
    mxcp_resp_u8(e->size);
    mxcp_resp_u8(e->ext);
    mxcp_resp_u32(e->addr);
    return MXCP_PROC_OK;
}

/*
 * SET_DAQ_LIST_MODE: [E0][MODE][列表编号 2][事件通道 2][分频][优先级]
 * MODE: 位 1 激励方向，位 4 带时间戳，位 5 不带 PID
 */
static int cmd_set_daq_list_mode(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    uint8_t mode;
    uint16_t ev;
    uint8_t err;
    if (len < 8u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    err = mxcp_check_resource(MXCP_RES_DAQ);
    mode = cto[1];
    if ((err == MXCP_OK) && ((mode & MXCP_DAQ_DIRECTION_STIM) != 0u)) {
        err = mxcp_check_resource(MXCP_RES_STIM);
    }
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    if ((mode & (uint8_t)~MXCP_DAQ_SET_MASK) != 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
#if MXCP_ENABLE_STIM
    if (((mode & MXCP_DAQ_DIRECTION_STIM) != 0u) && ((mode & MXCP_DAQ_PID_OFF) != 0u)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
#else
    if ((mode & MXCP_DAQ_DIRECTION_STIM) != 0u) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
#endif
#if !MXCP_DAQ_PID_OFF
    if ((mode & MXCP_DAQ_PID_OFF) != 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
#endif
#if MXCP_DAQ_TIMESTAMP_SIZE == 0
    if ((mode & MXCP_DAQ_TIMESTAMP) != 0u) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
#endif
    ev = mxcp_get_u16(&cto[4]);
    if ((ev >= mxcp.cfg->event_count) || (cto[7] > 1u)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    l->flags = (uint8_t)(mode & MXCP_DAQ_SET_MASK);
    l->event_channel = ev;
    l->prescaler = (cto[6] != 0u) ? cto[6] : 1u;
    return MXCP_PROC_OK;
}

/* GET_DAQ_LIST_MODE: [DF][保留][列表编号 2]，回复 [FF][MODE][保留 2][事件通道 2][分频][优先级] */
static int cmd_get_daq_list_mode(const uint8_t *cto, uint16_t len)
{
    const mxcp_list_t *l;
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    mxcp_resp_u8(l->flags);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    mxcp_resp_u16(l->event_channel);
    mxcp_resp_u8(l->prescaler);
    mxcp_resp_u8(0u); /* 优先级不支持 */
    return MXCP_PROC_OK;
}

/* 测量方向的列表要 DAQ 资源，激励方向的还要 STIM 资源 */
static uint8_t check_start_resource(const mxcp_list_t *l)
{
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if ((err == MXCP_OK) && ((l->flags & MXCP_DAQ_DIRECTION_STIM) != 0u)) {
        err = mxcp_check_resource(MXCP_RES_STIM);
    }
    return err;
}

/* START_STOP_DAQ_LIST: [DE][MODE][列表编号 2]，MODE: 0 停止，1 启动，2 选中 */
static int cmd_start_stop_daq_list(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    uint16_t index;
    uint8_t mode;
    uint8_t err;
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    index = mxcp_get_u16(&cto[2]);
    l = find_list(index);
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    err = check_start_resource(l);
    if (err != MXCP_OK) {
        return (int)err;
    }
    mode = cto[1];
    if (mode == MXCP_DAQ_STOP) {
        list_stop(l);
        return MXCP_PROC_OK;
    }
    if ((mode != MXCP_DAQ_START) && (mode != MXCP_DAQ_SELECT)) {
        return MXCP_ERR_MODE_NOT_VALID;
    }
    l->flags |= MXCP_DAQ_SELECTED;
    if ((l->flags & MXCP_DAQ_RUNNING) == 0u) {
        err = list_arm(l);
        if (err != MXCP_OK) {
            l->flags = (uint8_t)(l->flags & (uint8_t)~MXCP_DAQ_SELECTED);
            return (int)err;
        }
        if (mode == MXCP_DAQ_START) {
            mxcp.daq.start_mask |= (uint16_t)(1u << index);
        }
    }
    /* 不带编号的列表没有编号可回 */
    mxcp_resp_u8((l->flags & MXCP_DAQ_PID_OFF) ? 0u : l->first_pid);
    return MXCP_PROC_OK;
}

/*
 * START_STOP_SYNCH: [DD][MODE]
 * MODE: 0 全部停止，1 启动所有选中的列表，2 停止所有选中的列表
 */
static int cmd_start_stop_synch(const uint8_t *cto, uint16_t len)
{
    uint16_t armed = 0u;
    uint16_t i;
    uint8_t err;
    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (cto[1] == MXCP_SYNCH_STOP_ALL) {
        err = mxcp_check_resource(MXCP_RES_DAQ);
        if (err != MXCP_OK) {
            return (int)err;
        }
        mxcp_daq_stop_all();
        return MXCP_PROC_OK;
    }
    if (no_config() != 0u) {
        return MXCP_ERR_DAQ_CONFIG;
    }
    if (cto[1] == MXCP_SYNCH_STOP_SELECTED) {
        for (i = 0u; i < mxcp.daq.list_count; i++) {
            if ((mxcp.daq.lists[i].flags & MXCP_DAQ_SELECTED) != 0u) {
                list_stop(&mxcp.daq.lists[i]);
            }
        }
        return MXCP_PROC_OK;
    }
    if (cto[1] != MXCP_SYNCH_START_SELECTED) {
        return MXCP_ERR_MODE_NOT_VALID;
    }

    /* 先全部检查一遍，中途出错就撤销这次分配的编号，列表回到命令之前的样子 */
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        mxcp_list_t *l = &mxcp.daq.lists[i];
        if ((l->flags & MXCP_DAQ_SELECTED) == 0u) {
            continue;
        }
        err = check_start_resource(l);
        if ((err == MXCP_OK) && ((l->flags & MXCP_DAQ_RUNNING) == 0u)) {
            err = list_arm(l);
            if (err == MXCP_OK) {
                armed |= (uint16_t)(1u << i);
            }
        }
        if (err != MXCP_OK) {
            for (i = 0u; i < mxcp.daq.list_count; i++) {
                if ((armed & (uint16_t)(1u << i)) != 0u) {
                    release_pid(&mxcp.daq.lists[i]);
                }
            }
            return (int)err;
        }
    }
    for (i = 0u; i < mxcp.daq.list_count; i++) {
        if ((mxcp.daq.lists[i].flags & (MXCP_DAQ_SELECTED | MXCP_DAQ_RUNNING)) == MXCP_DAQ_SELECTED) {
            mxcp.daq.start_mask |= (uint16_t)(1u << i);
        }
    }
    return MXCP_PROC_OK;
}

/* GET_DAQ_CLOCK: [DC]，回复 [FF][保留 3][时间] */
static int cmd_get_daq_clock(void)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint32_t now = ((cb != NULL) && (cb->get_timestamp != NULL)) ? cb->get_timestamp() : 0u;
    uint8_t time[4];
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    put_timestamp(time, now);
    mxcp_resp_bytes(time, (uint16_t)MXCP_DAQ_TIMESTAMP_SIZE);
    return MXCP_PROC_OK;
}

/* CLEAR_DAQ_LIST: [E3][保留][列表编号 2]，清掉这个列表的元素内容和模式 */
static int cmd_clear_daq_list(const uint8_t *cto, uint16_t len)
{
    mxcp_list_t *l;
    uint8_t i;
    uint8_t k;
    uint8_t err = mxcp_check_resource(MXCP_RES_DAQ);
    if (err != MXCP_OK) {
        return (int)err;
    }
    if (len < 4u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    if (mxcp_daq_is_running() != 0u) {
        return MXCP_ERR_DAQ_ACTIVE;
    }
    l = find_list(mxcp_get_u16(&cto[2]));
    if (l == NULL) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    for (i = 0u; i < l->odt_count; i++) {
        const mxcp_odt_t *odt = &mxcp.daq.odts[l->first_odt + i];
        for (k = 0u; k < odt->entry_count; k++) {
            mxcp.daq.entries[odt->first_entry + k].size = 0u;
        }
    }
    l->flags = 0u;
    l->event_channel = 0u;
    l->prescaler = 1u;
    release_pid(l);
    mxcp.daq.ptr_valid = 0u;
    return MXCP_PROC_OK;
}

int mxcp_daq_cmd(const uint8_t *cto, uint16_t len)
{
    if (len < 1u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    switch (cto[0]) {
    case MXCP_CMD_GET_DAQ_PROCESSOR_INFO:
        return cmd_get_processor_info();
    case MXCP_CMD_GET_DAQ_RESOLUTION_INFO:
        return cmd_get_resolution_info();
    case MXCP_CMD_GET_DAQ_LIST_INFO:
        return cmd_get_list_info(cto, len);
    case MXCP_CMD_GET_DAQ_EVENT_INFO:
        return cmd_get_event_info(cto, len);
    case MXCP_CMD_GET_DAQ_CLOCK:
        return cmd_get_daq_clock();
    case MXCP_CMD_FREE_DAQ:
        return cmd_free_daq();
    case MXCP_CMD_ALLOC_DAQ:
        return cmd_alloc_daq(cto, len);
    case MXCP_CMD_ALLOC_ODT:
        return cmd_alloc_odt(cto, len);
    case MXCP_CMD_ALLOC_ODT_ENTRY:
        return cmd_alloc_odt_entry(cto, len);
    case MXCP_CMD_SET_DAQ_PTR:
        return cmd_set_daq_ptr(cto, len);
    case MXCP_CMD_WRITE_DAQ:
        return cmd_write_daq(cto, len);
    case MXCP_CMD_WRITE_DAQ_MULTIPLE:
        return cmd_write_daq_multiple(cto, len);
    case MXCP_CMD_READ_DAQ:
        return cmd_read_daq();
    case MXCP_CMD_SET_DAQ_LIST_MODE:
        return cmd_set_daq_list_mode(cto, len);
    case MXCP_CMD_GET_DAQ_LIST_MODE:
        return cmd_get_daq_list_mode(cto, len);
    case MXCP_CMD_START_STOP_DAQ_LIST:
        return cmd_start_stop_daq_list(cto, len);
    case MXCP_CMD_START_STOP_SYNCH:
        return cmd_start_stop_synch(cto, len);
    case MXCP_CMD_CLEAR_DAQ_LIST:
        return cmd_clear_daq_list(cto, len);
    default:
        return MXCP_ERR_CMD_UNKNOWN;
    }
}

#else
uint8_t mxcp_daq_is_running(void)
{
    return 0u;
}

uint8_t mxcp_is_daq_running(void)
{
    return 0u;
}

void mxcp_daq_reset(void)
{
}

void mxcp_daq_clear_config(void)
{
}

void mxcp_daq_flush(void)
{
}

void mxcp_daq_stop_all(void)
{
}

void mxcp_daq_start_deferred(void)
{
}

int mxcp_daq_cmd(const uint8_t *cto, uint16_t len)
{
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    return MXCP_ERR_CMD_UNKNOWN;
}

void mxcp_event(uint16_t event_channel)
{
    MXCP_UNUSED(event_channel);
}

uint8_t mxcp_stim_rx(const uint8_t *dto, uint16_t len)
{
    MXCP_UNUSED(dto);
    MXCP_UNUSED(len);
    return 0u;
}
#endif /* MXCP_ENABLE_DAQ */
