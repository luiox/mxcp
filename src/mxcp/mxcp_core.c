/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_core.c
 *
 * 协议层核心：会话管理、命令分发、标准命令、资源保护。
 */
#include "mxcp_priv.h"

mxcp_state_t mxcp;

#if MXCP_ENABLE_CMD_PENDING
/* 编号跨会话和 mxcp_init() 保留，避免旧作业在重新连接后命中新命令。 */
static mxcp_cmd_token_t last_token;
#endif

mxcp_cmd_token_t mxcp_cmd_token(void)
{
#if MXCP_ENABLE_CMD_PENDING
    return mxcp.cmd_token;
#else
    return 0u;
#endif
}

static void clear_command(void)
{
    mxcp.pending = 0u;
#if MXCP_ENABLE_CMD_PENDING
    mxcp.cmd_token = 0u;
#endif
}

/* 发会话状态通知 */
void mxcp_notify(uint8_t code)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    if ((cb != NULL) && (cb->on_notify != NULL)) {
        cb->on_notify(code);
    }
}

/* 发事件包或服务请求包，pid 是 MXCP_PID_EV 或 MXCP_PID_SERV */
static void send_packet(uint8_t pid, uint8_t code, const uint8_t *info, uint8_t len)
{
    uint8_t buf[1u + 1u + 255u];
    uint16_t n = 0;
    if ((info != NULL) && ((uint16_t)(len + 2u) > mxcp.cfg->transport->max_cto)) {
        return;
    }
    buf[n++] = pid;
    buf[n++] = code;
    if ((info != NULL) && (len > 0u)) {
        memcpy(&buf[n], info, len);
        n = (uint16_t)(n + len);
    }
    if (mxcp.cfg->transport->send_response != NULL) {
        mxcp.cfg->transport->send_response(buf, n);
    }
}

void mxcp_resp_begin(void)
{
    mxcp.resp_len = 0u;
    mxcp_resp_u8(MXCP_PID_RES);
}

void mxcp_resp_u8(uint8_t v)
{
    if (mxcp.resp_len < sizeof(mxcp.resp)) {
        mxcp.resp[mxcp.resp_len] = v;
        mxcp.resp_len++;
    }
}

void mxcp_resp_u16(uint16_t v)
{
    uint8_t b[2];
    mxcp_put_u16(b, v);
    mxcp_resp_bytes(b, 2u);
}

void mxcp_resp_u32(uint32_t v)
{
    uint8_t b[4];
    mxcp_put_u32(b, v);
    mxcp_resp_bytes(b, 4u);
}

void mxcp_resp_bytes(const uint8_t *data, uint16_t len)
{
    if ((data == NULL) || (len == 0u)) {
        return;
    }
    if (((uint32_t)mxcp.resp_len + len) > sizeof(mxcp.resp)) {
        len = (uint16_t)(sizeof(mxcp.resp) - mxcp.resp_len);
    }
    memcpy(&mxcp.resp[mxcp.resp_len], data, len);
    mxcp.resp_len = (uint16_t)(mxcp.resp_len + len);
}

uint16_t mxcp_resp_room(void)
{
    /* 初始化已保证整个 CTO 放得进 resp。 */
    uint16_t limit = mxcp.cfg->transport->max_cto;
    return (mxcp.resp_len < limit) ? (uint16_t)(limit - mxcp.resp_len) : 0u;
}

void mxcp_resp_send(void)
{
    if (mxcp.cfg->transport->send_response != NULL) {
        mxcp.cfg->transport->send_response(mxcp.resp, mxcp.resp_len);
    }
}

void mxcp_send_err(uint8_t err)
{
    uint8_t buf[2];
    buf[0] = MXCP_PID_ERR;
    buf[1] = err;
    if (mxcp.cfg->transport->send_response != NULL) {
        mxcp.cfg->transport->send_response(buf, 2u);
    }
}

void mxcp_send_event(uint8_t code, const uint8_t *info, uint8_t len)
{
    if (mxcp.cfg == NULL) {
        return;
    }
    send_packet(MXCP_PID_EV, code, info, len);
}

void mxcp_send_service_request(uint8_t num, const uint8_t *data, uint8_t len)
{
    if (mxcp.cfg == NULL) {
        return;
    }
    send_packet(MXCP_PID_SERV, num, data, len);
}

