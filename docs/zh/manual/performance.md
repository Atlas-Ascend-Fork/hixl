# 性能分析与调优

性能问题通常不是"某个参数没调对"这么简单。建议先明确指标、建立基线，再做单变量对比，最后才调整配置。

## 先明确你要看什么指标

| 指标 | 含义 | 关注点 |
| --- | --- | --- |
| 带宽 | 单位时间传输的数据量，通常用 GB/s | 大块数据传输能力 |
| 时延 | 一次传输从发起到完成的时间 | 小包、控制面、建链开销 |
| 吞吐 | 单位时间完成的请求或传输量 | 并发场景整体能力 |
| TTFT | 首 token 时延 | Prefill 阶段和 KV Cache 拉取是否拖慢首 token |
| TBT | 相邻 token 的生成间隔 | Decode 阶段是否被传输或调度干扰 |

HIXL 直接影响的是带宽和传输时延，最终会体现在 TTFT、TBT 和整体吞吐上。定位时要区分"HIXL 传输慢"和"上层调度慢"。

## 建立基线

### 快速基线（推荐，无需编译）

HIXL 提供了 Python benchmark `benchmarks/hixl_benchmark`，安装 CANN 整包即可使用，不需要编译 C++ benchmark。它支持单机双卡和双机，覆盖 8 个传输方向，并支持 `hccs`、`roce:device`、`roce:host`、`uboe`、`ub_rtp`、`ub_ctp`、`ub_mem` 等传输路径。

环境要求：Python 3.12，CANN >=9.2.0，运行前 source CANN 环境变量。

```bash
source /usr/local/Ascend/ascend-toolkit/set_env.sh

# 单机双卡，默认 D2rD、16K:2M block、128M 传输量
python3 benchmarks/hixl_benchmark/hixl_benchmark.py

# 指定方向、链路和块大小
python3 benchmarks/hixl_benchmark/hixl_benchmark.py \
  --device 0,1 --direction D2rD --transport hccs \
  --block_sizes 16K:2M --transfer_size 128M
```

双机模式：

```bash
# 服务端
python3 benchmarks/hixl_benchmark/hixl_benchmark.py --listen

# 客户端
python3 benchmarks/hixl_benchmark/hixl_benchmark.py --remote <server_ip>
```

输出包含每个 block size 的 `BW peak[GB/sec]`、`BW average[GB/sec]` 和 `Data verify`。完整参数见 [HIXL Python Benchmark](../../../benchmarks/hixl_benchmark/README.md)。

需要 CSV/JSON 结果、更多方向组合或更细的统计时，再使用下面的 C++ benchmark。

### 全协议/全方向基准（需要编译）

仓库提供了通信和 KV Cache 两类 C++ 基准测试，使用方法见[性能基准说明](../../../benchmarks/README.md)。

编译：

```bash
bash build.sh --examples
```

单机跑全量：

```bash
bash benchmarks/run_all_bench.sh
```

常用参数：

```bash
# 调整重复轮数和设备
bash benchmarks/run_all_bench.sh --loops 10 --device-ids 0,1,2,3,4,5,6,7

# 指定平台
bash benchmarks/run_all_bench.sh --platform a3

# 设置通信 Benchmark 的起始端口（默认 17000）
bash benchmarks/run_all_bench.sh --base-hixl-port 17000

# 只跑通信或只跑 KV
bash benchmarks/run_all_bench.sh --skip-kv
bash benchmarks/run_all_bench.sh --skip-comm

# 向 HIXL Initialize 传选项
bash benchmarks/run_all_bench.sh --hixl-option 'LocalCommRes={"version":"1.3"}'

# 单独扫描块大小（使用通信基准启动器）
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py \
  --direction D2rD --transport hccs --block_sizes 16K:2M --transfer_size 128M
```

跑完后会生成 `benchmarks/perf.md`，包含当前平台的性能表格和折线图。Benchmark 需要在仓库根目录执行，相对路径和默认输出目录都依赖当前工作目录。

结果单位说明：`--block_sizes` 等参数中的 K/M/G/T 按 1024 解析；带宽 GB/s 按十进制计算，即 1 GB = 10^9 字节。KV 基准的默认 transport 随平台变化：A2 为 `roce`，A3 为 `fabric_mem`，Ascend 950PR&950DT 为 `ub`。

双机场景使用通信基准启动器，分别指定 target 和 initiator：

```bash
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py --role=target --host <target_ip>
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py --role=initiator --target-host <target_ip>
```

注意 `run_all_bench.sh` 只支持单机；双机请使用 `run_comm_benchmark.py` 的 `--role=target|initiator` 方式，其中 initiator 通过 `--target-host` 指定 target 机 IP。

