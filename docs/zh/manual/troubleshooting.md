# 问题定位

HIXL 的问题大多可以按"环境 → 设备与网络 → 初始化 → 内存 → 建链 → 传输 → 释放"的顺序定位。先确认下层正常，再看上层，通常比直接猜接口参数更快。

## 先问三个问题

1. 是所有场景都失败，还是只有某个方向、某个框架或某台机器失败？
2. 失败发生在初始化、建链、传输还是释放阶段？
3. 换回最小样例（例如 `hixl_example_quickstart`）能否复现？

这三个问题的答案通常会直接把范围缩小到某一层。

## 先收集这些信息

排查前先准备以下材料，能显著缩短定位时间：

| 信息 | 获取方式 |
| --- | --- |
| 芯片型号和数量 | `npu-smi info` |
| CANN 版本 | 查看 CANN 安装目录或版本文件 |
| HDK、驱动版本 | `npu-smi info` 或驱动安装信息 |
| 设备 IP | `hccn_tool -i <id> -ip -g`、`hccn_tool -i <id> -vnic -g` |
| 连通性 | `hccn_tool -i <id> -ping -g address <peer_ip>` |
| TLS 状态 | `hccn_tool -i <id> -tls -g` |
| 环境变量 | `env`，重点看 `HCCL_*` 和 `ASCEND_*` |
| 返回码 | 打印接口返回值和 `aclGetRecentErrMsg()` |
| 日志 | Host 日志、Device 日志、业务日志 |

建议同时准备一个最小复现用例，例如 `hixl_example_quickstart` 或 `examples` 中与你的场景最接近的样例。能复现问题的最小用例，比完整业务日志更容易定位。

## 分层排查

### 第 1 层：环境和版本

- 是否执行了 `source /usr/local/Ascend/cann/set_env.sh`，或加载了实际安装路径下的环境变量。
- CANN 版本是否满足 HIXL 要求。构建依赖 CANN 9.1.0 及以上（以对应分支 `version.cmake` 为准），运行依赖 8.5 及以上。
- 使用的 HIXL 库、头文件、Python 包是否来自同一版本。
- 容器内是否能访问设备，`/dev/davinci*` 是否可见。
- 容器内是否能访问 `hccn_tool`，`/etc/hccn.conf` 是否已映射。

### 第 2 层：设备和网络

按顺序检查：

1. 设备是否被占用：`npu-smi info`。
2. 设备 IP 是否正确：`hccn_tool -i <id> -ip -g`。
3. 两张卡是否互通：`hccn_tool -i <a> -ping -g address <ip_b>`。
4. TLS 是否一致：`hccn_tool -i <id> -tls -g`。
5. MTU 是否一致：异构场景下收发双方 MTU 必须相同。
6. A3 是否选错 die：同一张卡的两个 die 默认不互通；如需使用需要先配通路由。

如果 `hccn_tool` 不存在，优先检查容器创建时是否映射了驱动工具。可以将 `/usr/local/Ascend/driver/tools/hccn_tool` 软链到 `/usr/bin/hccn_tool`，或把工具目录加入 `PATH`。

### 第 3 层：初始化

- `local_engine` 是否在参与建链的范围内唯一。多实例场景不要使用回环 IP，容易冲突。
- 需要作为 Server 的一端，端口是否大于 0，端口是否已被占用。
- `options` 是否为合法 JSON，字段名和取值是否在支持范围内。
- 所选协议和特性是否被当前芯片支持，例如 FabricMem 仅支持超节点内的 Atlas A3 系列产品和 Ascend 950PR&950DT 系列产品，Ascend 950PR&950DT 不支持 HCCS。
- 是否在 `Initialize` 之前调用了其他接口。

### 第 4 层：内存注册

- 地址和长度是否合法，地址是否对齐。
- `MemType` 是否和实际内存类型一致。
- 需要远端访问的内存是否在两端都完成了注册。
- 注册数量是否过多。建议单个 HIXL 实例不超过 4K 个注册项。
- Device RoCE（`roce:device`）：Host 内存推荐 `aclrtMallocHost`，性能最优。
- Host RoCE（`roce:host`，Ascend 950PR&950DT）：不要注册 `aclrtMallocHost` 或 VMM 接口申请的 Host 内存，改用 `malloc` 或 pin 大页；其他方式不限制。
- A3 FabricMem 在 HDK 25.5 上必须使用 `AdxlEngine::MallocMem`；HDK 26+ 可用 `aclrtMallocHost`/`aclrtFreeHost` 或 ACL VMM 接口。
- D2D HCCS 场景首地址是否按 2 MB 对齐。
- Host 内存是否分配在 NPU 亲和的 NUMA 节点。

