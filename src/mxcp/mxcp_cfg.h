/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 luiox
 *
 * mxcp_cfg.h
 *
 * 协议栈裁剪配置。每个选项都有默认值，可以在这里改，也可以用编译宏覆盖，
 * 还可以把选项写进自己的头文件，然后定义 MXCP_USER_CONFIG 指向它。
 *
 * 以 MXCP_ENABLE_ 开头的选项：1 表示编入该功能，0 表示去掉。
 */
#ifndef MXCP_CFG_H
#define MXCP_CFG_H

#ifdef MXCP_USER_CONFIG
#include MXCP_USER_CONFIG
#endif

/* 协议层版本，出现在 CONNECT 回复和 GET_VERSION 回复里 */
#ifndef MXCP_VERSION_MAJOR
#define MXCP_VERSION_MAJOR 1
#endif
#ifndef MXCP_VERSION_MINOR
#define MXCP_VERSION_MINOR 1
#endif

/* 单次 UPLOAD / SHORT_UPLOAD 的字节上限，实际还受 MAX_CTO - 1 限制。 */
#ifndef MXCP_MAX_UPLOAD
#define MXCP_MAX_UPLOAD 255
#endif

/*
 * 报文里多字节整数的字节序：0 = 小端（Intel），1 = 大端（Motorola）。
 * 目标板上要和 CPU 字节序一致，因为测量帧里的元素数据是按 CPU 字节序直接搬的。主机测试可以配 1 来覆盖大端代码。
 */
#ifndef MXCP_WIRE_BIG_ENDIAN
#define MXCP_WIRE_BIG_ENDIAN 0
#endif

/*
 * 进入和退出临界区。协议栈在多任务或多中断的环境里用时，由移植层实现，见 port/mxcp_port.h。
 * 自己的配置头里已经定义了 MXCP_CRITICAL_ENTER 时不再引入移植层，以配置头里的为准
 */
#ifndef MXCP_CRITICAL_ENTER
#include "mxcp_port.h"
#endif

/* 功能开关 */
#ifndef MXCP_ENABLE_PAG
#define MXCP_ENABLE_PAG 1
#endif
#ifndef MXCP_ENABLE_DAQ
#define MXCP_ENABLE_DAQ 1
#endif
#ifndef MXCP_ENABLE_STIM
#define MXCP_ENABLE_STIM 1
#endif
#ifndef MXCP_ENABLE_PGM
#define MXCP_ENABLE_PGM 1
#endif
#ifndef MXCP_ENABLE_CHECKSUM
#define MXCP_ENABLE_CHECKSUM 1
#endif
/* BUILD_CHECKSUM 用哪种算法，取值见 mxcp_def.h 的 MXCP_CKSUM_xxx。默认 8 = CRC_16_CITT */
#ifndef MXCP_CHECKSUM_TYPE
#define MXCP_CHECKSUM_TYPE 8
#endif
#ifndef MXCP_ENABLE_SEED_KEY
#define MXCP_ENABLE_SEED_KEY 1
#endif
#ifndef MXCP_ENABLE_USER_CMD
#define MXCP_ENABLE_USER_CMD 1
#endif
/* 主机块模式：上位机连续发 DOWNLOAD_NEXT / PROGRAM_NEXT，最后一条才要回复 */
#ifndef MXCP_ENABLE_MASTER_BLOCK_MODE
#define MXCP_ENABLE_MASTER_BLOCK_MODE 0
#endif
/* 主机块模式下向上位机报告的每块最大报文数（MAX_BS），不含应答 */
#ifndef MXCP_BLOCK_MAX_BS
#define MXCP_BLOCK_MAX_BS 255
#endif
/* 命令异步执行：处理时间长的命令先回 EV_CMD_PENDING，完成后由应用调用 mxcp_cmd_done() */
#ifndef MXCP_ENABLE_CMD_PENDING
#define MXCP_ENABLE_CMD_PENDING 1
#endif

/* 由协议任务调用 mxcp_advance_time() 推进。0 关闭，不能用 DAQ 时间戳代替毫秒。 */
#ifndef MXCP_CMD_TIMEOUT_MS
#define MXCP_CMD_TIMEOUT_MS 0
#endif
#ifndef MXCP_BLOCK_TIMEOUT_MS
#define MXCP_BLOCK_TIMEOUT_MS 0
#endif

/* 默认由单一任务直接调用。仅在需要多个生产者投递时编入调度器。 */
#ifndef MXCP_ENABLE_DISPATCH
#define MXCP_ENABLE_DISPATCH 0
#endif

/* 应用分配的跨核收件队列容量，含一个为异步结果预留的槽。直接调用协议层不占用此队列。 */
#ifndef MXCP_DISPATCH_CAPACITY
#define MXCP_DISPATCH_CAPACITY 16
#endif

