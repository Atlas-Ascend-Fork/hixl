# 生态接入

HIXL 通常作为底层传输能力被上层框架调用。本章说明 HIXL 侧需要准备什么，以及 Mooncake、vLLM-Ascend、SGLang 的典型调用路线。框架自身的安装、参数和内部实现请以官方文档为准。

## HIXL 在链路中的位置

```text
推理框架 / KV Cache 系统
        |
        |  KV Cache 读写、内存注册、建链
        v
HIXL
        |
        |  HCCS / RoCE / UB 等链路
        v
昇腾设备与网络
```

上层框架负责决定"传什么、什么时候传"，HIXL 负责"怎么把数据高效地送到对端"。

## Mooncake

Mooncake 可以把 HIXL 作为 Ascend 上的 KV Cache 传输后端。仓库内提供了对接样例：

- 样例目录：`examples/third_parties/mooncake_store/python`
- 说明文档：[Mooncake Store 对接样例](../../../examples/third_parties/mooncake_store/python/README.md)
- Mooncake 部署文档：[Mooncake Store Deployment Guide](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/deployment/mooncake-store-deployment-guide.md)

### 部署模式

Mooncake Store 的客户端有三种形态，适用场景不同：

| 形态 | 谁拥有内存 | 适用场景 | 说明 |
| --- | --- | --- | --- |
| 嵌入式 | 推理进程 | 单机、快速验证 | 推理进程设置 `global_segment_size > 0`，同时贡献内存 |
| Dummy/Real Client | Real Client 进程 | 多 rank 推理实例 | 每个 rank 一个 dummy client，每个实例一个 real client；dummy 通过 RPC 转发，real 负责内存和传输 |
| Standalone Store Service | 独立存储进程 | 存算分离、KV Cache 池化（推荐） | 存储进程贡献 DDR，计算进程设置 `global_segment_size=0`，只使用计算和网络资源 |

存算分离和池化场景优先使用 standalone 模式：存储节点运行 `mooncake_store_service` 或 `mooncake_client`，计算节点通过 dummy client 访问存储池。这样计算进程不再把显存或内存贡献给池子，存储资源可以独立扩容。

### 存算分离时内存怎么共享

Mooncake Store 的控制面和数据面是分开的：

1. Master Service 维护元数据、对象位置和空间分配，本身不在数据面。
2. 存储节点把一段连续的 DDR 注册给 Master，形成全局内存池中的 segment。
3. 计算节点设置 `global_segment_size=0`，只作为客户端访问池化内存。
4. 计算节点读写对象时，由 Transfer Engine 在客户端之间直接传输；Ascend 上 Transfer Engine 使用 HIXL 的 HCCS、RoCE 或 UB 能力，HIXL 负责注册和访问底层内存。
5. 因此跨进程共享的本质是：存储进程注册 DDR 池，Master 提供对象和地址映射，计算进程通过 HIXL 直接读写，不经过 Master 做数据拷贝。

如果不用 Mooncake，直接调用 HIXL 时，跨进程共享需要双方各自注册内存并交换远端地址；HIXL 不会自动发现远端内存。FabricMem 场景下，Host 内存可以通过 `ExportToShareableHandle` 导出共享句柄，供其他进程共享同一份物理内存，具体接口见 ADXL 文档。

### 存储容器权限和大页

- 承载 DDR 池化的存储容器通常需要特权模式（Docker `--privileged`，Kubernetes `securityContext.privileged: true`），以便锁定和注册 Host 内存、访问大页和设备。
- 如果采用最小权限部署，至少要提供 `IPC_LOCK`、`SYS_RESOURCE` 能力，并按 Mooncake 文档预留大页；具体以 Mooncake 部署文档和实际环境为准。
- 使用 `protocol=ascend` 的 Store 池化时，需要按 Mooncake 文档预留大页。
- `global_segment_size` 需要按 1 GB 对齐。

### HIXL 侧准备

