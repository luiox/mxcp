# mxcp

ECU 侧的 XCP 从站协议栈，实现 ASAM MCD-1 XCP 的协议层和 XCP on CAN 传输层。用 C11 写成，不分配动态内存，不依赖操作系统，一个 ECU 一个实例。每个功能都能用编译宏裁掉，目前只带 CAN 和 CAN FD 传输层。

## 目前进度

已经做过的验证：

(1) Windows 上用 MSVC 编译，主机单元测试在 Debug 和 Release 下全部通过，编译零警告。测试用假的传输层和假的存储器，逐字节核对协议栈的回复。

(2) 主机演示程序用假的 CAN 总线和假的 Flash，按上位机的操作顺序把连接、读写、标定页、测量、刷写走了一遍，结果全部符合预期。

(3) 用 TriCore GCC 11（AURIX Development Studio 自带）和 Arm GNU Toolchain 12 的 arm-none-eabi-gcc 交叉编译过全部源文件，编译零警告，目标分别是 AURIX TC3xx 和 Cortex-R5。

(4) 用 TASKING VX-toolset for TriCore 6.3r1 编译过全部源文件，没有诊断信息。

还没做的：

(1) 没有上过真实的 ECU。交叉编译只编出静态库，没有链接，也没有和 CANape、INCA 这类上位机联调过。

(2) HighTec 的 TriCore 编译器没有编译过，手头没有它的许可证。

(3) 手头没有 ASAM MCD-1 XCP 的规范原文，报文格式是对照公开资料写的，见“规范对齐”一节。

## 功能

| 功能块 | 内容 |
|---|---|
| 连接和通用命令 | CONNECT、DISCONNECT、GET_STATUS、SYNCH、GET_ID、SET_REQUEST、GET_COMM_MODE_INFO、GET_VERSION |
| 存储器访问 | SET_MTA、UPLOAD、SHORT_UPLOAD、DOWNLOAD、DOWNLOAD_NEXT、DOWNLOAD_MAX、SHORT_DOWNLOAD、MODIFY_BITS、BUILD_CHECKSUM（CRC 校验） |
| 资源保护 | GET_SEED、UNLOCK。种子和密钥的算法由应用提供 |
| 标定页（PAG） | SET_CAL_PAGE、GET_CAL_PAGE、COPY_CAL_PAGE、GET_PAG_PROCESSOR_INFO、GET_SEGMENT_INFO、GET_PAGE_INFO、SET_SEGMENT_MODE、GET_SEGMENT_MODE。换页时地址怎么对应由协议栈完成，应用只管切换当前页 |
| 动态测量（DAQ） | ALLOC_DAQ、ALLOC_ODT、ALLOC_ODT_ENTRY、SET_DAQ_PTR、WRITE_DAQ、WRITE_DAQ_MULTIPLE、READ_DAQ、SET_DAQ_LIST_MODE、GET_DAQ_LIST_MODE、START_STOP_DAQ_LIST、START_STOP_SYNCH、CLEAR_DAQ_LIST、FREE_DAQ、GET_DAQ_PROCESSOR_INFO、GET_DAQ_RESOLUTION_INFO、GET_DAQ_LIST_INFO、GET_DAQ_EVENT_INFO、GET_DAQ_CLOCK。支持时间戳、分频、发送队列和丢帧指示 |
| 激励（STIM） | 把测量列表的方向设成激励就是激励列表。上位机发来的数据先放进暂存区，等事件触发才写进存储器 |
| 刷写（PGM） | PROGRAM_START、PROGRAM_CLEAR、PROGRAM、PROGRAM_NEXT、PROGRAM_MAX、PROGRAM_PREPARE、PROGRAM_RESET、GET_PGM_PROCESSOR_INFO、GET_SECTOR_INFO。擦除和编程由应用实现，耗时长的操作可以异步做 |
| 主机块模式 | DOWNLOAD_NEXT、PROGRAM_NEXT 连续发送，最后一条才回复 |
| 耗时命令异步执行 | 应用回调告诉协议栈还没做完时，协议栈先回 EV_CMD_PENDING 事件，应用做完后调用 `mxcp_cmd_done()`，协议栈再发真正的回复 |
| 用户自定义命令 | USER_CMD，处理函数由应用提供 |
| CAN 和 CAN FD 传输层 | GET_SLAVE_ID、GET_DAQ_ID、SET_DAQ_ID，发送帧补齐，发送忙时测量帧先进队列 |