uint8_t mxcp_check_resource(uint8_t resource)
{
    if ((mxcp.protection & resource) != 0u) {
        return MXCP_ERR_ACCESS_LOCKED;
    }
    return MXCP_OK;
}

/* 协议栈支持哪些资源，CONNECT 回复里告诉上位机 */
static uint8_t supported_resources(void)
{
    uint8_t res = MXCP_RES_CAL_PAG;
#if MXCP_ENABLE_DAQ
    res |= MXCP_RES_DAQ;
#if MXCP_ENABLE_STIM
    res |= MXCP_RES_STIM;
#endif
#endif
#if MXCP_ENABLE_PGM
    if ((mxcp.cfg->callbacks != NULL) && (mxcp.cfg->callbacks->pgm_start != NULL)) {
        res |= MXCP_RES_PGM;
    }
#endif
    return res;
}

/* 新会话开始或结束时调用：停测量、清状态、资源重新上锁 */
void mxcp_reset_session(void)
{
#if MXCP_ENABLE_DAQ
    mxcp_daq_reset();
#endif
    mxcp_pgm_reset();
#if MXCP_ENABLE_PAG
    mxcp_pag_reset();
#endif
    mxcp.store_pending = 0u;
    mxcp.protection = mxcp.cfg->protected_resources;
    clear_command();
    mxcp_seed_reset();
    mxcp_mem_reset();
}

static void cmd_connect(const uint8_t *cto, uint16_t len)
{
    const mxcp_transport_t *tl = mxcp.cfg->transport;
    uint8_t comm_mode = 0u;
    uint8_t response[8];
    uint16_t max_dto = tl->max_dto;

    if (len < 2u) {
        mxcp_send_err(MXCP_ERR_CMD_SYNTAX);
        return;
    }
    if (cto[1] > MXCP_CONNECT_USER_DEFINED) {
        mxcp_send_err(MXCP_ERR_OUT_OF_RANGE);
        return;
    }

    /* CONNECT 在已连接状态下保留会话配置和待完成命令的应答。 */
    if (mxcp.connected == 0u) {
        mxcp_reset_session();
        mxcp.connected = 1u;
        mxcp_notify(MXCP_NOTIFY_CONNECT);
    }

#if MXCP_ENABLE_DAQ
    if (max_dto > MXCP_DAQ_FRAME_MAX) {
        max_dto = MXCP_DAQ_FRAME_MAX;
    }
#else
    if (max_dto > 8u) {
        max_dto = 8u;
    }
#endif
    comm_mode |= (uint8_t)(MXCP_WIRE_BIG_ENDIAN ? MXCP_CMB_BYTE_ORDER_MOTOROLA : 0u);
    comm_mode |= MXCP_CMB_GRANULARITY_BYTE;
    comm_mode |= MXCP_CMB_OPTIONAL;

    response[0] = MXCP_PID_RES;
    response[1] = supported_resources();
    response[2] = comm_mode;
    response[3] = (uint8_t)tl->max_cto;
    mxcp_put_u16(&response[4], max_dto);
    response[6] = MXCP_VERSION_MAJOR;
    response[7] = tl->version_major;
    if (tl->send_response != NULL) {
        tl->send_response(response, (uint16_t)sizeof(response));
    }
}

/* 取消与失败都要丢弃尚未提交的副作用，不能让下一条异步命令替它提交。 */
static void finish_pending(uint8_t err)
{
    mxcp.store_pending = 0u;
    clear_command();
    mxcp_pag_finish(err);
    mxcp_pgm_finish(err);
}

/* ERR_CMD_SYNCH 的数值与 MXCP_OK 相同，内部取消必须使用非零错误码。 */
static void cmd_synch(void)
{
    finish_pending(MXCP_ERR_GENERIC);
    mxcp_seed_reset();
    mxcp_mem_reset();
    mxcp_send_err(MXCP_ERR_CMD_SYNCH);
}