## 分析传输方向

基准测试中的方向名格式为"源 → 远程目标"，站在发起端视角：

| 方向 | 发起端本地 | 对端 | 操作 |
| --- | --- | --- | --- |
| D2rD | Device | Device | write |
| rD2D | Device | Device | read |
| D2rH | Device | Host | write |
| rH2D | Device | Host | read |
| H2rH | Host | Host | write |
| rH2H | Host | Host | read |
| H2rD | Host | Device | write |
| rD2H | Host | Device | read |

同一个方向在不同链路上的性能可能差异很大，比较时一定要保证"方向、链路、数据量"一致。

## 内存类型与带宽

HIXL 的内存由用户或框架申请，申请方式会影响可用链路和最终带宽。下表是仓库 [performance.md](../../../benchmarks/performance.md) 中的代表值。

| 平台/链路 | D2D 代表带宽 | Host 方向代表带宽 | 说明 |
| --- | --- | --- | --- |
| A3 FabricMem | 约 165-180 GB/s | 约 32-92 GB/s，随方向变化 | 超节点内 Host 访问优先 |
| A3 HCCS | 约 160-165 GB/s | H2rD 约 60 GB/s，rD2H 约 54 GB/s | A3 HCCS 支持 H2rD/rD2H |
| A3 RoCE | 约 24 GB/s | 约 24 GB/s | 跨机场景 |
| Ascend 950PR&950DT UB_RTP / UBOE | 约 43-45 GB/s | 约 35-38 GB/s | 单机和超节点 |
| A2 HCCS | 约 20-27 GB/s | 不支持 Host 方向 | A2 HCCS 仅 D2D |
| A2 RoCE | 约 24 GB/s | 约 18-24 GB/s | Host 方向需要 RoCE |

结论：

- 优先使用 Device 内存加节点内高速链路的 D2D。A3 的 FabricMem/HCCS 和 Ascend 950PR&950DT 的 UB 通常高于跨机 RoCE。
- Host 内存适合池化、跨机和需要 CPU 参与的路径，但通常低于 D2D；A3 FabricMem 可以显著提升 Host 访问。
- Host 内存注意 NUMA 亲和，跨 NUMA 会增加时延、降低带宽。
- A2 的 HCCS 不支持 Host 方向，Host 传输需要走 RoCE。
- 完整数据、块大小和双机结果见 [performance.md](../../../benchmarks/performance.md)。

## 性能分析实战

性能分析可以按"明确问题 → 建立基线 → 采集数据 → 读数据 → 定位瓶颈 → 调优回归"的顺序进行。

### 第 1 步：明确问题

- 是带宽低、时延高、长尾抖动，还是整体吞吐低？
- 影响范围是单机还是跨机，单方向还是全方向，单卡还是多卡？
- 业务指标是 TTFT、TBT 还是吞吐？HIXL 传输占整体时延的比例是多少？

### 第 2 步：建立基线

用 benchmark 跑同方向、同链路、同数据量的基线，保存 `perf.md`、CSV 和 PNG。基线至少记录：

- 平台、CANN/HDK 版本、设备 ID。
- transport、direction、block size、transfer size。
- 同步/异步、并发数、通道数。
- `bandwidth_gbps`、`avg_latency_us`、`error_count`、`consistency`。

### 第 3 步：采集运行时数据

- **应用内计时**：在 `TransferSync` 前后记录时间，按 `总字节数 / 耗时` 计算带宽；异步传输记录提交时间和完成时间，注意轮询 `GetTransferStatus` 本身也有开销。
- **HIXL profiling**：使用 CANN msProf 采集，开启 ACL API/Profiling 维度。HIXL 会以 `hixlOpBatchRead`、`hixlOpBatchWrite` 出现在时间线中，可查看每次批量传输的起止时间。
- **系统侧**：`npu-smi info` 看设备利用率和状态；`hccn_tool -link -g`、`hccn_tool -ping -g`、`hccn_tool -tls -g` 看链路、连通性和 TLS。
- **日志**：HIXL 日志中的传输耗时、字节数、错误码和一致性结果。

### 第 4 步：读数据

- **带宽-块大小曲线**：小包看协议和调用开销，大包看是否接近链路上限。
- **平均时延和长尾**：平均正常但长尾高，优先排查重传、拥塞、资源争抢。
- **错误和一致性**：`error_count`、`consistency` 异常会拉低有效带宽，不能只看平均值。
- **方向和链路对比**：同一数据量下比较 D2D、Host 方向、HCCS/RoCE/UB，确认是否选错链路。
- **Host 内存**：检查 NUMA 亲和；跨 NUMA 会明显降低带宽。