不支持静态测量列表。仓库里也没有生成 A2L 文件的工具，A2L 要另外准备。

## 目录

```
mxcp
├── include/mxcp    对外头文件。mxcp.h 是协议层接口，mxcp_can.h 是 CAN 传输层接口，mxcp_cfg.h 是裁剪配置，mxcp_def.h 是命令码和常量
├── src             协议栈源码
├── port            移植层，目前有 AURIX TC3xx 和 Cortex-R5 的临界区实现
├── examples        应用层示例
│   ├── common      app_xcp.c 把协议栈接到应用上，board.h 是应用要实现的硬件接口
│   ├── host_demo   主机上能跑的演示
│   └── target      目标板上把协议栈挂到任务和中断上的写法
└── tests           主机单元测试
```

## 编译和测试

需要 xmake 和 MSVC，其他的主机编译器没有试过。

```sh
xmake f -p windows -a x64 -m debug -c
xmake build -r
xmake run test_mxcp       # 默认配置
xmake run test_mxcp_be    # 报文里的多字节整数用大端
xmake run test_mxcp_block # 主机块模式
xmake run test_mxcp_min   # 裁到只剩存储器访问和种子密钥
xmake run test_mxcp_port  # 临界区用测试里的模拟实现，检查进出临界区后中断状态有没有恢复
xmake run host_demo       # 主机演示，扮演上位机把协议栈走一遍
```

`-m debug` 换成 `-m release` 就是 Release。xmake 会记住上一次的配置，从交叉编译切回来时要把 `-p windows -a x64` 和 `-c` 一起带上。每个测试程序最后一行打印检查项的数量和失败的数量。

## 交叉编译

用 xmake 自带的 cross 工具链，`--cross` 是编译器文件名的前缀，`--sdk` 填包含 bin 目录的那一层。

```sh
# AURIX TC3xx，用 AURIX Development Studio 自带的 GCC。-mcpu 的取值按芯片改
xmake f -p cross --cross=tricore-elf- --sdk=<tricore-gcc 目录> --cflags=-mcpu=tc33xx --mxcp_port=aurix_tc3xx -c
xmake build -r -g lib       # 五个库变体
xmake build xcp_integration # 示例的应用层，连同移植层一起编

# Cortex-R5，用 Arm GNU Toolchain
xmake f -p cross --cross=arm-none-eabi- --sdk=<工具链目录> --cflags=-mcpu=cortex-r5 --mxcp_port=cortex_r5 -c
xmake build -r -g lib
xmake build xcp_integration
```

只编出静态库和目标文件，链接脚本和启动代码要用自己工程里的。TASKING 的编译器 xmake 没有现成的支持，可以直接用命令行编：

```sh
ctc --core=tc1.6.2 --iso=11 -O2 -DMXCP_PORT_AURIX_TC3XX -Iinclude -Iport -o out/mxcp_core.o src/mxcp_core.c
```

## 配置

配置项都在 `include/mxcp/mxcp_cfg.h` 里，有默认值，可以用编译宏覆盖。要改的多的话，写一个自己的头文件把宏写进去，再定义 `MXCP_USER_CONFIG` 指向它。协议栈和使用它的应用必须看到同一份配置。