/* 查状态不走回复缓冲区，这样等应用做完的命令留下的回复内容不会被冲掉 */
static void send_status(void)
{
    uint8_t status = mxcp.store_pending;
    uint8_t buf[6];
#if MXCP_ENABLE_DAQ
    if (mxcp_daq_is_running() != 0u) {
        status |= MXCP_SS_DAQ_RUNNING;
    } else {
        status = (uint8_t)(status & (uint8_t)~MXCP_SS_DAQ_RUNNING);
    }
#endif
    buf[0] = MXCP_PID_RES;
    buf[1] = status;
    buf[2] = mxcp.protection;
    buf[3] = 0u; /* 状态序号，不支持 */
    buf[4] = 0u; /* SESSION_CONFIGURATION_ID，不支持 */
    buf[5] = 0u;
    if (mxcp.cfg->transport->send_response != NULL) {
        mxcp.cfg->transport->send_response(buf, 6u);
    }
}

/* 两字节命令 GET_VERSION：[C0][00]，回复 [FF][保留][协议层主版本][次版本][传输层主版本][次版本] */
static void send_version(void)
{
    const mxcp_transport_t *tl = mxcp.cfg->transport;
    uint8_t buf[6];
    buf[0] = MXCP_PID_RES;
    buf[1] = 0u;
    buf[2] = MXCP_VERSION_MAJOR;
    buf[3] = MXCP_VERSION_MINOR;
    buf[4] = tl->version_major;
    buf[5] = tl->version_minor;
    if (tl->send_response != NULL) {
        tl->send_response(buf, 6u);
    }
}

static void cmd_get_comm_mode_info(void)
{
    uint8_t optional = 0u;
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    optional |= MXCP_CMO_MASTER_BLOCK_MODE;
#endif
    mxcp_resp_u8(0u);
    mxcp_resp_u8(optional);
    mxcp_resp_u8(0u);
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    mxcp_resp_u8(MXCP_BLOCK_MAX_BS); /* MAX_BS */
#else
    mxcp_resp_u8(0u); /* MAX_BS：不支持块模式 */
#endif
    mxcp_resp_u8(0u); /* MIN_ST */
    mxcp_resp_u8(0u); /* QUEUE_SIZE */
    mxcp_resp_u8((uint8_t)((MXCP_VERSION_MAJOR << 4) | MXCP_VERSION_MINOR));
}

/* GET_ID：放得进一条命令包就连文本一起回，放不下就放到传输地址让上位机用 UPLOAD 取 */
static int cmd_get_id(uint8_t type)
{
    const mxcp_id_cfg_t *found = NULL;
    const mxcp_id_cfg_t *id = mxcp.cfg->ids;
    uint16_t i;
    uint32_t text_len = 0u;
    uint8_t mode = 0u;

    for (i = 0u; (id != NULL) && (i < mxcp.cfg->id_count); i++) {
        if (id[i].type == type) {
            found = &id[i];
            break;
        }
    }
    if ((found == NULL) || (found->text == NULL)) {
        return MXCP_ERR_OUT_OF_RANGE;
    }
    while (found->text[text_len] != '\0') {
        text_len++;
    }

    if ((uint32_t)(8u + text_len) <= (uint32_t)mxcp.cfg->transport->max_cto) {
        mode = 1u;
    }
    mxcp_resp_u8(mode);
    mxcp_resp_u8(0u);
    mxcp_resp_u8(0u);
    mxcp_resp_u32(text_len);
    if (mode != 0u) {
        mxcp_resp_bytes((const uint8_t *)found->text, (uint16_t)text_len);
    } else {
        mxcp_mta_set_ptr((const uint8_t *)found->text, text_len);
    }
    return MXCP_PROC_OK;
}

/* SET_REQUEST：保存请求位放进会话状态，等应用做完再清 */
static int cmd_set_request(const uint8_t *cto, uint16_t len)
{
    uint8_t mask;
    uint8_t store;
    uint8_t r = MXCP_OK;
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;

    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
    mask = cto[1];
    if ((mask & (uint8_t)~(uint8_t)(MXCP_SS_STORE_CAL_REQ | MXCP_SS_STORE_DAQ_REQ | MXCP_SS_CLEAR_DAQ_REQ)) != 0u) {
        return MXCP_ERR_CMD_SYNTAX;
    }
#if MXCP_ENABLE_DAQ
    if ((mask & MXCP_SS_CLEAR_DAQ_REQ) != 0u) {
        if (mxcp_daq_is_running() != 0u) {
            return MXCP_ERR_DAQ_ACTIVE;
        }
        mxcp_daq_clear_config();
        mask = (uint8_t)(mask & (uint8_t)~MXCP_SS_CLEAR_DAQ_REQ);
    }
#endif
    store = (uint8_t)(mask & (MXCP_SS_STORE_CAL_REQ | MXCP_SS_STORE_DAQ_REQ));
    if ((store != 0u) && (cb != NULL) && (cb->on_request != NULL)) {
        r = cb->on_request(store);
        if (r == MXCP_PENDING) {
            mxcp.store_pending = store;
        }
    }
    return (int)r;
}