### 第 5 步：定位瓶颈

| 现象 | 可能瓶颈 | 验证方法 |
| --- | --- | --- |
| 小包带宽低，大包正常 | 调用和协议开销 | 合并批量提交，评估多通道 |
| 带宽稳定但低于预期 | 链路或硬件上限 | 对比同平台 [performance.md](../../../benchmarks/performance.md) |
| 平均正常，长尾抖动 | 重传、拥塞、资源争抢 | 查 RDMA 重试、并发、Stream 使用 |
| 只有 Host 方向低 | NUMA 或链路限制 | 绑核、检查 NUMA，A3 评估 FabricMem，A2 使用 RoCE |
| 业务慢但 HIXL 传输快 | 上层调度或计算 | 对比 HIXL profiling 与端到端耗时 |
| 并发升高后下降 | Stream 或通道资源耗尽 | 降低 `max_active_channels` 或 `num_workers` |

### 第 6 步：调优和回归

1. 一次只改一个变量，记录配置和数据。
2. 用同一 benchmark 复跑，比较带宽、平均时延、长尾和错误数。
3. 用业务场景验证 TTFT、TBT 或吞吐是否改善。
4. 做稳定性验证，观察长时间运行是否出现超时、资源耗尽或内存增长。

### 怎么看 benchmark 输出

- **`perf.md`**：按平台、链路、方向和块大小汇总的表格和折线图。
- **CSV**：`comm_result_*.csv`，字段包括 `bandwidth_gbps`、`ops_per_sec`、`avg_latency_us`、`p99_us`、`error_count`、`consistency`。`p99_us` 的具体统计口径以当前版本为准。
- **JSONL**：逐条记录，适合二次分析。
- **KV CSV**：包括 `put_bandwidth_gbps`、`get_bandwidth_gbps`、`put_avg_us`、`get_avg_us`、`put_p99_us`、`get_p99_us`、`total_bytes` 等字段。
- **PNG**：`plot_comm_benchmark.py` 生成带宽和 P99 图，`plot_kv_benchmark.py` 生成 KV 图。
- **注意**：`total_bytes` 是实际传输字节总和，不是"单 key 大小 × key 数"。

### 怎么用 msProf 看 HIXL

HIXL 注册了 `hixlOpBatchRead` 和 `hixlOpBatchWrite` 两个 profiling 类型，跟随 ACL API/Profiling 开关上报。使用 CANN msProf 采集应用后，在时间线中筛选这两个类型，可以观察每次批量 READ/WRITE 的起止时间和耗时，再与端到端请求耗时对比，判断瓶颈是否在 HIXL 传输。

msProf 的具体采集命令、维度和结果解析以 CANN 工具文档为准。

## 影响性能的主要因素

| 因素 | 影响 | 怎么判断 |
| --- | --- | --- |
| 链路和协议 | HCCS、RoCE、UB 的带宽和时延差异明显 | 对比同一方向下的不同 transport |
| 芯片和代际 | A2、A3、Ascend 950PR&950DT 的能力和支持方向不同 | 先确认链路支持矩阵 |
| 内存类型和申请方式 | Device、Host、FabricMem 的路径不同 | 对比 D2D、D2H、H2D，并确认申请方式符合链路要求 |
| 数据块大小 | 太小协议开销占比高，太大并发度下降 | 扫描 block size，观察带宽曲线 |
| 并发度 | 并发不足打不满带宽，过高会争抢资源 | 调整请求数、通道数和 Stream 数 |
| 同步/异步 | 同步会阻塞发起端，异步可以和计算重叠 | 对比 `TransferSync` 和 `TransferAsync` |
| 批量提交 | 多次小调用变一次批量调用可降低开销 | 合并 `op_desc` |
| 注册数量 | 注册过多会增加建链耗时和内存压力 | 控制注册项数量 |
| 网络质量 | 丢包、重传、MTU 不一致会显著影响 RoCE | 检查重试和超时统计 |
| NUMA 亲和 | Host 内存跨 NUMA 会增加时延 | 将 Host 内存分配在 NPU 亲和节点 |
| 池化部署 | standalone 存储、特权容器、大页和 `global_segment_size` 会影响可用带宽 | 检查 Mooncake 部署和容器权限 |

## 常用调优手段

