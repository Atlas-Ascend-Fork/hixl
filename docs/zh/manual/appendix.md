# 附录

> [HIXL 书架](../../../docs/README.md)：技术文章、视频和外部资料。

## 术语表

| 术语 | 说明 |
| --- | --- |
| HIXL | Huawei Xfer Library，昇腾单边通信库 |
| HIXL Engine | HIXL 的基础传输引擎，面向地址级点对点传输 |
| ADXL | HIXL 的旧名称/兼容接口，部分文档和样例中仍会出现；新代码建议使用 HIXL |
| HIXL CS | HIXL 提供的一套 C 接口，部分场景用于设备侧建链和传输；普通使用通常无需直接调用 |
| 单边通信 | 只需发起端调用接口，对端不执行传输代码 |
| 零拷贝 | 数据从源内存直接到达目的内存，不经过额外中转 |
| D2D | Device 到 Device |
| D2H | Device 到 Host |
| H2D | Host 到 Device |
| H2H | Host 到 Host |
| r | remote，方向名中的远端标记，例如 D2rD |
| HCCS | 昇腾芯片之间的高速互联 |
| RoCE | 基于以太网的 RDMA |
| UB | 统一总线，Ascend 950 系列相关链路 |
| FabricMem | 超节点内统一编址的高带宽内存访问模式，主要面向 A3 |
| Mooncake | 面向 LLM 推理的 KV Cache 传输和存储系统，Ascend 上可调用 HIXL |
| Standalone Store Service | Mooncake 的独立存储服务形态，适合存算分离和 KV Cache 池化 |
| Dummy/Real Client | Mooncake 的客户端形态，dummy 转发请求，real 拥有内存和传输资源 |
| DDR 池化 | 把多机 Host DDR 组织成统一内存池，供计算节点按需读写 |
| 大页 | Hugepage，Ascend Store 池化通常需要预留的内存页 |
| Ascend Direct Transport | Mooncake 在 Ascend 上的传输适配层，底层使用 HIXL |
| HIXL Connector | HIXL 提供的实验性 vLLM V1 KV Cache 连接器 |
| PD 分离 | Prefill 和 Decode 分开部署的推理架构 |
| Prefill | 全量阶段，处理用户请求并生成首个 token |
| Decode | 增量阶段，逐 token 生成 |
| KV Cache | 推理过程中缓存的 Key/Value，避免重复计算 |
| TTFT | Time To First Token，首 token 时延 |
| TBT | Time Between Tokens，相邻 token 的生成间隔 |
| MTU | 最大传输单元 |
| TLS | 设备链路的安全配置，收发双方需要一致 |
| hccn_tool | 驱动提供的网络配置和检查工具 |

## 协议与产品支持矩阵

下表是使用层面的归纳，具体以[接口文档](../api/cpp/HIXL-interface.md)的产品支持情况为准。

| 链路/能力 | Atlas A2 | Atlas A3 | Ascend 950 |
| --- | --- | --- | --- |
| HCCS D2D | 支持 | 支持 | 不支持 |
| HCCS H2rD / rD2H | 不支持 | 支持 | 不支持 |
| FabricMem | 不支持 | 支持，覆盖 8 个方向 | 支持，超节点内 |
| RoCE | 支持 | 支持 | 支持，数据面通常走 Host NIC |
| UBOE / UB_RTP / UB | 不支持 | 不支持 | 支持 |

补充说明：

- A2 通过 HCCS 传输时仅支持 D2D；A2 仅支持 Atlas 800I A2 推理服务器和 A200I A2 Box 异构组件。
- A3 是一卡双 die 架构，同一张卡的两个 die 默认不互通；如需使用需要先配通路由。
- Ascend 950 超节点内支持 UB、RoCE、UB_RTP、UBoE；超节点间支持 RoCE、UB_RTP、UBoE。
- FabricMem 对应接口文档的 UB_MEM（`ubmem`）能力，在 Atlas A3 系列产品和 Ascend 950PR&950DT 系列产品的超节点内可用；A3 场景需要 HDK 25.5 及以上、CANN 9.0 及以上、灵衢 1.5.0 及以上，实际要求以 [FabricMem 文档](../FabricMem.md)和[接口文档](../api/cpp/HIXL-interface.md)为准。