/*
 * 命令处理完的统一出口。回复缓冲区里的内容在命令返回 MXCP_PENDING 时原样保留，
 * 等应用调用 mxcp_cmd_done() 时再发出去。
 */
static void finish(int r)
{
    if (r != MXCP_PENDING) {
        clear_command();
    }
    if (r == MXCP_PROC_OK) {
        mxcp_resp_send();
#if MXCP_ENABLE_DAQ
        /* 测量的启动放在回复发出之后，上位机收到回复时数据已经在采了 */
        mxcp_daq_start_deferred();
#endif
    } else if (r != MXCP_PROC_NO_REPLY) {
        if (r == (int)MXCP_PENDING) {
#if MXCP_ENABLE_CMD_PENDING
            /* 先回事件告诉上位机命令还在做，应用做完后由 mxcp_cmd_done() 发回复 */
            mxcp.pending = 1u;
#if MXCP_CMD_TIMER
            mxcp.remaining_ms = MXCP_CMD_TIMEOUT_MS;
#endif
            send_packet(MXCP_PID_EV, MXCP_EV_CMD_PENDING, NULL, 0u);
#else
            finish_pending(MXCP_ERR_GENERIC);
            mxcp_send_err(MXCP_ERR_GENERIC);
#endif
        } else {
            mxcp_send_err((uint8_t)r);
        }
    }
}

/* 应用通知命令做完了。成功时发的是命令处理时放进回复缓冲区的内容 */
uint8_t mxcp_cmd_done_checked(mxcp_cmd_token_t token, uint8_t err)
{
    if ((mxcp.pending == 0u) || (token == 0u) || (token != mxcp_cmd_token()) || (err == MXCP_PENDING)) {
        return 0u;
    }
    finish_pending(err);
    if (err == MXCP_OK) {
        mxcp_resp_send();
    } else {
        mxcp_send_err(err);
    }
    return 1u;
}

void mxcp_cmd_done(uint8_t err)
{
    (void)mxcp_cmd_done_checked(mxcp_cmd_token(), err);
}

/* 先比较再减，不因长时间未调度而回绕。状态位决定是否有计时器在运行。 */
mxcp_timeout_t mxcp_advance_time(uint32_t elapsed_ms)
{
#if MXCP_CMD_TIMER
    if (mxcp.pending != 0u) {
        if (elapsed_ms < mxcp.remaining_ms) {
            mxcp.remaining_ms -= elapsed_ms;
            return MXCP_TIMEOUT_NONE;
        }
        (void)mxcp_cmd_done_checked(mxcp.cmd_token, MXCP_ERR_GENERIC);
        return MXCP_TIMEOUT_COMMAND;
    }
#endif
#if MXCP_BLOCK_TIMER
    if (mxcp.block_next != 0u) {
        if (elapsed_ms < mxcp.remaining_ms) {
            mxcp.remaining_ms -= elapsed_ms;
            return MXCP_TIMEOUT_NONE;
        }
        mxcp.block_next = 0u;
        mxcp.block_remaining = 0u;
        mxcp_send_err(MXCP_ERR_SEQUENCE);
        return MXCP_TIMEOUT_BLOCK;
    }
#endif
    MXCP_UNUSED(elapsed_ms);
    return MXCP_TIMEOUT_NONE;
}

void mxcp_init(const mxcp_cfg_t *cfg)
{
    (void)memset(&mxcp, 0, sizeof(mxcp));
    if ((cfg == NULL) || (cfg->transport == NULL) || (cfg->transport->max_cto < 8u) ||
        (cfg->transport->max_cto > 255u) || (cfg->transport->max_cto > sizeof(mxcp.resp))) {
        return;
    }
#if MXCP_ENABLE_PAG
    if ((cfg->segment_count > MXCP_PAG_MAX_SEGMENTS) || ((cfg->segment_count != 0u) && (cfg->segments == NULL))) {
        return;
    }
#endif
#if MXCP_ENABLE_DAQ
    if ((cfg->event_count != 0u) && (cfg->events == NULL)) {
        return;
    }
#endif
    mxcp.cfg = cfg;
    mxcp.protection = cfg->protected_resources;
}