### 第 5 层：建链

- 对端是否已 `Initialize` 并完成内存注册。
- `remote_engine` 是否和对端一致。
- IP 和端口是否可达，是否有防火墙或安全组拦截。
- Server 是否真的在侦听，端口是否被其他进程占用。可以用 `ss -lntp | grep <port>` 或 `netstat -lntp | grep <port>` 检查。
- 超时时间是否过短，跨机场景建议适当增大。
- 建链数量是否超过链路数上限。
- 容器内是否映射了 `hccn.conf` 或配置了 `hccn_tool` 路径。

### 第 6 层：传输

- 是否已建链，或是否开启了链路池、`AutoConnect`。
- 传输方向是否被当前链路支持。例如 A2 的 HCCS 只支持 D2D。
- 本地和远端地址是否都在各自进程中注册过。
- 批量传输中所有 `op_desc` 的传输类型是否一致。
- 内存类型、地址对齐和链路是否匹配，例如 HCCS 需要 2 MB 对齐；Device RoCE 推荐 `aclrtMallocHost`，Host RoCE 推荐 pin 大页。
- 超时时间是否足够，数据量较大时默认 1000 ms 可能不够。
- 是否触发了 Stream 资源耗尽，可以等待资源释放或降低并发。

### 第 7 层：释放

- 是否先断链再解注册。
- Server 是否在所有 Client 断链后才退出。
- 是否存在并发调用 `Finalize` 或与其他接口并发调用。
- 异常退出路径是否遗漏了释放，导致下一次运行资源不足。

## 错误码速查

### HIXL 返回码

| 错误码 | 含义 | 处理方向 |
| --- | --- | --- |
| `SUCCESS`（0） | 成功 | 无需处理 |
| `PARAM_INVALID`（103900） | 参数错误 | 检查地址、长度、类型、options 和接口调用顺序 |
| `TIMEOUT`（103901） | 处理超时 | 检查链路和网络，适当增大超时，保留现场日志 |
| `NOT_CONNECTED`（103902） | 没有建链 | 先 `Connect`，或确认链路池已开启且链路可用 |
| `ALREADY_CONNECTED`（103903） | 重复建链 | 避免重复 `Connect`，复用已有链路 |
| `NOTIFY_FAILED`（103904） | 通知失败 | 预留错误码，当前一般不会返回 |
| `UNSUPPORTED`（103905） | 不支持的参数或接口 | 检查芯片、协议、选项组合是否支持 |
| `FAILED`（503900） | 通用失败 | 收集 Host/Device 日志和返回码上下文 |
| `RESOURCE_EXHAUSTED`（203900） | 资源耗尽 | 当前主要是 Stream 资源，降低并发或等待释放 |

## 日志和环境变量

| 变量 | 作用 |
| --- | --- |
| `ASCEND_SLOG_PRINT_TO_STDOUT` | 将日志输出到标准输出，便于容器内采集 |
| `HCCL_INTRA_ROCE_ENABLE` | 控制 Server 内是否走 RoCE 环路；样例中常用 `1` 选择 RDMA |
| `HCCL_RDMA_TC` / `HCCL_RDMA_SL` | RoCE 的 traffic class 和 service level |
| `HCCL_RDMA_RETRY_CNT` / `HCCL_RDMA_TIMEOUT` | RDMA 重试次数和超时，需结合网络质量设置 |
| `HCCL_CONNECT_TIMEOUT` | HCCL 建链总超时时间，默认 120 s |
| `HCCL_INTRA_PCIE_ENABLE` | 控制 PCIe 环路，不要和 `HCCL_INTRA_ROCE_ENABLE` 同时关闭 |

日志级别等开关请参考 CANN 日志文档。生产环境不要长期打开高频 INFO/DEBUG 日志，避免影响性能。

## 常见现象对照

