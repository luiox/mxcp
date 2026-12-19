# mxcp 协议实现与联调

本文描述 `mxcp` 从站实际接受的报文和状态变化。报文字节取自[主机示例](../examples/host_demo/demo_main.c)和[协议测试](../tests/)，不是完整的 ASAM 一致性声明。示例使用小端、字节寻址、经典 CAN，主站 ID 为 `0x7E1`，从站 ID 为 `0x7E2`。命令补 `00`，示例应答补 `CC`，填充值不属于有效数据。

## 从哪儿读代码

默认仅一个核的固件链接本库，单任务直接调用，不需要调度队列。首测见 [E3119 接入与台架测试](e3119.md)。库只有一个静态会话 `mxcp`，协议层不分配堆内存。应用通过 [mxcp.h](../src/mxcp/mxcp.h) 注册回调，通过 [mxcp_can.h](../src/mxcp/mxcp_can.h) 接入总线。`mxcp_priv.h` 只描述内部状态，不随库安装。

| 入口 | 职责 | 对应测试 |
| --- | --- | --- |
| [mxcp_can.c](../src/mxcp/mxcp_can.c) | 检查 ID、IDE、帧格式和长度，处理发现、DAQ 路由与填充 | [CAN / CAN FD](../tests/test_can.c) |
| [mxcp_dispatch.c](../src/mxcp/mxcp_dispatch.c) | 可选跨核队列、调度预算与过载统计 | [调度](../tests/test_dispatch.c)、[并发压测](../tests/stress_dispatch.cpp) |
| [mxcp_core.c](../src/mxcp/mxcp_core.c) | 会话、资源锁、命令分发、异步应答 | [会话](../tests/test_session.c)、[传输层边界](../tests/test_transport.c)、[授权](../tests/test_seed.c) |
| [mxcp_mem.c](../src/mxcp/mxcp_mem.c)、[mxcp_crc.c](../src/mxcp/mxcp_crc.c) | 传输地址、内存读写、块计数与校验 | [内存](../tests/test_mem.c)、[校验算法](../tests/test_checksum.c) |
| [mxcp_pag.c](../src/mxcp/mxcp_pag.c) | 标定页、软件地址转换、段模式 | [分页](../tests/test_pag.c) |
| [mxcp_daq.c](../src/mxcp/mxcp_daq.c) | 动态测量表、事件采样与发送队列 | [DAQ](../tests/test_daq.c) |
| [mxcp_stim.c](../src/mxcp/mxcp_stim.c) | 激励接收、暂存和写回 | [STIM](../tests/test_stim.c) |
| [mxcp_pgm.c](../src/mxcp/mxcp_pgm.c) | 刷写状态、扇区信息、擦除与写入回调 | [刷写](../tests/test_pgm.c) |

接收路径为 `mxcp_can_rx_frame()` → 广播发现或主站 ID 过滤 → `mxcp_stim_rx()` → 未被激励列表接收的报文交给 `mxcp_rx()`。测量由应用调用 `mxcp_event(channel)` 触发，不依赖主站轮询。`mxcp_main_function()` 先重试 CAN 命令应答、事件和服务请求，再重试排队的测量帧，不产生周期事件，也不替应用完成异步命令。

## 建立会话与识别报文

命令传输对象（CTO）承载命令、正应答、错误、事件和服务请求。数据传输对象（DTO）承载测量（DAQ）和激励（STIM）。`MAX_CTO` 与 `MAX_DTO` 都包括包标识符（PID），两者可以不同。读取内存得到的是命令应答，长度取决于 `MAX_CTO`。

```text
主站 → FF 00 00 00 00 00 00 00    CONNECT，普通模式
从站 ← FF 1D 80 08 08 00 01 01    RES，资源、通信模式、CTO、DTO、协议与传输主版本
主站 → FD 00 00 00 00 00 00 00    GET_STATUS
从站 ← FF 00 1C 00 00 00 CC CC    会话状态为 0，DAQ、STIM、PGM 仍锁定
```

`0x1D` 表示支持 CAL/PAG（`01`）、DAQ（`04`）、STIM（`08`）和 PGM（`10`）。`0x1C` 是当前保护掩码，不能用能力掩码代替。`0x80` 表示小端、字节寻址，可用 `GET_COMM_MODE_INFO` 查询可选通信模式。`08` 与 `08 00` 分别是单字节 `MAX_CTO` 和双字节 `MAX_DTO`。最后两个 `01` 是两个主版本号，不是主、次版本号。