void mxcp_disconnect(void)
{
    if ((mxcp.cfg == NULL) || (mxcp.connected == 0u)) {
        return;
    }
    mxcp.connected = 0u;
    mxcp_reset_session();
    mxcp_notify(MXCP_NOTIFY_DISCONNECT);
    mxcp_send_event(MXCP_EV_SESSION_TERMINATED, NULL, 0u);
}

uint8_t mxcp_is_connected(void)
{
    return mxcp.connected;
}

uint8_t mxcp_is_cmd_pending(void)
{
    return (mxcp.pending != 0u) ? 1u : 0u;
}

/* 刷写进行中时不允许的命令回 ERR_PGM_ACTIVE */
#if MXCP_ENABLE_PGM
static uint8_t allowed_during_pgm(uint8_t cmd)
{
    switch (cmd) {
    case MXCP_CMD_DISCONNECT:
    case MXCP_CMD_GET_STATUS:
    case MXCP_CMD_SYNCH:
    case MXCP_CMD_SET_MTA:
    case MXCP_CMD_UPLOAD:
    case MXCP_CMD_SHORT_UPLOAD:
    case MXCP_CMD_BUILD_CHECKSUM:
    case MXCP_CMD_TRANSPORT_LAYER:
    case MXCP_CMD_PROGRAM_START:
    case MXCP_CMD_PROGRAM_CLEAR:
    case MXCP_CMD_PROGRAM:
    case MXCP_CMD_PROGRAM_RESET:
    case MXCP_CMD_GET_PGM_PROCESSOR_INFO:
    case MXCP_CMD_GET_SECTOR_INFO:
    case MXCP_CMD_PROGRAM_PREPARE:
    case MXCP_CMD_PROGRAM_MAX:
        return 1u;
    default:
#if MXCP_ENABLE_MASTER_BLOCK_MODE
        if (cmd == MXCP_CMD_PROGRAM_NEXT) {
            return 1u;
        }
#endif
        return 0u;
    }
}
#endif /* MXCP_ENABLE_PGM */

