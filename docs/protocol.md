# 协议覆盖与核对

mxcp 实现 MCU 端 XCP 从站，入口在 `include/mxcp/`，协议源码在 `src/`，板级和主机示例在 `examples/`，工具链临界区在 `port/`。当前版本包含通用命令、内存传输、PAG、动态 DAQ、STIM、PGM、Seed & Key、异步应答和用户命令。静态 DAQ、A2L 生成、Ethernet 和主站协议属于当前库范围以外的工作。

## 会话与 CAN 报文

| 项目 | 实现规则 |
| --- | --- |
| 会话 | `CONNECT` 必须带模式字节。已连接时再次收到 `CONNECT` 返回连接参数并保留原有会话状态、资源保护和待完成命令。CAN 断开期间接受 `CONNECT` 和配置过的广播发现。 |
| 发现 | `GET_SLAVE_ID` 在 `CAN_ID_BROADCAST` 上用模式 `0` 回显，然后用模式 `1` 反显。响应从 `CAN_ID_SLAVE` 发出，负载包含 Intel 字节序编码的 `CAN_ID_MASTER`，bit 31 表示扩展标识符。 |
| DAQ 路由 | `GET_DAQ_ID` 应答包含 `CAN_ID_FIXED`、保留字段和当前 DTO CAN ID。`SET_DAQ_ID` 为停止状态的已分配测量列表设置有效 CAN ID，可单独选择其 IDE。STIM 仍使用命令 ID，并以固定 ID 返回。 |
| 帧长度 | 经典 CAN 接收长度为 1 至 8 字节。CAN FD 接收长度还允许 12、16、20、24、32、48、64 字节。发送的 FD 长帧始终补到合法帧长。 |

连接行为依据协议层规范 1.1 §1.6.1 的 CONNECT 描述。CAN 发现和 DAQ 路由依据 CAN 传输层 1.1 §2.1–2.3。用户提供的 Vector 技术书用于核对命令分类、传输概念和时序。[协议层报文定义](https://www.scribd.com/document/485213044/ASAM-XCP-Part2-Protocol-Layer-Specification-V1-1-0) · [CAN 传输层报文定义](https://www.scribd.com/document/795014321/ASAM-XCP-Part3-Transport-Layer-Specification-XCPonCAN-V1-1-0)

## 验证范围

主机测试用模拟 CAN 和内存逐字节检查应答，并覆盖经典 CAN 和 CAN FD、大小端、DAQ 路由、资源锁、标定页和刷写序列。集成示例使用实际工具链交叉编译，板卡和真实主站的联调仍待执行。ASAM 1.5 的完整一致性核对需使用对应版本的正式全文。尤其需要复核块传输最后一帧、DAQ 溢出和时钟扩展、STIM 时序以及编程模式下的服务组合。[ASAM 规范与公开目录](https://www.asam.net/standards/detail/mcd-1-xcp/)