| 状态或操作 | 该实现的行为 |
| --- | --- |
| 未连接 | CAN 只接受有效的 `CONNECT` 和已启用的广播发现。`CONNECT` 至少含模式字节，接受 `0` 或 `1`。 |
| 已连接时再次 `CONNECT` | 重新报告能力，不清除资源解锁、已分配列表或待发的异步应答。 |
| 资源受保护 | 对单一资源执行 `GET_SEED`、`UNLOCK`，具体授权由应用决定。密钥校验失败返回 `FE 25` 并结束会话。示例算法只用于回环演示。 |
| 正常断开 | 主站 `DISCONNECT` 得到正应答。应用主动调用 `mxcp_disconnect()` 会发送 `EV_SESSION_TERMINATED`。会话结束后清空动态配置，恢复资源锁。 |
| `SYNCH` | 应答固定为 `FE 00`，仍保持连接。取消待完成命令和块传输，清除种子序列并重置传输地址。已生效的页和已进入的刷写状态不回滚。 |

## 内存、标定页和校验

传输地址（MTA）由 32 位地址和 8 位地址扩展组成。`SET_MTA` 只设置地址，不验证它是否可读写。应用必须在 `read_mem` 和 `write_mem` 回调中按方向、地址扩展和整个长度检查访问范围。资源锁不替代地址检查；例如锁定 CAL/PAG 不会阻止 `UPLOAD`。

```text
主站 → F6 00 00 00 00 00 01 00    SET_MTA，扩展 0，地址 0x00010000
从站 ← FF CC CC CC CC CC CC CC
主站 → F5 04 00 00 00 00 00 00    UPLOAD 4 字节
从站 ← FF 00 00 00 00 CC CC CC    示例初值为 0，下一地址为 0x00010004
```

| 命令 | 数据与地址规则 |
| --- | --- |
| `GET_ID` | 应答第 2 字节为 `1` 时，文本紧随 8 字节头。为 `0` 时，按头中给出的长度分次 `UPLOAD`；此时 MTA 指向内部只读数据，不是普通内存。 |
| `UPLOAD` / `SHORT_UPLOAD` | 单次上限为 `min(MXCP_MAX_UPLOAD, MAX_CTO - 1)`，经典 CAN 默认最多 7 字节，CAN FD 默认最多 63 字节。短命令自带地址。读取成功后 MTA 指向数据末尾的下一字节。 |
| `DOWNLOAD` / `DOWNLOAD_MAX` | 普通单包最多 `MAX_CTO - 2` 字节；满帧命令固定写 `MAX_CTO - 1` 字节。成功后推进 MTA。`SHORT_DOWNLOAD` 自带 8 字节头，经典 CAN 没有剩余数据空间。 |
| `BUILD_CHECKSUM` | 从 MTA 开始按最多 64 字节分段读取；当前实现成功或失败均恢复原 MTA。默认 `MXCP_CHECKSUM_TYPE=8`。大区间校验在调用线程内同步执行。 |
| `SET_CAL_PAGE` | `01` 选 ECU 页，`02` 选 XCP 页，`03` 同时选择。XCP 页由协议层记录，ECU 页由应用管理。未提供 `set_cal_page` 时不能切换 ECU 页。 |

调用 `mxcp_pag_translate()` 时，第 0 页的地址范围是映射入口，结果为当前 XCP 页基址加原偏移，保留输入地址扩展。它只换算首地址，不检查整个访问范围，也不会自动改写 Flash。若不同扩展使用相同数字地址，先由应用区分地址空间。示例中的 [locate()](../examples/common/app_xcp.c) 通过 `len <= region_len` 和 `offset <= region_len - len` 避免地址加法回绕。

## 动态 DAQ：从分配到收到第一帧

一个测量列表绑定一个事件通道。列表包含若干对象描述表（ODT），每个 ODT 对应一个 DTO，每个表项描述一段数据。这里的“动态”指主站在运行时组织列表，存储空间仍来自编译期确定的数组。

先查询 `GET_DAQ_PROCESSOR_INFO`、`GET_DAQ_RESOLUTION_INFO` 和 `GET_DAQ_EVENT_INFO`，确认资源已解锁。下面是 `host_demo` 里列表 0 的配置，省略命令尾部补零及普通正应答。两个变量各占 4 字节，经典 CAN 带 PID 时一帧放不下，故使用两个 ODT。