void mxcp_rx(const uint8_t *cto, uint16_t len)
{
    uint8_t cmd;
    int r = MXCP_PROC_OK;

    if ((mxcp.cfg == NULL) || (cto == NULL) || (len < 1u)) {
        return;
    }
    if (len > mxcp.cfg->transport->max_cto) {
        if (mxcp.connected != 0u) {
            mxcp_send_err(MXCP_ERR_CMD_SYNTAX);
        }
        return;
    }
    cmd = cto[0];

    if (cmd == MXCP_CMD_CONNECT) {
        cmd_connect(cto, len);
        return;
    }

    /* 传输层专用命令不要求先连接 */
    if (cmd == MXCP_CMD_TRANSPORT_LAYER) {
        if (mxcp.pending != 0u) {
            mxcp_send_err(MXCP_ERR_CMD_BUSY);
        } else if (mxcp.cfg->transport->transport_cmd != NULL) {
            uint16_t n = 0u;
            uint8_t err;
            mxcp_resp_begin();
            err = mxcp.cfg->transport->transport_cmd(cto, len, &mxcp.resp[1], &n);
            if (err != MXCP_OK) {
                mxcp_send_err(err);
            } else if (n > mxcp_resp_room()) {
                mxcp_send_err(MXCP_ERR_OUT_OF_RANGE);
            } else {
                mxcp.resp_len = (uint16_t)(1u + n);
                mxcp_resp_send();
            }
        } else {
            mxcp_send_err(MXCP_ERR_CMD_UNKNOWN);
        }
        return;
    }

    /* 没连接时其他命令不回复 */
    if (mxcp.connected == 0u) {
        return;
    }
    if (cmd == MXCP_CMD_SYNCH) {
        cmd_synch();
        return;
    }

    /* 主机块模式没传完又来了别的命令，要求上位机重新同步 */
#if MXCP_ENABLE_MASTER_BLOCK_MODE
    if ((mxcp.block_next != 0u) && (cmd != mxcp.block_next)) {
        mxcp.block_next = 0u;
        mxcp_send_err(MXCP_ERR_CMD_SYNCH);
        return;
    }
#endif

    /* 有命令在等应用做完：除了查状态，其他命令都回忙 */
    if (mxcp.pending != 0u) {
        if (cmd != MXCP_CMD_GET_STATUS) {
            mxcp_send_err(MXCP_ERR_CMD_BUSY);
            return;
        }
        send_status();
        return;
    }

    if (cmd == MXCP_CMD_GET_STATUS) {
        send_status();
        return;
    }

    /* 两字节命令 */
    if (cmd == MXCP_CMD_LEVEL_1) {
        if (len < 2u) {
            mxcp_send_err(MXCP_ERR_CMD_SYNTAX);
        } else if (cto[1] == MXCP_CMD_GET_VERSION) {
            send_version();
        } else {
            mxcp_send_err(MXCP_ERR_CMD_UNKNOWN);
        }
        return;
    }

#if MXCP_ENABLE_PGM
    if ((mxcp.pgm_active != 0u) && (allowed_during_pgm(cmd) == 0u)) {
        mxcp_send_err(MXCP_ERR_PGM_ACTIVE);
        return;
    }
#endif

#if MXCP_ENABLE_CMD_PENDING
    /* 回调可能在返回 PENDING 之前就把作业提交给另一个核。 */
    last_token++;
    if (last_token == 0u) {
        last_token++;
    }
    mxcp.cmd_token = last_token;
#endif
    mxcp_resp_begin();
    switch (cmd) {
    case MXCP_CMD_DISCONNECT:
        mxcp.connected = 0u;
        mxcp_reset_session();
        mxcp_notify(MXCP_NOTIFY_DISCONNECT);
        break;

    case MXCP_CMD_GET_COMM_MODE_INFO:
        cmd_get_comm_mode_info();
        break;

    case MXCP_CMD_GET_ID:
        if (len < 2u) {
            r = MXCP_ERR_CMD_SYNTAX;
        } else {
            r = cmd_get_id(cto[1]);
        }
        break;

    case MXCP_CMD_SET_REQUEST:
        r = cmd_set_request(cto, len);
        break;

    case MXCP_CMD_GET_SEED:
    case MXCP_CMD_UNLOCK:
        r = mxcp_seed_cmd(cto, len);
        break;

    case MXCP_CMD_USER:
#if MXCP_ENABLE_USER_CMD
    {
        const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
        if (len < 2u) {
            r = MXCP_ERR_CMD_SYNTAX; /* 没有子命令码 */
        } else if ((cb != NULL) && (cb->user_cmd != NULL)) {
            uint16_t n = 0u;
            uint16_t room = mxcp_resp_room();
            r = (int)cb->user_cmd(cto[1], &cto[2], (uint16_t)(len - 2u), &mxcp.resp[1], &n, room);
            if ((r == MXCP_PROC_OK) || (r == (int)MXCP_PENDING)) {
                if (n > room) {
                    r = MXCP_ERR_OUT_OF_RANGE;
                } else {
                    mxcp.resp_len = (uint16_t)(1u + n);
                }
            }
        } else {
            r = MXCP_ERR_CMD_UNKNOWN;
        }
    }
#else
        r = MXCP_ERR_CMD_UNKNOWN;
#endif
        break;

    case MXCP_CMD_SET_MTA:
    case MXCP_CMD_UPLOAD:
    case MXCP_CMD_SHORT_UPLOAD:
    case MXCP_CMD_DOWNLOAD:
    case MXCP_CMD_DOWNLOAD_NEXT:
    case MXCP_CMD_DOWNLOAD_MAX:
    case MXCP_CMD_SHORT_DOWNLOAD:
    case MXCP_CMD_MODIFY_BITS:
    case MXCP_CMD_BUILD_CHECKSUM:
        r = mxcp_mem_cmd(cto, len);
        break;

#if MXCP_ENABLE_PAG
    case MXCP_CMD_SET_CAL_PAGE:
    case MXCP_CMD_GET_CAL_PAGE:
    case MXCP_CMD_GET_PAG_PROCESSOR_INFO:
    case MXCP_CMD_GET_SEGMENT_INFO:
    case MXCP_CMD_GET_PAGE_INFO:
    case MXCP_CMD_SET_SEGMENT_MODE:
    case MXCP_CMD_GET_SEGMENT_MODE:
    case MXCP_CMD_COPY_CAL_PAGE:
        r = mxcp_pag_cmd(cto, len);
        break;
#endif

#if MXCP_ENABLE_DAQ
    case MXCP_CMD_CLEAR_DAQ_LIST:
    case MXCP_CMD_SET_DAQ_PTR:
    case MXCP_CMD_WRITE_DAQ:
    case MXCP_CMD_WRITE_DAQ_MULTIPLE:
    case MXCP_CMD_SET_DAQ_LIST_MODE:
    case MXCP_CMD_GET_DAQ_LIST_MODE:
    case MXCP_CMD_START_STOP_DAQ_LIST:
    case MXCP_CMD_START_STOP_SYNCH:
    case MXCP_CMD_GET_DAQ_CLOCK:
    case MXCP_CMD_READ_DAQ:
    case MXCP_CMD_GET_DAQ_PROCESSOR_INFO:
    case MXCP_CMD_GET_DAQ_RESOLUTION_INFO:
    case MXCP_CMD_GET_DAQ_LIST_INFO:
    case MXCP_CMD_GET_DAQ_EVENT_INFO:
    case MXCP_CMD_FREE_DAQ:
    case MXCP_CMD_ALLOC_DAQ:
    case MXCP_CMD_ALLOC_ODT:
    case MXCP_CMD_ALLOC_ODT_ENTRY:
        r = mxcp_daq_cmd(cto, len);
        break;
#endif

#if MXCP_ENABLE_PGM
    case MXCP_CMD_PROGRAM_START:
    case MXCP_CMD_PROGRAM_CLEAR:
    case MXCP_CMD_PROGRAM:
    case MXCP_CMD_PROGRAM_RESET:
    case MXCP_CMD_GET_PGM_PROCESSOR_INFO:
    case MXCP_CMD_GET_SECTOR_INFO:
    case MXCP_CMD_PROGRAM_PREPARE:
    case MXCP_CMD_PROGRAM_NEXT:
    case MXCP_CMD_PROGRAM_MAX:
        r = mxcp_pgm_cmd(cto, len);
        break;
#endif

    default:
        r = MXCP_ERR_CMD_UNKNOWN;
        break;
    }
    finish(r);
}