| 手段 | 配置 | 适用场景 | 注意事项 |
| --- | --- | --- | --- |
| 选择合适的协议 | `protocol_desc` | 方向或带宽与当前链路不匹配 | 先确认芯片和传输方向是否支持该协议 |
| 优先 Device 内存 | 业务侧尽量使用 Device 内存和 D2D | 带宽不足 | Host 内存通常低于 D2D |
| 设置 NUMA 亲和 | 将 Host 内存绑定到 NPU 亲和节点 | Host 方向带宽不足 | 需要操作系统和容器配合 |
| 开启 FabricMem | `EnableUseFabricMem = "1"` | A3 超节点内访问远端 Host 内存 | 仅 A3，需满足版本要求，所有节点配置一致 |
| 多通道并发 | `multi_channel.num_workers` | 小包带宽不足 | 范围 1 到 16，建议不超过 8，会占用更多线程和 Stream |
| 调整活跃通道数 | `max_active_channels` | 通道不足或 Stream 资源紧张 | 范围 1 到 8192，默认 128，每通道消耗 2 个 Stream |
| 使用异步传输 | `TransferAsync` / `transfer_async` | 需要和计算重叠 | 及时查询状态并释放请求 |
| 合并批量传输 | 多个 `op_desc` 一次提交 | 大量小块 | 注意同批次传输类型一致 |
| 调整 RDMA 优先级 | `RdmaTrafficClass`、`RdmaServiceLevel` | 多业务共享网络 | 需要网络侧配合规划 |
| 调整 RDMA 重试 | `HCCL_RDMA_RETRY_CNT`、`HCCL_RDMA_TIMEOUT` | 网络有抖动 | 太大不敏感，太小容易中断 |
| 增大传输超时 | 接口的 `timeout_in_millis` | 大数据量、跨机 | 默认 1000 ms 对大块传输可能不够 |

## 典型场景建议

### 小包多、带宽上不去

优先检查协议开销和并发度：

1. 扫描 block size，确认当前块大小是否过小。
2. 合并小块为批量提交，减少单次调用和协议开销。
3. 评估 `multi_channel.num_workers`，提升小包并发。
4. 检查是否因为 Host 内存或跨 NUMA 访问导致额外的路径开销。

### 大块传输带宽不达预期

1. 确认链路是否选对，例如本应走 HCCS 却走了 RoCE。
2. 确认传输方向是否被当前链路支持。
3. 检查对端是否成为瓶颈，例如单线程处理或内存带宽不足。
4. 对比同步和异步，确认发起端没有被阻塞。
5. 确认传输量足够大，避免测量误差。

### A3 超节点内 Host 内存访问慢

评估 FabricMem 模式。它能显著提升超节点内 D2RH、RH2D 的带宽，但需要满足 A3、HDK、CANN 和灵衢版本要求，并且所有节点配置一致。

### 存算分离和池化场景带宽不足

1. 确认存储容器是否具备所需的权限（特权模式或最小权限能力），大页是否按 Mooncake 文档预留。
2. 确认 `global_segment_size` 按 1 GB 对齐，计算节点在 standalone 模式下设置为 0。
3. 确认 Host 内存分配在 NPU 亲和 NUMA 节点。
4. A3 评估 FabricMem；A2 的 Host 方向需要 RoCE。
5. 确认数据路径是客户端直传，而不是经过 Master 或其他中间进程拷贝。

### RoCE 跨机时延抖动

1. 检查网络丢包、重传和 MTU。
2. 调整 `HCCL_RDMA_RETRY_CNT` 和 `HCCL_RDMA_TIMEOUT`，结合网络质量设置。
3. 确认 TLS 和 QoS 配置是否符合网络规划。
4. 区分是传输时延还是上层调度时延。

### 并发升高后性能反而下降

1. 检查是否触发 `RESOURCE_EXHAUSTED`，即 Stream 资源耗尽。
2. 降低 `max_active_channels` 或 `num_workers`。
3. 检查是否注册了过多内存，导致建链和查找开销上升。
4. 观察是否存在锁竞争或单点瓶颈。

## 做对比实验的方法

1. 固定环境：同一批设备、同一版本、同一网络配置。
2. 固定数据量和方向：先只改一个变量。
3. 每个配置至少跑多轮，取中位数或稳定区间。
4. 同时记录带宽、时延和错误码，避免只看吞吐忽略失败重试。
5. 保留原始 CSV 和日志，便于复现。

不要用一次运行的结果下结论，也不要在性能敏感路径上长期打开高频日志。

## 验证与回归

调优后至少做三件事：

- 用相同基准重新跑一遍，确认提升不是测量波动。
- 用业务场景验证，确认 TTFT、TBT 或吞吐确实改善。
- 做稳定性验证，观察长时间运行是否出现超时、资源耗尽或内存增长。

## 下一步

- 遇到异常先排查：[问题定位](troubleshooting.md)
- 查询默认值和环境变量：[附录](appendix.md)