| 主站有效字节 | 操作 |
| --- | --- |
| `D6` → `D5 00 01 00` | `FREE_DAQ` 清除旧表，`ALLOC_DAQ` 分配 1 个列表。 |
| `D4 00 00 00 02` | `ALLOC_ODT` 为列表 0 分配 2 个 ODT。多列表时先完成所有 ODT 分配，再分配元素。 |
| `D3 00 00 00 00 01` → `D3 00 00 00 01 01` | `ALLOC_ODT_ENTRY` 为每个 ODT 各分配 1 个元素。 |
| `E2 00 00 00 00 00` → `E1 00 04 00 00 00 01 00` | `SET_DAQ_PTR` 指向 ODT 0 的元素 0，`WRITE_DAQ` 写入计数器地址 `0x00010000`。 |
| `E2 00 00 00 01 00` → `E1 00 04 00 04 00 01 00` | ODT 1 读取 `0x00010004` 的电压值。 |
| `E0 00 00 00 00 00 01 00` | `SET_DAQ_LIST_MODE` 绑定事件 0，分频为 1，不带时间戳。 |
| `DE 01 00 00` | `START_STOP_DAQ_LIST` 启动列表。正应答 `FF 00` 的第二字节是首 PID，主站应使用应答值。 |
| `DE 00 00 00` | 停止列表并释放 PID。修改表项前先停表，重新分配前再执行 `FREE_DAQ`。 |

多列表同步启动时，对每个列表先发 `START_STOP_DAQ_LIST` 模式 `2`，再发 `START_STOP_SYNCH` 模式 `1`。后者模式 `0` 停止全部，模式 `2` 停止选中的列表。不要把 `START_STOP_SYNCH` 和会话的 `SYNCH` 混用。

示例第三次触发 `mxcp_event(0)` 时收到以下两帧。PID 后是应用内存的原始字节，`MXCP_WIRE_BIG_ENDIAN` 不会把这些字节按变量类型转换。

```text
00 03 00 00 00 CC CC CC    PID 0，计数器 3
01 00 00 80 3F CC CC CC    PID 1，示例平台的 float 1.0
```

**PID 配置。** `MXCP_ENABLE_DAQ_PID_OFF=0` 时，`GET_DAQ_PROCESSOR_INFO` 不报告无 PID 能力，`SET_DAQ_LIST_MODE` 请求 `0x20` 返回 `FE 22`。`MXCP_DAQ_PID_OFF` 是报文掩码，不是开关。

**帧容量。** 可用元素字节数为 `min(MAX_DTO, MXCP_DAQ_FRAME_MAX) - PID 字节数 - 时间戳字节数`。只有列表的第一个 ODT 携带时间戳。经典 CAN 默认 PID 占 1 字节，启用 4 字节时间戳后首帧只能放 3 字节，示例的计数器需要换到后续 ODT 或改用 CAN FD。分频为 `N` 时，第 `N` 次事件首次采样；事件表的周期描述不会启动定时器。

**发送忙。** 驱动返回忙时，测量帧按先进先出顺序暂存。队列非空时新样本排在旧样本之后，`mxcp_main_function()` 从队头重试，遇忙停止。停止单个列表时丢弃其未发送的帧，保留其他列表的顺序。队列满时丢弃新帧；若启用 `MXCP_DAQ_OVERLOAD_PID` 且报文带 PID，下一次成功保留的该列表测量帧用 PID 最高位提示丢帧。队列长度为 0 时不重试。

**激励方向。** STIM 列表要同时满足 DAQ 与 STIM 的资源权限，不能关闭 PID。默认 `MXCP_STIM_QUEUE=4`，同一 ODT 在事件前重复到达时只保留最后一次数据。触发关联事件才调用 `write_mem`，停止列表会丢弃暂存数据。设为 0 时改为收到即写；暂存区满时新 ODT 的数据会丢失。测量读取失败时该元素填零，激励写失败没有逐帧错误应答，也不会回滚已写入的元素。

**诊断。** 协议任务调用 `mxcp_daq_stats()` 读取累计值。`daq_read_errors` 和 `stim_write_errors` 按失败元素计数，`daq_tx_dropped` 统计发送忙且不能排队的帧，`stim_overwritten` 统计同一 ODT 的暂存覆盖，`stim_dropped` 统计暂存区满。计数饱和于 `UINT32_MAX`，断开和 `FREE_DAQ` 保留，重新初始化协议层清零。它们不包含[跨核队列](multicore.md)拒收的消息。

## 刷写、块传输与异步完成