void mxcp_main_function(void)
{
#if MXCP_CAN_CTO_QUEUE > 0
    if (mxcp.flush_cto != NULL) {
        mxcp.flush_cto();
    }
#endif
#if MXCP_ENABLE_DAQ
    if (mxcp.cfg == NULL) {
        return;
    }
    mxcp_daq_flush();
#endif
}

/* ---------------- 种子和密钥 ---------------- */

#if MXCP_ENABLE_SEED_KEY
/* 种子或密钥是否是单个合法资源 */
static uint8_t is_single_resource(uint8_t resource)
{
    switch (resource) {
    case MXCP_RES_CAL_PAG:
    case MXCP_RES_DAQ:
    case MXCP_RES_STIM:
    case MXCP_RES_PGM:
        return 1u;
    default:
        return 0u;
    }
}

int mxcp_seed_cmd(const uint8_t *cto, uint16_t len)
{
    const mxcp_callbacks_t *cb = mxcp.cfg->callbacks;
    uint16_t chunk = (uint16_t)(mxcp.cfg->transport->max_cto - 2u);
    uint8_t n;

    if (len < 2u) {
        return MXCP_ERR_CMD_SYNTAX;
    }

    if (cto[0] == MXCP_CMD_GET_SEED) {
        if (len < 3u) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        if (cto[1] == 0u) {
            /* 第一段种子 */
            uint8_t resource = cto[2];
            uint8_t seed_len = 0u;
            uint8_t r;
            if (is_single_resource(resource) == 0u) {
                return MXCP_ERR_OUT_OF_RANGE;
            }
            if (((mxcp.cfg->protected_resources & resource) != 0u) && ((mxcp.protection & resource) != 0u) && (cb != NULL) && (cb->get_seed != NULL)) {
                seed_len = 0u;
                r = cb->get_seed(resource, mxcp.seed_buf, &seed_len);
                if (r != MXCP_OK) {
                    return (int)r;
                }
                if (seed_len > MXCP_SEED_KEY_MAX_LEN) {
                    seed_len = MXCP_SEED_KEY_MAX_LEN;
                }
                mxcp.seed_res = resource;
                mxcp.seed_len = seed_len;
            } else {
                /* 不需要保护的资源回长度 0 */
                mxcp.seed_res = resource;
                mxcp.seed_len = 0u;
            }
            mxcp.seed_pos = 0u;
            mxcp.key_res = 0u;
        } else {
            /* 后续种子 */
            if ((mxcp.seed_res == 0u) || (mxcp.seed_pos >= mxcp.seed_len)) {
                return MXCP_ERR_SEQUENCE;
            }
        }
        n = (uint8_t)(mxcp.seed_len - mxcp.seed_pos);
        if ((uint16_t)n > chunk) {
            n = (uint8_t)chunk;
        }
        /* 第一段回总长度，后面几段回本包的字节数 */
        if (mxcp.seed_pos != 0u) {
            mxcp_resp_u8(n);
        } else {
            mxcp_resp_u8(mxcp.seed_len);
        }
        mxcp_resp_bytes(&mxcp.seed_buf[mxcp.seed_pos], n);
        mxcp.seed_pos = (uint8_t)(mxcp.seed_pos + n);
        return MXCP_PROC_OK;
    }

    /* UNLOCK */
    {
        uint8_t total = cto[1];
        uint16_t got = (uint16_t)(len - 2u);
        uint8_t r;
        /* 总线上帧可能被补齐过，密钥长度以 LENGTH 为准 */
        if (got > total) {
            got = total;
        }
        if ((got > chunk) || (got > MXCP_SEED_KEY_MAX_LEN)) {
            return MXCP_ERR_CMD_SYNTAX;
        }
        if (mxcp.key_res == 0u) {
            /* 第一包密钥 */
            if ((mxcp.seed_res == 0u) || (total == 0u) || (total > MXCP_SEED_KEY_MAX_LEN)) {
                return MXCP_ERR_SEQUENCE;
            }
            mxcp.key_res = mxcp.seed_res;
            mxcp.key_total = total;
            mxcp.key_pos = 0u;
            mxcp.seed_res = 0u;
        }
        if ((uint16_t)mxcp.key_pos >= mxcp.key_total) {
            mxcp.key_res = 0u;
            return MXCP_ERR_SEQUENCE;
        }
        /* 最后一包里凑不够的字节是补齐用的，不算密钥 */
        if (got > (uint16_t)(mxcp.key_total - mxcp.key_pos)) {
            got = (uint16_t)(mxcp.key_total - mxcp.key_pos);
        }
        memcpy(&mxcp.key_buf[mxcp.key_pos], &cto[2], got);
        mxcp.key_pos = (uint8_t)(mxcp.key_pos + got);
        if (mxcp.key_pos < mxcp.key_total) {
            /* 密钥没收全，先回当前保护状态 */
            mxcp_resp_u8(mxcp.protection);
            return MXCP_PROC_OK;
        }
        {
            uint8_t resource = mxcp.key_res;
            mxcp.key_res = 0u;
            r = (cb != NULL) && (cb->unlock != NULL) ? cb->unlock(resource, mxcp.key_buf, mxcp.key_total) : (uint8_t)MXCP_ERR_ACCESS_LOCKED;
            if (r != MXCP_OK) {
                /* 密钥不对：断开并回 ERR_ACCESS_LOCKED */
                mxcp.connected = 0u;
                mxcp_reset_session();
                mxcp_notify(MXCP_NOTIFY_DISCONNECT);
                return MXCP_ERR_ACCESS_LOCKED;
            }
            mxcp.protection = (uint8_t)(mxcp.protection & (uint8_t)~resource);
        }
        mxcp_resp_u8(mxcp.protection);
    }
    return MXCP_PROC_OK;
}

void mxcp_seed_reset(void)
{
    mxcp.seed_res = 0u;
    mxcp.seed_len = 0u;
    mxcp.seed_pos = 0u;
    mxcp.key_res = 0u;
    mxcp.key_pos = 0u;
    mxcp.key_total = 0u;
}
#else
int mxcp_seed_cmd(const uint8_t *cto, uint16_t len)
{
    MXCP_UNUSED(cto);
    MXCP_UNUSED(len);
    return MXCP_ERR_CMD_UNKNOWN;
}

void mxcp_seed_reset(void)
{
}
#endif /* MXCP_ENABLE_SEED_KEY */