1. 安装 CANN，并确认设备之间可以通信。版本配套见[附录](appendix.md#版本配套支持情况)。
2. 编译 Mooncake 时启用 HIXL 后端。仓库内对接样例推荐使用 Mooncake `v0.3.7.post2`；vLLM-Ascend 的 KV Pool 场景需要 `0.3.11.post1` 及以上。编译参数中包含：

   ```bash
   -DUSE_ASCEND_DIRECT=ON
   ```

3. 确认 Mooncake 能找到 HIXL 依赖。具体编译和安装步骤以 Mooncake 官方文档为准。
4. 在 `mooncake.json` 中配置 Ascend 传输：

   ```json
   {
     "metadata_server": "P2PHANDSHAKE",
     "protocol": "ascend",
     "device_name": "",
     "master_server_address": "xx.xx.xx.xx:50088",
     "global_segment_size": "1GB",
     "preferred_segment": false,
     "prefer_alloc_in_same_node": true
   }
   ```

5. 按业务选择传输模式：
   - 默认走 HCCS，仅支持 D2D。
   - 需要 H2H、H2D、D2H 等方向时，开启 RoCE 或 FabricMem。样例中通过 `HCCL_INTRA_ROCE_ENABLE=1` 选择 RDMA，或通过 `ASCEND_ENABLE_USE_FABRIC_MEM=1` 开启 FabricMem。
   - A3 推荐 `ASCEND_ENABLE_USE_FABRIC_MEM=1`；A2 通常需要 `HCCL_INTRA_ROCE_ENABLE=1`。
   - 不要同时禁用 RoCE 和 PCIe，否则会报链路类型配置错误。
6. 容器内确保 `/etc/hccn.conf` 存在，或按驱动文档完成映射。

### 运行对接样例

以下命令在 `examples/third_parties/mooncake_store/python` 目录执行。

启动 Mooncake master：

```bash
mooncake_master \
  --enable_http_metadata_server=true \
  --http_metadata_server_host=0.0.0.0 \
  --http_metadata_server_port=8080
```

按 `config_example.yaml` 配置集群和 Mooncake Store 参数，然后运行：

```bash
bash run.sh batch_put_get_sample.py --device_id=0 --schema="d2d" --rank=0
```

常用参数：

| 参数 | 说明 |
| --- | --- |
| `device_id` | 当前进程使用的 NPU 设备，必填 |
| `schema` | 传输类型：`d2d`、`d2h`、`h2d`、`h2h` |
| `config` | YAML 配置文件路径 |
| `rank` | 当前进程的唯一标识，范围 `[0, world_size - 1]` |
| `world_size` | 分布式集群的设备数 |
| `distributed` | 是否启用分布式集群 |
| `--use_dummy` | 使用 Dummy Client 模式连接独立的 Real Client 进程 |

`schema` 取值不区分大小写。

样例覆盖的零拷贝接口包括 `batch_put_from`、`batch_get_into`、`batch_put_from_multi_buffers`、`batch_get_into_multi_buffers`。使用前需要先调用 Mooncake Store 的 `register_buffer()` 完成内存注册。

### Dummy / Real Client 示例

启动 Real Client 作为独立进程：

```bash
export ASCEND_ENABLE_USE_FABRIC_MEM=1
export ASCEND_RT_VISIBLE_DEVICES=0,1,2,3,4,5,6,7
mooncake_client \
    --master_server_address=127.0.0.1:50051 \
    --metadata_server=http://127.0.0.1:8080/metadata \
    --protocol=ascend \
    --port=54000 \
    --host=127.0.0.1 \
    --global_segment_size=5G
```

然后在样例命令中增加 `--use_dummy`。

## vLLM-Ascend

vLLM-Ascend 有两条典型路线：经过 Mooncake 的路线，以及直接使用 HIXL 实验性连接器的路线。

### 路线一：vLLM-Ascend -> Mooncake -> HIXL

这是 KV Cache 池化和 PD 分离场景的常用路线。vLLM-Ascend 通过 Mooncake 的连接器和 Store 管理 KV Cache，Mooncake 的 Ascend Direct Transport 再调用 HIXL 完成设备间传输。

HIXL 侧准备：

1. 安装 CANN，确认设备互通，容器内准备 `/etc/hccn.conf`。
2. 安装支持 Ascend 的 Mooncake，推荐版本以满足 vLLM-Ascend 要求为准；当前文档以 Mooncake `0.3.11.post1` 及以上为例。
3. 配置 `mooncake.json`：

   ```json
   {
     "metadata_server": "P2PHANDSHAKE",
     "protocol": "ascend",
     "device_name": "",
     "master_server_address": "xx.xx.xx.xx:50088",
     "global_segment_size": "1GB",
     "preferred_segment": false,
     "prefer_alloc_in_same_node": true
   }
   ```

4. 启动 master：

   ```bash
   mooncake_master --port 50088 --eviction_high_watermark_ratio 0.9 \
     --eviction_ratio 0.1 --default_kv_lease_ttl 11000
   ```

5. 设置链路环境变量：
   - A3：`export ASCEND_ENABLE_USE_FABRIC_MEM=1`
   - A2：`export HCCL_INTRA_ROCE_ENABLE=1`

vLLM-Ascend 通过 Mooncake 连接器使用 Mooncake Transfer Engine；在 Ascend 上，Mooncake 的 Ascend Direct Transport 再调用 HIXL 完成 KV Cache 传输。

vLLM 侧配置要点：

- 使用 Mooncake 作为 KV 传输后端，具体连接器名称和字段以 vLLM-Ascend 文档为准。
- 配置 Mooncake 的 `master_server_address`、`metadata_server` 和 `protocol=ascend`。
- A3 设置 `ASCEND_ENABLE_USE_FABRIC_MEM=1`；A2 设置 `HCCL_INTRA_ROCE_ENABLE=1`。

完整参数和脚本见 [vLLM-Ascend KV Pool 文档](https://docs.vllm.ai/projects/ascend/zh-cn/main/user_guide/feature_guide/kv_pool.html)和 [PD 分离文档](https://docs.vllm.ai/projects/ascend/en/latest/developer_guide/Design_Documents/disaggregated_prefill.html)。

数据路径：vLLM-Ascend -> Mooncake -> Mooncake Ascend Direct Transport -> HIXL -> NPU 显存或 DDR。

### 路线二：vLLM -> 实验性 HIXL Connector -> HIXL

HIXL 仓库提供了一个实验性的轻量 vLLM V1 Connector：`src/experimental/python/vllm_hixl_connector`。它不经过 Mooncake，直接由 Decode 侧通过 HIXL 单边 READ 拉取 Prefill 侧的 KV Cache。

特点：

- 控制面走 ZMQ，数据面走 HIXL，Decode 侧主动拉取。
- 支持 P/D 两侧不同的 TP/DP 规格、Prefill PP、PCP/DCP、GQA/MLA/稀疏注意力/混合架构等。
- 位于 `src/experimental/`，默认不编译，API 和行为可能变化，不建议用于生产环境。

构建和安装：

```bash
bash build.sh --experimental
pip install <build_out 中产出的 hixl wheel>
```

也可以不编译，直接把 `src/experimental/python` 加入 `PYTHONPATH` 使用源码包。P/D 两侧必须使用同一份实现。

启动示例（Prefill 侧）：

```bash
vllm serve <model> --tensor-parallel-size 8 \
  --kv-transfer-config '{
    "kv_connector": "HIXLConnector",
    "kv_connector_module_path": "vllm_hixl_connector",
    "kv_role": "kv_producer",
    "kv_port": 23000,
    "extra_config": {
      "prefill": {"tp_size": 8, "dp_size": 1},
      "decode": {"tp_size": 4, "dp_size": 1}
    }
  }'
```

Decode 侧把 `kv_role` 改为 `kv_consumer`，其余配置保持一致。同机混部时 P/D 两侧要使用不同的 `kv_port`。端口规划、完整参数和排障见 [vllm_hixl_connector README](../../../src/experimental/python/vllm_hixl_connector/README.md)。

## SGLang

SGLang 通过 Mooncake 使用 HIXL，主要有两条路径：PD 分离和 HiCache 分层缓存。

### SGLang -> Mooncake -> HIXL

PD 分离场景使用 Mooncake Transfer Engine：

```bash
python -m sglang.launch_server \
  --model-path <model> \
  --disaggregation-mode prefill \
  --disaggregation-transfer-backend mooncake \
  --disaggregation-bootstrap-port 8998
```

Decode 侧把 `--disaggregation-mode` 改为 `decode`。在 Ascend 上，Mooncake Transfer Engine 使用 HIXL 完成设备间传输，HIXL 侧仍需满足设备互通、`protocol=ascend` 和链路环境变量要求。

HiCache 分层缓存场景使用 Mooncake Store：

```bash
python -m sglang.launch_server \
  --model-path <model> \
  --enable-hierarchical-cache \
  --hicache-storage-backend mooncake \
  --hicache-storage-backend-extra-config '{"master_server_address": "127.0.0.1:50051", "metadata_server": "http://127.0.0.1:8080/metadata", "global_segment_size": "4gb", "protocol": "ascend"}'
```

使用 standalone 存储时，SGLang 侧配置 dummy client：

```bash
--hicache-storage-backend-extra-config '{"standalone_storage": true, "client_server_address": "127.0.0.1:50052"}'
```

数据路径：SGLang -> Mooncake Transfer Engine / Mooncake Store -> HIXL -> NPU 显存或 DDR。Ascend 场景需要让 Mooncake 使用 Ascend Direct，通常将 `protocol` 或 `MOONCAKE_PROTOCOL` 设为 `ascend`。

参考文档：

- [SGLang PD Disaggregation](https://docs.sglang.ai/advanced_features/pd_disaggregation.html)
- [SGLang HiCache](https://docs.sglang.io/advanced_features/hicache_design.html)
- [SGLang Mooncake Store 说明](https://github.com/sgl-project/sglang/blob/main/python/sglang/srt/mem_cache/storage/mooncake_store/README.md)

## 框架配置和 HIXL 概念的对应关系

| 框架侧配置 | 对应的 HIXL 概念 | 检查点 |
| --- | --- | --- |
| 传输后端、协议 | `protocol_desc`、HCCS/RoCE/UB | 芯片和方向是否支持 |
| 监听地址 | `local_engine` | IP、端口、是否作为 Server |
| 内存注册 | `RegisterMem` | 对齐、内存类型、数量上限 |
| 超时 | `timeout_in_millis` | 跨机和大块传输适当增大 |
| 池化内存 | Mooncake `global_segment_size`、`register_buffer` | 1 GB 对齐、特权容器、大页、NUMA |

## 集成检查清单

在把 HIXL 接入任意框架前，建议逐项确认：

| 检查项 | 确认内容 |
| --- | --- |
| CANN 环境 | 已 source `set_env.sh`，版本满足要求 |
| 设备 | 设备可见，未被其他进程占用 |
| 连通性 | 收发设备之间可以 ping 通，TLS 配置一致 |
| MTU | 异构场景下收发双方 MTU 一致 |
| 传输方向 | 所选链路支持目标方向，例如 A2 的 HCCS 只支持 D2D |
| 内存 | 已注册，地址对齐和申请方式符合要求 |
| 建链 | 两端 HIXL 标识、IP、端口一致，建链结果逐项检查 |
| 资源 | 注册内存数量和大小在限制内，链路数未超限 |
| 池化 | 存储容器权限、大页、`global_segment_size` 对齐和 NUMA 亲和 |
| 日志 | 已打开必要日志，出错时能拿到返回码和上下文 |

## 下一步

- 接入后出现异常：[问题定位](troubleshooting.md)
- 接入后性能不达预期：[性能分析与调优](performance.md)
- 查询接口和参数：[附录](appendix.md)