| 现象 | 可能原因 | 处理方向 |
| --- | --- | --- |
| `hccn_tool: command not found` | 容器未映射驱动工具 | 软链或加入 `PATH` |
| ping 不通 | 链路、路由、TLS 或 MTU 不一致 | 逐项检查网络配置 |
| `Connect` 超时 | Server 未侦听、IP/端口错误、防火墙 | 确认侦听端口和可达性 |
| 传输返回 `NOT_CONNECTED` | 未建链或链路被清理 | 先建链，或检查链路池 |
| `RegisterMem` 返回参数错误 | 地址/长度非法、类型不匹配、未对齐 | 检查内存描述和对齐 |
| 返回 `RESOURCE_EXHAUSTED` | Stream 资源耗尽 | 降低并发或等待资源释放 |
| A2 HCCS 建链失败 | 首地址未按 2 MB 对齐，或使用了 Host 内存 | 调整对齐和内存类型 |
| Device RoCE 建链失败 | Host 内存不是 `aclrtMallocHost`，或 MTU/TLS 不一致 | Device RoCE 推荐 `aclrtMallocHost`；检查 MTU/TLS |
| Host RoCE 建链失败 | 使用了 `aclrtMallocHost` 或 VMM 接口申请的内存，或 MTU/TLS 不一致 | 改用 `malloc`/pin 大页；检查 MTU/TLS |
| A3 FabricMem 建链失败 | HDK 25.5 未用 `AdxlEngine::MallocMem`，或版本/灵衢不满足 | 按版本表检查，低版本用 MallocMem |
| A3 上两卡不通 | 选到了同一张卡的两个 die，默认不通 | 更换 device，或先配通两个 die 的路由 |
| Mooncake 非 D2D 失败 | 未开启 RoCE 或 FabricMem | 设置 `HCCL_INTRA_ROCE_ENABLE=1` 或 `ASCEND_ENABLE_USE_FABRIC_MEM=1` |
| `Initialize` 失败 | options 非法、资源不足或环境不满足 | 检查 options、版本和设备状态 |
| Mooncake master 连不上 | master 地址、端口或 metadata 配置错误 | 检查 `master_server_address`、`metadata_server` 和网络 |
| 存储节点 DDR 注册失败 | 容器权限不足、大页未预留、memlock 受限 | 使用特权容器或 `IPC_LOCK`/`SYS_RESOURCE`，预留大页，检查 `ulimit -l` |
| 计算节点也贡献了内存 | standalone 模式下 `global_segment_size` 未设为 0 | 计算节点设为 0，由存储节点提供 DDR |
| vLLM HIXL Connector 导入失败 | 未带 `--experimental` 构建，或 P/D 的 `PYTHONPATH` 不一致 | 重新构建安装，P/D 使用同一份实现 |
| SGLang 连接 Mooncake 失败 | `protocol`、master 地址或 standalone client 地址错误 | 检查 Mooncake 配置和网络 |
| 池化带宽低 | Host 路径、跨 NUMA、A2 HCCS 不支持 Host 方向 | 设置 NUMA 亲和；A3 评估 FabricMem；A2 使用 RoCE |

## 生态接入问题

| 现象 | 优先检查 |
| --- | --- |
| Mooncake 启动失败 | `protocol` 是否为 `ascend`，`/etc/hccn.conf` 是否映射，驱动和 CANN 是否正常 |
| Mooncake 存储节点无法注册 DDR | 容器是否具备特权或足够能力，大页是否预留，`ulimit -l` 是否足够 |
| 计算节点内存被池化占用 | standalone 模式下 `global_segment_size` 是否设为 0 |
| vLLM-Ascend / SGLang 找不到 HIXL | Mooncake 是否带 `USE_ASCEND_DIRECT=ON` 编译，HIXL 库是否在 `LD_LIBRARY_PATH` |
| vLLM HIXL Connector 加载失败 | 是否执行 `bash build.sh --experimental`，P/D 两侧 `PYTHONPATH` 是否一致 |
| SGLang standalone 存储连接失败 | `standalone_storage` 和 `client_server_address` 是否与 Real Client 一致 |

## 下一步

- 问题解决后做性能验证：[性能分析与调优](performance.md)
- 查询默认值和环境变量：[附录](appendix.md)