## 版本配套支持情况

端到端版本配套以 [vLLM-Ascend 版本兼容矩阵](https://docs.vllm.ai/projects/ascend/en/latest/community/versioning_policy.html)为准。vLLM-Ascend 是端到端版本的出口，HIXL、CANN、HDK、灵衢和 Mooncake 都按该矩阵和对应组件文档配套。

### 按协议看依赖

下表给出常用协议的具体推荐版本。CANN 以 vLLM-Ascend 当前 Stable CANN 9.0.0 为基线，Ascend 950PR&950DT 建议使用 9.1.0 及以上。

| 协议/模式 | 平台 | CANN | HDK | 灵衢 | 说明 |
| --- | --- | --- | --- | --- | --- |
| HCCS | A2/A3 | 9.0.0 | 25.5 | 不依赖 | A2 仅 D2D；A3 支持 D2D、H2rD、rD2H |
| Device RoCE | A2/A3 | 9.0.0 | 25.5 | 不依赖 | `roce:device`；A2 需 `HCCL_INTRA_ROCE_ENABLE=1` |
| Host RoCE | Ascend 950PR&950DT | 9.0.0，建议 9.1.0 及以上 | 26.2.RC1.B082 | 自动生成 LocalCommRes 时依赖 LCNE >= UBM_2.0.0.B011；手工配置可不依赖 | `roce:host`，走 Host NIC |
| UB / UB_CTP / UB_RTP / UBoE | Ascend 950PR&950DT | 9.0.0，建议 9.1.0 及以上 | 26.2.RC1.B082 | 自动生成 LocalCommRes 时依赖 LCNE >= UBM_2.0.0.B011；手工配置可不依赖 | 超节点内使用 |
| FabricMem | A3 | 9.0.0 | 25.5；Mooncake 场景 26.0，或 25.5 + Mooncake 0.3.11 | 1.5.0 | A3 超节点内 D2RH/RH2D |

说明：

- 表中 CANN 9.0.0 以 vLLM-Ascend 当前 Stable CANN 为基线；使用其他 vLLM-Ascend 版本时，按其矩阵替换。
- HDK 25.5 是通用推荐基线；基础 HCCS/Device RoCE 的驱动最低版本以产品和 CANN 版本文档为准。
- Host RoCE 和 UB 的 HDK 26.2.RC1.B082 是自动生成对应 endpoint 的要求；手工配置 LocalCommRes 时以接口文档为准。
- 灵衢只在自动生成 LocalCommRes 或 FabricMem 场景依赖；手工配置可降低依赖。
- 表中 FabricMem 行的版本要求针对 Atlas A3 场景；Ascend 950PR&950DT 系列产品在超节点内同样支持，具体以[接口文档](../api/cpp/HIXL-interface.md)为准。

### HIXL 自身构建和运行

使用 vLLM-Ascend 发布的 HIXL run 包时，以 vLLM-Ascend 矩阵为准；只有从 HIXL 源码构建时才使用下表的版本要求。

| 项目 | 要求 | 说明 |
| --- | --- | --- |
| HIXL 仓库版本 | 9.3.0 | 当前 `version.cmake`；不同分支以对应分支为准 |
| 源码构建 CANN | >=9.2.0 | 当前分支 runtime/metadef/hcomm 构建依赖；历史分支或文档可能标注 >=9.0.0，以分支 `version.cmake` 为准 |
| 运行 CANN | >=8.5 | `version.cmake` 运行依赖；已发布 run 包按配套版本使用 |
| HIXL CS / LocalCommRes 1.3 | HDK >=25.5.0 且 toolkit >=9.1.0 | 无链路上限 |
| 自动生成 LocalCommRes | LCNE >= UBM_2.0.0.B011；HDK >=25.1.RC1.B108 | Ascend 950PR&950DT UB 场景；手工配置可绕过自动生成 |
| max_transfer_count_per_batch | CANN >=9.2.0 | 接口配置 |
| max_inflight_desc | CANN >=9.2.0 | 接口配置 |

### 生态组件补充

| 组件/场景 | 版本要求 | 说明 |
| --- | --- | --- |
| Mooncake Store 对接样例 | v0.3.7.post2 | 仓库样例；编译时启用 `-DUSE_ASCEND_DIRECT=ON` |
| vLLM-Ascend KV Pool | CANN 9.0.0；Mooncake >=0.3.11.post1；HDK 25.5 | A3 FabricMem 另需 HDK 26.0，或 HDK 25.5 + Mooncake >=0.3.11；灵衢 >=1.5 |
| vLLM HIXL Connector（实验） | CANN 构建 >=9.0.0，运行 >=8.5；vLLM V1 Connector API；vllm-ascend；torch/torch_npu | 实验特性，接口和行为可能变化 |
| SGLang + Mooncake | CANN/HDK 按对应协议；Mooncake 版本以 SGLang 文档为准 | Ascend 场景需要 Mooncake Ascend Direct |

### 如何查看版本

```bash
npu-smi info
cat /usr/local/Ascend/cann/<arch>-linux/ascend_toolkit_install.info
cat /usr/local/Ascend/cann/<arch>-linux/ascend_ops_install.info
cat version.cmake
pip show vllm vllm-ascend
pip show mooncake-transfer-engine-npu
dis startup
```

其中 `<arch>` 为 `aarch64` 或 `x86_64`；`dis startup` 用于查看灵衢 LCNE 版本。芯片和协议支持见上一节。

## 环境变量

| 变量 | 作用 | 备注 |
| --- | --- | --- |
| `ASCEND_SLOG_PRINT_TO_STDOUT` | 日志输出到标准输出 | 便于容器采集 |
| `ASCEND_RT_VISIBLE_DEVICES` | 指定可见设备 | 多卡场景使用 |
| `HCCL_INTRA_ROCE_ENABLE` | Server 内是否走 RoCE 环路 | 样例中常用 `1` 选择 RDMA |
| `HCCL_INTRA_PCIE_ENABLE` | Server 内是否走 PCIe 环路 | 不要和 RoCE 同时关闭 |
| `HCCL_RDMA_TC` | RoCE traffic class | 与 `RdmaTrafficClass` 等价 |
| `HCCL_RDMA_SL` | RoCE service level | 与 `RdmaServiceLevel` 等价 |
| `HCCL_RDMA_RETRY_CNT` | RDMA 重试次数 | 结合网络质量设置 |
| `HCCL_RDMA_TIMEOUT` | RDMA 重试超时 | 结合网络质量设置 |
| `HCCL_CONNECT_TIMEOUT` | HCCL 建链总超时时间 | 默认 120 s |
| `ASCEND_ENABLE_USE_FABRIC_MEM` | 开启 FabricMem | Mooncake 样例使用该变量 |

### 生态相关环境变量

| 变量 | 作用 | 备注 |
| --- | --- | --- |
| `MOONCAKE_CONFIG_PATH` | Mooncake 配置文件路径 | vLLM-Ascend / SGLang 常用 |
| `MOONCAKE_MASTER` | Mooncake Master 地址 | 可覆盖配置文件中的地址 |
| `MOONCAKE_PROTOCOL` | Mooncake 传输协议 | Ascend 场景使用 `ascend` |
| `MOONCAKE_GLOBAL_SEGMENT_SIZE` | 本进程贡献的 DDR 大小 | standalone 计算节点设为 0；按 1 GB 对齐 |
| `ASCEND_CONNECT_TIMEOUT` | Mooncake Ascend 传输建链超时 | 单位 ms，默认 10000 |
| `ASCEND_TRANSFER_TIMEOUT` | Mooncake Ascend 传输超时 | 单位 ms，默认 10000 |

## 内存申请方式速查

| 内存类型 | 申请方式 | 协议/场景 | 版本/前提 | 说明 |
| --- | --- | --- | --- | --- |
| Device | `aclrtMalloc(..., ACL_MEM_MALLOC_HUGE_ONLY)` 或 torch_npu | D2D、D2H、H2D | — | HCCS 首地址 2 MB 对齐 |
| Host | `aclrtMallocHost` | Device RoCE（`roce:device`） | — | 性能最优 |
| Host | `malloc`、pin 大页等 | Host RoCE（`roce:host`） | Ascend 950PR&950DT | 当前不支持 `aclrtMallocHost` 和 VMM 接口申请的 Host 内存；其他方式不限制；pin 大页更优 |
| Host | `AdxlEngine::MallocMem` / `FreeMem` | FabricMem（A3） | HDK 25.5 | 必须使用 |
| Host | `aclrtMallocHost` / `aclrtFreeHost`，或 ACL VMM 接口 | FabricMem（A3） | HDK >=26.0 | 可用 ACL 管理 |
| 框架托管内存 | torch_npu、框架分配器 | 推理框架内 | — | 用 `data_ptr()` 注册，确认对齐和生命周期 |

详细说明和性能对比见[直接调用 HIXL：内存怎么申请](direct_usage.md#内存怎么申请)和[性能分析：内存类型与带宽](performance.md#内存类型与带宽)。

## 关键默认值

| 项目 | 默认值 | 说明 |
| --- | --- | --- |
| `RdmaTrafficClass` | `132` | 仅 RoCE |
| `RdmaServiceLevel` | `4` | 仅 RoCE |
| `AutoConnect` | 不开启 | 需要显式配置 `"1"` |
| `EnableUseFabricMem` | 不开启 | 需要显式配置 `"1"` |
| `Connect` 超时 | 1000 ms | 建议不少于 200 ms |
| `TransferSync` 超时 | 1000 ms | 大块传输建议增大 |
| `max_active_channels` | 128 | 每个通道消耗 2 个 Stream |
| `multi_channel.num_workers` | 1 | 1 表示关闭多通道 |
| `multi_channel.split_batch_size` | 128 | 单次传输 buffer 数超过该值时拆分 |
| `max_transfer_count_per_batch` | 1920 | 单个内部传输批次的最大 buffer 数 |
| `max_inflight_desc` | 未显式配置时默认约 32 MB 可溢出缓存池 | 传输任务下发时允许同时在途的描述符总数上限，同 device 以首个生效配置模式为准；显式配置正数时超限返回 `RESOURCE_EXHAUSTED`（host 内存模式下不额外申请 device 镜像），未配置时池满自动回退临时申请（host 内存模式下初始化时额外预分配最多约 32 MB device 镜像，用于多描述符批次，申请失败自动回退），`-1` 表示关闭 |
| HCCL 建链总超时 | 120 s | `HCCL_CONNECT_TIMEOUT` 默认值 |
| HIXL 单实例注册项 | 建议不超过 4K | 过多会增加建链耗时和 OOM 风险 |
| A2/A3 设备侧监听端口 | 16666 | `comm_resource_config.listen_port` 未配置时 |
| Mooncake `global_segment_size` | 按 1 GB 对齐 | 池化和 FabricMem 场景 |

## 样例索引

| 目录 | 内容 |
| --- | --- |
| `examples/cpp` | HIXL 的 C++ 样例 |
| `examples/python` | HIXL 的 Python 样例 |
| `examples/third_parties/mooncake_store` | Mooncake Store 对接样例 |
| `benchmarks/hixl_benchmark` | HIXL Python benchmark（无需编译） |
| `benchmarks/comm_benchmark` | 通信性能基准 |
| `benchmarks/kv_benchmark` | KV Cache 性能基准 |
| `src/experimental/python/vllm_hixl_connector` | 实验性 vLLM HIXL Connector |

## 文档索引

| 文档 | 说明 |
| --- | --- |
| [构建指导](../build.md) | 编译、安装和本地验证 |
| [快速开始](../quick_start.md) | 最短路径跑通 C++ 样例 |
| [FabricMem 传输模式设计](../design/FabricMem_design.md) | FabricMem 传输模式的设计文档 |
| [LLM-DataDist 支持 HIXL 传输后端设计](../design/llm-datadist_supporting_the_hixl_transfer_backend.md) | LLM-DataDist 委托 HIXL 传输的设计文档 |
| [C++ 接口](../api/cpp/README.md) | HIXL、HIXL CS 的 C++ 接口 |
| [Python 接口](../api/python/README.md) | HIXL 的 Python 接口 |
| [HIXL 错误码](../api/cpp/HIXL-error-code.md) | HIXL Engine 错误码 |
| [FabricMem 模式](../FabricMem.md) | FabricMem 的原理、依赖和使用 |
| [样例说明](../../../examples/README.md) | 样例目录、环境要求和运行方式 |
| [性能基准](../../../benchmarks/README.md) | Benchmark 使用方法 |
| [HIXL 资料书架](../../../docs/README.md) | 技术文章、视频和外部资料 |
| [Mooncake Store 部署](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/deployment/mooncake-store-deployment-guide.md) | Mooncake 部署模式、客户端和调优 |
| [Mooncake Ascend Direct Transport](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/design/transfer-engine/transport/ascend_direct_transport.md) | Mooncake 在 Ascend 上使用 HIXL |
| [vLLM-Ascend KV Pool](https://docs.vllm.ai/projects/ascend/zh-cn/main/user_guide/feature_guide/kv_pool.html) | vLLM-Ascend 的 KV Cache 池化 |
| [SGLang PD Disaggregation](https://docs.sglang.ai/advanced_features/pd_disaggregation.html) | SGLang PD 分离 |
| [vllm_hixl_connector README](../../../src/experimental/python/vllm_hixl_connector/README.md) | 实验性轻量 HIXL Connector |

## 常见问题

### HIXL 和 HCCL 有什么区别

HCCL 主要提供集合通信能力，通常需要通信双方共同参与；HIXL 提供点对点的单边通信能力，发起端可以直接读写对端注册过的内存。两者面向的场景不同，可以配合使用。

### HIXL 会分配内存吗

不会。HIXL 只按地址访问已注册内存，业务内存由用户或框架申请、注册和释放。

### 存算分离场景内存怎么共享

通常由 Mooncake Store 管理内存池：存储进程注册 DDR 段，Master 维护对象和地址映射，计算进程通过 HIXL 直接读写，不经过 Master 拷贝。直接使用 HIXL 时，需要双方各自注册并交换地址。

### Mooncake standalone 存储容器需要特权吗

承载 DDR 池化的存储容器通常需要特权模式，以便锁定和注册 Host 内存、访问大页和设备。最小权限部署至少要提供 `IPC_LOCK`、`SYS_RESOURCE` 能力，具体以 Mooncake 部署文档为准。

### 至少需要几张卡

点对点传输至少需要两个端点，通常是两个 Device；同机也可以由两个进程分别使用不同 Device。具体使用几张卡取决于你的业务部署。

### 能不能跨机

可以。跨机通常使用 RoCE 等网络链路，需要确认设备 IP、连通性、TLS 和 MTU 配置。

### 为什么 A3 上两张卡 ping 不通

A3 是一卡双 die 架构，同一张卡的两个 die 默认不互通。如需使用两个 die，需要先配通路由；否则请选择不同卡上的 device。

### 为什么 HCCS 建链失败

在 A2 上，HCCS 只支持 D2D，使用 Host 内存或非 D2D 方向会失败；首地址未按 2 MB 对齐也可能导致建链失败。

### 为什么 RoCE 建链失败

常见原因是 Host 内存不是通过 `aclrtMallocHost` 申请、MTU 不一致、TLS 配置不一致或网络不通。

### 传输大块数据超时怎么办

先确认链路和网络正常，再适当增大接口的 `timeout_in_millis`。默认 1000 ms 对大块跨机传输可能不够。

### 能不能在 NVIDIA GPU 上使用

HIXL 面向昇腾设备，不支持 NVIDIA GPU。

### 日志太多影响性能怎么办

生产环境不要长期打开高频 INFO/DEBUG 日志。排查时临时打开，定位完成后恢复默认级别。