刷写前停止 DAQ，确认 PGM 可用且已授权。示例顺序为 `PROGRAM_START` → `SET_MTA` → `PROGRAM_CLEAR` → `PROGRAM` 或 `PROGRAM_MAX` → `PROGRAM_PREPARE` → `PROGRAM_RESET`。这描述的是当前回调约定，具体擦除粒度、写入对齐、刷写校验和上电恢复由板层负责。`PROGRAM_RESET` 先应答再调用结束回调并断开；下一次操作要重新连接。

`MXCP_ENABLE_MASTER_BLOCK_MODE` 默认关闭。开启时，`DOWNLOAD` 或 `PROGRAM` 的首包长度超过 `MAX_CTO - 2` 就开始接收块。首包给出总字节数，后续分别用 `DOWNLOAD_NEXT` 或 `PROGRAM_NEXT`。本实现按实际可用字节、非零的续包长度和剩余总量取最小值，防止末包填充被写入。收满后才回正应答。混用两类续包会中止该块；已经交给应用的内容不会回滚。`MAX_BS` 是报告给主站的包数参数，不是事务缓冲区大小；此实现没有整块缓存，也不支持从站块上传。

| 时机 | 协议层 | 应用责任 |
| --- | --- | --- |
| 允许异步的回调返回 `MXCP_PENDING` | 发 `FD 05`（`EV_CMD_PENDING`），保留待发应答。关闭异步功能时改回 `FE 31`，不进入等待。 | 在回调返回前复制需要保留的数据；不要保存接收帧指针。块传输中间包必须同步接收。 |
| 等待中 | `GET_STATUS` 可查询，重复 `CONNECT` 不覆盖应答，`SYNCH` 可取消；普通命令返回 `FE 10`。 | 发起回调内保存 `mxcp_cmd_token()`，完成后由协议任务调用 `mxcp_cmd_done_checked(token, err)`，或由工作核投递 `mxcp_post_done()`。 |
| 成功完成 | 发原命令的正应答。按操作提交页号、段模式、刷写启动状态，或将 `PROGRAM` / `PROGRAM_MAX` 的 MTA 推进实际长度。 | 确认底层操作确实完成后才报告 `MXCP_OK`。 |
| 失败或取消 | 清除保存请求位与未提交状态。异步写失败不推进 MTA；`SYNCH` 则重置 MTA。 | 协议取消不能撤销物理写入。重新写之前核实 Flash 内容并重新定位地址。 |

`mxcp_cmd_done_checked()` 接受当前等待中的编号和最终结果时返回 1。编号为零、过期、重复或结果仍是 `MXCP_PENDING` 时返回 0，不改变当前命令。兼容入口 `mxcp_cmd_done(err)` 无法核对作业身份，只适用于应用能排除迟到通知的场合。`read_mem`、`write_mem` 和 DAQ 采样需要同步返回；不要在回调里重入协议栈。

## 可选的等待超时

`MXCP_CMD_TIMEOUT_MS` 控制异步命令的最长等待，`MXCP_BLOCK_TIMEOUT_MS` 控制相邻块分包的最长间隔。两者默认均为 0，关闭时不分配计时字段。它们是本库的可选恢复策略，不是主站超时参数。先按项目存储耗时、调度抖动和主站配置确定阈值。

启用后由唯一协议任务在处理本轮的新帧、完成通知和调度队列之前调用一次 `mxcp_advance_time(elapsed_ms)`。使用两次调用间的实际毫秒差值，不传绝对时钟。`mxcp_main_function()` 和 `mxcp_dispatch_run()` 不自动推进时钟。以任务采样时刻为判定边界，到期与完成同周期时先执行超时。调用间隔决定计时精度，任务停转期间不会自动恢复。

| 返回值 | 行为 |
| --- | --- |
| `MXCP_TIMEOUT_NONE` | 未超时。查询状态和重复连接不延长异步等待，成功接收的中间包会重新计时。 |
| `MXCP_TIMEOUT_COMMAND` | 按失败路径清除待提交状态和命令编号，返回 `FE 31`。旧编号随后不可提交，异步写不推进 MTA。 |
| `MXCP_TIMEOUT_BLOCK` | 结束当前块，返回 `FE 29`。迟到的 `DOWNLOAD_NEXT` 或 `PROGRAM_NEXT` 不写入。已成功写入的前缀和已推进的地址不会回滚。 |