| 宏 | 默认值 | 说明 |
|---|---|---|
| MXCP_ENABLE_PAG、MXCP_ENABLE_DAQ、MXCP_ENABLE_STIM、MXCP_ENABLE_PGM | 1 | 功能开关，0 表示不编入 |
| MXCP_ENABLE_CHECKSUM | 1 | BUILD_CHECKSUM 命令 |
| MXCP_ENABLE_SEED_KEY | 1 | GET_SEED 和 UNLOCK |
| MXCP_ENABLE_USER_CMD | 1 | 用户自定义命令 |
| MXCP_ENABLE_MASTER_BLOCK_MODE | 0 | 主机块模式 |
| MXCP_ENABLE_CMD_PENDING | 1 | 耗时命令异步执行 |
| MXCP_DAQ_MAX_LISTS、MXCP_DAQ_MAX_ODTS、MXCP_DAQ_MAX_ENTRIES | 16、64、255 | 测量列表、ODT、元素的容量 |
| MXCP_DAQ_TX_QUEUE | 8 | 发送队列能缓存的帧数，0 表示发送忙时直接丢弃 |
| MXCP_DAQ_TIMESTAMP_SIZE | 4 | 时间戳的字节数，0 表示不带时间戳 |
| MXCP_DAQ_TIMESTAMP_UNIT | 3 | 时间戳的单位，3 是微秒 |
| MXCP_STIM_QUEUE | 4 | 激励暂存区的个数，0 表示收到就写进存储器 |
| MXCP_WIRE_BIG_ENDIAN | 0 | 报文里多字节整数的字节序，要和 CPU 一致 |
| MXCP_PAG_MAX_SEGMENTS | 16 | 标定段数量的上限 |
| MXCP_SEED_KEY_MAX_LEN | 16 | 种子和密钥的最大长度 |
| MXCP_DIRECT_MEMORY_ACCESS | 1 | 应用没有给存储器访问回调时，协议栈直接按地址访问 |

## 移植

(1) 临界区。协议栈修改测量列表的状态、发送队列和激励暂存区时会进临界区。AURIX TC3xx 和 Cortex-R5 有现成的实现，编译时定义 `MXCP_PORT_AURIX_TC3XX` 或 `MXCP_PORT_CORTEX_R5`，用 xmake 时是 `--mxcp_port=aurix_tc3xx` 或 `--mxcp_port=cortex_r5`。别的平台在自己的配置头里定义三个宏：`mxcp_critical_t` 是保存进入前状态的类型，`MXCP_CRITICAL_ENTER(state)` 保存状态并关中断，`MXCP_CRITICAL_LEAVE(state)` 恢复保存的状态。只有任务调用协议栈、没有中断同时访问时，用默认的空实现就够。

(2) 硬件接口。按 `examples/common/board.h` 实现发 CAN 帧、擦 Flash、写 Flash、保存标定数据这几个函数。

(3) 应用回调。在 `mxcp_callbacks_t` 里填存储器访问、时间戳、种子密钥、标定页、刷写的回调，不需要的填 NULL。

(4) 调用时机。写法见 `examples/target/xcp_integration.c`，各函数放在哪里见下表。

| 函数 | 放在哪里 | 说明 |
|---|---|---|
| 初始化 | 启动时调用一次 | 示例里是 `AppXcp_Startup()` |
| 接收函数 | 任务或接收中断，只能有一个地方调用 | 每收到一帧 CAN 调用一次，示例里是 `AppXcp_CanRxIndication()` |
| `mxcp_main_function()` | 周期任务 | 把发送队列里的测量帧发出去 |
| `mxcp_event()` | 需要测量的时刻，可以放在中断里 | 参数是事件通道表的下标 |
| `mxcp_cmd_done()` | 任务 | 不要在中断里调用，也不要和接收函数同时调用 |

示例里上位机命令帧的 CAN ID 是 0x7E1，从站回复和测量帧用 0x7E2，按工程的通信矩阵改。

## 规范对齐

手头没有 ASAM MCD-1 XCP 的规范原文。实现时对照的是三样公开资料：Vector 的 XCP Reference Book 和 XCP Book，看协议概念、命令含义和状态机；Wireshark 的 XCP 解剖器源码 packet-xcp.c，看各个命令的请求和回复格式；Vector XCPbasic、XCPlite 和 OpenAUTOSAR Xcp 的源码，看报文格式、错误码表和动态测量配置的顺序。

下面这些地方没能对照规范原文，是按理解写的，联调时要留意：MODIFY_BITS 的位操作语义；主机块模式的细节，比如最后一条命令里补齐的字节不算数据；XCP on CAN 传输层命令 GET_SLAVE_ID、GET_DAQ_ID、SET_DAQ_ID 的回复格式；EV_DAQ_OVERLOAD 事件包的布局；TIMESTAMP_TICKS 是不是要按 BCD 码填；STIM 事件请求帧的格式；刷写期间哪些命令允许。

## 许可

Apache License 2.0，见 LICENSE。