/* CAN 命令应答、事件和服务请求共用的重试槽数。0 表示由驱动保证接收。 */
#ifndef MXCP_CAN_CTO_QUEUE
#define MXCP_CAN_CTO_QUEUE 2
#endif
/* 仅连接经典 CAN 的项目可设为 8，减小发送缓存。 */
#ifndef MXCP_CAN_FRAME_MAX
#define MXCP_CAN_FRAME_MAX 64
#endif

/* 测量和激励（DAQ / STIM） */
#ifndef MXCP_DAQ_MAX_LISTS
#define MXCP_DAQ_MAX_LISTS 16
#endif
/* 所有测量列表一共能分配的 ODT 数量和元素数量 */
#ifndef MXCP_DAQ_MAX_ODTS
#define MXCP_DAQ_MAX_ODTS 64
#endif
#ifndef MXCP_DAQ_MAX_ENTRIES
#define MXCP_DAQ_MAX_ENTRIES 255
#endif
/* 单个元素的最大字节数 */
#ifndef MXCP_DAQ_MAX_ENTRY_SIZE
#define MXCP_DAQ_MAX_ENTRY_SIZE 8
#endif
/* 发送队列里最多缓存的测量帧数，0 表示不缓存，发不出去就丢弃 */
#ifndef MXCP_DAQ_TX_QUEUE
#define MXCP_DAQ_TX_QUEUE 8
#endif
/*
 * 时间戳：字节数（0 关闭，1、2、4 可选）、单位、每个单位多少个计数。
 * TICKS 原样填进回复。Vector 的 XCPbasic 里注明它按压缩 BCD 码填（例如 10 写 0x0010），默认值 1 两种写法相同。
 * 时间戳放在测量帧第一个 ODT 的 PID 后面。
 */
#ifndef MXCP_DAQ_TIMESTAMP_SIZE
#define MXCP_DAQ_TIMESTAMP_SIZE 4
#endif
#ifndef MXCP_DAQ_TIMESTAMP_UNIT
#define MXCP_DAQ_TIMESTAMP_UNIT 3 /* 3 = 1 微秒 */
#endif
#ifndef MXCP_DAQ_TIMESTAMP_TICKS
#define MXCP_DAQ_TIMESTAMP_TICKS 1
#endif
/*
 * 丢帧指示：测量帧发不出去被丢弃后，这个列表的下一帧 PID 最高位置 1。
 * 打开时绝对 ODT 编号最多用到 123，关闭时最多到 251。
 */
#ifndef MXCP_DAQ_OVERLOAD_PID
#define MXCP_DAQ_OVERLOAD_PID 1
#endif
/* 是否允许 PID_OFF 模式（测量帧不带 PID 字节） */
#ifndef MXCP_ENABLE_DAQ_PID_OFF
#define MXCP_ENABLE_DAQ_PID_OFF 1
#endif
/*
 * 激励数据的暂存区个数。上位机发来的激励数据先放进暂存区，等激励事件触发时才写进存储器。
 * 一个周期内会更新的激励 ODT 各占一块，暂存区都用着时新来的激励帧被丢弃。
 * 0 表示不暂存，收到就写进存储器。
 */
#ifndef MXCP_STIM_QUEUE
#define MXCP_STIM_QUEUE 4
#endif
/*
 * 激励列表被事件触发时，从站是否主动发一帧带当前值的激励请求帧（做法和 Vector XCPbasic 相同）。
 * 0 = 不发，上位机按自己的周期发激励数据。
 */
#ifndef MXCP_STIM_EVENT_FRAME
#define MXCP_STIM_EVENT_FRAME 0
#endif

/* 种子和密钥的最大长度 */
#ifndef MXCP_SEED_KEY_MAX_LEN
#define MXCP_SEED_KEY_MAX_LEN 16
#endif

/* 标定段数量的上限，决定保存 XCP 页号和段模式的数组大小 */
#ifndef MXCP_PAG_MAX_SEGMENTS
#define MXCP_PAG_MAX_SEGMENTS 16
#endif

/* 单帧测量数据的最大长度，不能小于传输层的 max_dto。CAN FD 用 64 */
#ifndef MXCP_DAQ_FRAME_MAX
#define MXCP_DAQ_FRAME_MAX 64
#endif

/* 默认拒绝没有回调的读写。仅在明确允许直接寻址的系统中启用，地址扩展必须为 0。 */
#ifndef MXCP_DIRECT_MEMORY_ACCESS
#define MXCP_DIRECT_MEMORY_ACCESS 0
#endif

#endif /* MXCP_CFG_H */