超时只结束协议等待，不会复位 ECU、取消 Flash 作业或解除已进入的刷写模式。应用应在发起作业时保存编号，超时时隔离相应作业；未确认硬件空闲前必须拒绝冲突操作。块续包不携带作业编号，重新开块前需排空旧帧、重新同步并设置地址。该接口不处理空闲连接和 CAN 总线故障。

## CAN 发现与路由

经典 CAN 接收 1 至 8 字节；CAN FD 还接受 12、16、20、24、32、48、64 字节。驱动传入实际字节数而非 DLC 编码。发送的 FD 长帧补齐到合法长度；`pad_to_8` 控制 8 字节以内的填充。`MXCP_CAN_FRAME_MAX` 默认 64，仅接经典 CAN 的工程设为 8 后，初始化会拒绝 FD 配置。

**应答重试。** `can_send` 返回 0 表示已复制或发送整帧，非零表示未接收。不能先入驱动队列再返回忙。命令应答、错误、事件和服务请求按发送顺序进入独立的 CTO 队列，默认 `MXCP_CAN_CTO_QUEUE=2`。异步等待期间为最终结果保留一格。新 CTO 无处可放时不覆盖旧帧。关闭异步与刷写后可以设为 1；设为 0 时驱动必须保证接收。广播发现例外，忙时不推进握手，等待主站重发。

**接收节流。** 同一协议任务取每一帧之前检查 `mxcp_can_tx_pending()`。非零时把下一帧留在驱动队列中，周期调用 `mxcp_main_function()`；只想先重试 CTO 时调用 `mxcp_can_flush_cto()`。遇忙立即结束本轮重试，DAQ 不越过待发 CTO。此时直接送入的主站帧不会执行，包括 STIM。`mxcp_can_stats()` 返回 `depth`、`high_water`、`cto_busy`（驱动返回忙次数）、`cto_dropped`（无法缓存的新 CTO）和 `rx_blocked`（未执行的主站帧）。`mxcp_can_init()` 清空积压和统计，普通断开不清空待发应答。

**复位时序。** `PROGRAM_RESET` 的正应答在会话结束事件之前提交。`pgm_reset` 回调只能安排复位。队列为空仅表示已交给驱动，板层还要等待实际发送确认。长时间发送忙需要板层监控、记录并决定是否重新初始化；不得无限阻塞任务。

`GET_SLAVE_ID` 要先启用广播并配置接收过滤器。在 `broadcast_id` 上发模式 `0` 等待回显，再发模式 `1` 等待反显。应答从 `slave_id` 发出，携带固定小端的 `master_id`，bit 31 表示扩展标识符。`GET_DAQ_ID` 可查询列表当前路由；`SET_DAQ_ID` 只改停止状态、允许改 ID 的测量列表。STIM 始终从 `master_id` 接收。

## 对照资料与验证边界

两本 Vector 参考书用来核对通信模型、命令分组、动态配置与应用时序。下表给出用户本地 PDF 的章节号，便于对照，仓库不复制原书。书的版本号不代表固件实现的协议版本。

| 主题 | `XCP_Book_V1.5_EN.pdf` | `XCP_ReferenceBook_V3.0_EN.pdf` |
| --- | --- | --- |
| 报文、命令和应答 | §1.2、§1.3 | §1.1、§1.2 |
| 轮询、DAQ、STIM 与寻址 | §1.4.1–1.4.4 | §1.3.1–1.3.4 |
| CAN、CAN FD | §1.6.1–1.6.2 | §1.4.1–1.4.2 |
| 分页、刷写、能力查询和块传输 | §1.7.1–1.7.5 | §1.5.1–1.5.5 |
| 掉电恢复、授权、A2L 与固件一致性 | §1.7.6–1.7.7、§2.3 | §1.5.6–1.5.7、§2.3 |

默认协议层版本字段为 1.1。当前只提供 MCU 从站和 CAN / CAN FD 适配，不提供静态 DAQ、自动掉电续测、A2L 生成、Ethernet 或完整主站。`SET_REQUEST` 的保存通知不等于已经实现持久化。`WRITE_DAQ` 会记录位偏移，但采样和激励按整字节搬运，不支持位级映射。

主机测试覆盖本库约定，不能替代[正式 ASAM 规范](https://www.asam.net/standards/detail/mcd-1-xcp/)逐项核对和实车验证。重点待核对项包括块续包长度与错误恢复、分页命令的模式和字段、时间同步扩展、真实总线拥塞下的 STIM 时序，以及目标 Flash 的编程序列。
