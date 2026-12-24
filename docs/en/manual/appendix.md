# Appendix

> [HIXL doc bookshelf](../../../docs/README_en.md): technical articles, videos, and external resources.

## Glossary

| Term | Description |
| --- | --- |
| HIXL | Huawei Xfer Library, the unilateral communication library for Ascend |
| HIXL Engine | The foundational transport engine of HIXL, targeting address-level point-to-point transfer |
| ADXL | The former name/compatibility interface of HIXL, still seen in some documentation and samples; new code should use HIXL |
| HIXL CS | A set of C interfaces provided by HIXL, used in some scenarios for device-side connection establishment and transfer; ordinary usage usually does not call them directly |
| Unilateral communication | Only the initiator calls the interface; the peer does not execute transport code |
| Zero copy | Data goes from the source memory directly to the destination memory without extra relays |
| D2D | Device to Device |
| D2H | Device to Host |
| H2D | Host to Device |
| H2H | Host to Host |
| r | Remote marker in direction names, for example D2rD |
| HCCS | High-speed interconnect between Ascend chips |
| RoCE | RDMA over converged Ethernet |
| UB | Unified bus, links related to the Ascend 950 series |
| FabricMem | High-bandwidth memory access mode with unified addressing inside a SuperPoD, mainly for A3 |
| Mooncake | A KV Cache transfer and storage system for LLM inference; on Ascend it can call HIXL |
| Standalone Store Service | The dedicated storage service form of Mooncake, suited to compute-storage disaggregation and KV Cache pooling |
| Dummy/Real Client | Mooncake client forms; the dummy forwards requests, and the real owns memory and transfer resources |
| DDR pooling | Organizing the Host DDR of multiple machines into a unified memory pool for compute nodes to read and write on demand |
| Hugepage | Large memory page; usually must be reserved for Ascend Store pooling |
| Ascend Direct Transport | Mooncake's transport adaptation layer on Ascend, built on HIXL underneath |
| HIXL Connector | The experimental vLLM V1 KV Cache connector provided by HIXL |
| PD disaggregation | Inference architecture that deploys Prefill and Decode separately |
| Prefill | The full-processing stage that handles the user request and generates the first token |
| Decode | The incremental stage that generates tokens one by one |
| KV Cache | Keys/Values cached during inference to avoid repeated computation |
| TTFT | Time To First Token |
| TBT | Time Between Tokens, the interval between adjacent generated tokens |
| MTU | Maximum transmission unit |
| TLS | Security configuration of device links; both sides must match |
| hccn_tool | Network configuration and checking tool shipped with the driver |

## Protocol and Product Support Matrix

The following table is a usage-level summary; the product support information in the [interface documentation](../api/cpp/HIXL-interface.md) prevails.

| Link/capability | Atlas A2 | Atlas A3 | Ascend 950 |
| --- | --- | --- | --- |
| HCCS D2D | Supported | Supported | Not supported |
| HCCS H2rD / rD2H | Not supported | Supported | Not supported |
| FabricMem | Not supported | Supported, covering 8 directions | Supported inside a SuperPoD |
| RoCE | Supported | Supported | Supported; the data plane usually goes through the Host NIC |
| UBOE / UB_RTP / UB | Not supported | Not supported | Supported |

Supplementary notes:

- A2 supports D2D only over HCCS; A2 supports only Atlas 800I A2 inference servers and A200I A2 Box heterogeneous components.
- A3 uses a dual-die-per-card architecture; the two dies on the same card are not interconnected by default; routes must be configured before use.
- Ascend 950 supports UB, RoCE, UB_RTP, and UBoE inside a SuperPoD, and RoCE, UB_RTP, and UBoE across SuperPoDs.
- FabricMem corresponds to the UB_MEM (`ubmem`) capability in the interface documentation and is available inside SuperPoDs of Atlas A3 series products and Ascend 950PR&950DT series products; the A3 scenario additionally requires HDK 25.5 or later, CANN 9.0 or later, and LingQu 1.5.0 or later. For actual requirements, see the [FabricMem documentation](../FabricMem.md) and the [interface documentation](../api/cpp/HIXL-interface.md).

## Version Compatibility

End-to-end version compatibility is governed by the [vLLM-Ascend version compatibility matrix](https://docs.vllm.ai/projects/ascend/en/latest/community/versioning_policy.html). vLLM-Ascend is the exit of end-to-end versions; HIXL, CANN, HDK, LingQu, and Mooncake are all matched according to that matrix and the corresponding component documentation.

### Dependencies by Protocol

The following table lists recommended versions for common protocols. CANN is based on the current vLLM-Ascend Stable CANN 9.0.0; 9.1.0 or later is recommended for Ascend 950PR&950DT.

| Protocol/mode | Platform | CANN | HDK | LingQu | Notes |
| --- | --- | --- | --- | --- | --- |
| HCCS | A2/A3 | 9.0.0 | 25.5 | Not required | A2 D2D only; A3 supports D2D, H2rD, rD2H |
| Device RoCE | A2/A3 | 9.0.0 | 25.5 | Not required | `roce:device`; A2 requires `HCCL_INTRA_ROCE_ENABLE=1` |
| Host RoCE | Ascend 950PR&950DT | 9.0.0, 9.1.0 or later recommended | 26.2.RC1.B082 | Requires LCNE >= UBM_2.0.0.B011 when LocalCommRes is auto-generated; not required with manual configuration | `roce:host`, goes through the Host NIC |
| UB / UB_CTP / UB_RTP / UBoE | Ascend 950PR&950DT | 9.0.0, 9.1.0 or later recommended | 26.2.RC1.B082 | Requires LCNE >= UBM_2.0.0.B011 when LocalCommRes is auto-generated; not required with manual configuration | Used inside a SuperPoD |
| FabricMem | A3 | 9.0.0 | 25.5; 26.0 for Mooncake scenarios, or 25.5 + Mooncake 0.3.11 | 1.5.0 | Intra-SuperPoD D2RH/RH2D on A3 |

Notes:

- CANN 9.0.0 in the table is based on the current vLLM-Ascend Stable CANN; when using another vLLM-Ascend version, replace it according to that matrix.
- HDK 25.5 is the general recommended baseline; the minimum driver versions for basic HCCS/Device RoCE are governed by the product and CANN version documentation.
- HDK 26.2.RC1.B082 for Host RoCE and UB is the requirement for automatically generating the corresponding endpoints; when manually configuring LocalCommRes, the interface documentation prevails.
- LingQu is required only when LocalCommRes is auto-generated or in FabricMem scenarios; manual configuration can reduce the dependency.
- The FabricMem row in the table applies to the Atlas A3 scenario; Ascend 950PR&950DT series products are also supported inside a SuperPoD, and the [interface documentation](../api/cpp/HIXL-interface.md) prevails.

### Building and Running HIXL Itself

When using the HIXL run package released by vLLM-Ascend, the vLLM-Ascend matrix prevails; the version requirements below apply only when building HIXL from source.

| Item | Requirement | Notes |
| --- | --- | --- |
| HIXL repository version | 9.3.0 | Current `version.cmake`; other branches are governed by their own branches |
| CANN for source build | >=9.2.0 | Current branch runtime/metadef/hcomm build dependencies; historical branches or documents may state >=9.0.0; the branch `version.cmake` prevails |
| CANN for running | >=8.5 | `version.cmake` runtime dependency; released run packages follow their matched versions |
| HIXL CS / LocalCommRes 1.3 | HDK >=25.5.0 and toolkit >=9.1.0 | No link count limit |
| Auto-generated LocalCommRes | LCNE >= UBM_2.0.0.B011; HDK >=25.1.RC1.B108 | Ascend 950PR&950DT UB scenarios; manual configuration bypasses auto-generation |
| max_transfer_count_per_batch | CANN >=9.2.0 | Interface configuration |
| max_inflight_desc | CANN >=9.2.0 | Interface configuration |

### Ecosystem Components

| Component/scenario | Version requirements | Notes |
| --- | --- | --- |
| Mooncake Store integration sample | v0.3.7.post2 | Repository sample; enable `-DUSE_ASCEND_DIRECT=ON` when building |
| vLLM-Ascend KV Pool | CANN 9.0.0; Mooncake >=0.3.11.post1; HDK 25.5 | A3 FabricMem additionally requires HDK 26.0, or HDK 25.5 + Mooncake >=0.3.11; LingQu >=1.5 |
| vLLM HIXL Connector (experimental) | CANN build >=9.0.0, run >=8.5; vLLM V1 Connector API; vllm-ascend; torch/torch_npu | Experimental feature; interfaces and behavior may change |
| SGLang + Mooncake | CANN/HDK per the corresponding protocol; Mooncake version per the SGLang documentation | Ascend scenarios require Mooncake Ascend Direct |

### How to Check Versions

```bash
npu-smi info
cat /usr/local/Ascend/cann/<arch>-linux/ascend_toolkit_install.info
cat /usr/local/Ascend/cann/<arch>-linux/ascend_ops_install.info
cat version.cmake
pip show vllm vllm-ascend
pip show mooncake-transfer-engine-npu
dis startup
```

Here `<arch>` is `aarch64` or `x86_64`; `dis startup` shows the LingQu LCNE version. For chip and protocol support, see the preceding section.

## Environment Variables

| Variable | Purpose | Notes |
| --- | --- | --- |
| `ASCEND_SLOG_PRINT_TO_STDOUT` | Print logs to standard output | Easier collection inside containers |
| `ASCEND_RT_VISIBLE_DEVICES` | Specify visible devices | Used in multi-card scenarios |
| `HCCL_INTRA_ROCE_ENABLE` | Whether the intra-Server path uses RoCE | Samples commonly use `1` to select RDMA |
| `HCCL_INTRA_PCIE_ENABLE` | Whether the intra-Server path uses PCIe | Do not disable together with RoCE |
| `HCCL_RDMA_TC` | RoCE traffic class | Equivalent to `RdmaTrafficClass` |
| `HCCL_RDMA_SL` | RoCE service level | Equivalent to `RdmaServiceLevel` |
| `HCCL_RDMA_RETRY_CNT` | RDMA retry count | Set according to network quality |
| `HCCL_RDMA_TIMEOUT` | RDMA retry timeout | Set according to network quality |
| `HCCL_CONNECT_TIMEOUT` | Total HCCL connection timeout | 120 s by default |
| `ASCEND_ENABLE_USE_FABRIC_MEM` | Enable FabricMem | Used by the Mooncake samples |

### Ecosystem-Related Environment Variables

| Variable | Purpose | Notes |
| --- | --- | --- |
| `MOONCAKE_CONFIG_PATH` | Mooncake configuration file path | Commonly used by vLLM-Ascend / SGLang |
| `MOONCAKE_MASTER` | Mooncake Master address | Can override the address in the configuration file |
| `MOONCAKE_PROTOCOL` | Mooncake transfer protocol | Use `ascend` on Ascend |
| `MOONCAKE_GLOBAL_SEGMENT_SIZE` | DDR size contributed by this process | Set to 0 for standalone compute nodes; 1 GB aligned |
| `ASCEND_CONNECT_TIMEOUT` | Mooncake Ascend transfer connection timeout | In ms, 10000 by default |
| `ASCEND_TRANSFER_TIMEOUT` | Mooncake Ascend transfer timeout | In ms, 10000 by default |

## Memory Allocation Quick Reference

| Memory type | Allocation method | Protocol/scenario | Version/prerequisite | Notes |
| --- | --- | --- | --- | --- |
| Device | `aclrtMalloc(..., ACL_MEM_MALLOC_HUGE_ONLY)` or torch_npu | D2D, D2H, H2D | — | HCCS first address must be 2 MB aligned |
| Host | `aclrtMallocHost` | Device RoCE (`roce:device`) | — | Best performance |
| Host | `malloc`, pinned hugepages, etc. | Host RoCE (`roce:host`) | Ascend 950PR&950DT | Host memory from `aclrtMallocHost` and VMM interfaces is currently not supported; other methods are unrestricted; pinned hugepages are preferred |
| Host | `AdxlEngine::MallocMem` / `FreeMem` | FabricMem (A3) | HDK 25.5 | Mandatory |
| Host | `aclrtMallocHost` / `aclrtFreeHost`, or ACL VMM interfaces | FabricMem (A3) | HDK >=26.0 | Managed through ACL |
| Framework-managed memory | torch_npu, framework allocators | Inside inference frameworks | — | Register with `data_ptr()`; confirm alignment and lifecycle |

For details and performance comparisons, see [Calling HIXL: How to Allocate Memory](direct_usage.md#how-to-allocate-memory) and [Performance Analysis: Memory Types and Bandwidth](performance.md#memory-types-and-bandwidth).

## Key Default Values

| Item | Default | Notes |
| --- | --- | --- |
| `RdmaTrafficClass` | `132` | RoCE only |
| `RdmaServiceLevel` | `4` | RoCE only |
| `AutoConnect` | Disabled | Requires explicit `"1"` |
| `EnableUseFabricMem` | Disabled | Requires explicit `"1"` |
| `Connect` timeout | 1000 ms | At least 200 ms recommended |
| `TransferSync` timeout | 1000 ms | Increase for bulk transfers |
| `max_active_channels` | 128 | Each channel consumes 2 Streams |
| `multi_channel.num_workers` | 1 | 1 disables multiple channels |
| `multi_channel.split_batch_size` | 128 | A transfer is split when its buffer count exceeds this value |
| `max_transfer_count_per_batch` | 1920 | Maximum buffer count per internal transfer batch |
| `max_inflight_desc` | ~32 MB spillable pool by default | Maximum number of descriptors in flight at the same time when submitting transfer tasks (first effective mode per device wins); positive values enforce a strict `RESOURCE_EXHAUSTED` limit (without device mirror in host-memory mode), unset uses a ~32 MB pool that spills to temporary allocations when full (with best-effort ~32 MB device mirror in host-memory mode for multi-descriptor batches), and `-1` disables the pool |
| HCCL total connection timeout | 120 s | Default of `HCCL_CONNECT_TIMEOUT` |
| Registered regions per HIXL instance | No more than 4K recommended | Excessive registrations raise connection time and OOM risk |
| A2/A3 device-side listen port | 16666 | When `comm_resource_config.listen_port` is not configured |
| Mooncake `global_segment_size` | 1 GB aligned | Pooling and FabricMem scenarios |

## Sample Index

| Directory | Content |
| --- | --- |
| `examples/cpp` | HIXL C++ samples |
| `examples/python` | HIXL Python samples |
| `examples/third_parties/mooncake_store` | Mooncake Store integration samples |
| `benchmarks/hixl_benchmark` | HIXL Python benchmark (no build required) |
| `benchmarks/comm_benchmark` | Communication performance benchmark |
| `benchmarks/kv_benchmark` | KV Cache performance benchmark |
| `src/experimental/python/vllm_hixl_connector` | Experimental vLLM HIXL Connector |

## Documentation Index

| Document | Description |
| --- | --- |
| [Build guide](../build.md) | Compilation, installation, and local verification |
| [Quick start](../quick_start.md) | Shortest path to run the C++ sample |
| [FabricMem transfer mode design](../design/FabricMem_design.md) | Design of the FabricMem transfer mode |
| [LLM-DataDist supporting the HIXL transfer backend design](../design/llm-datadist_supporting_the_hixl_transfer_backend.md) | Design of LLM-DataDist delegating transfers to HIXL |
| [C++ interfaces](../api/cpp/README.md) | C++ interfaces of HIXL and HIXL CS |
| [Python interfaces](../api/python/README.md) | Python interfaces of HIXL |
| [HIXL error codes](../api/cpp/HIXL-error-code.md) | HIXL Engine error codes |
| [FabricMem mode](../FabricMem.md) | Principles, dependencies, and usage of FabricMem |
| [Sample guide](../../../examples/README_en.md) | Sample directory, environment requirements, and how to run |
| [Performance benchmarks](../../../benchmarks/README_en.md) | How to use the benchmarks |
| [HIXL doc bookshelf](../../../docs/README_en.md) | Technical articles, videos, and external resources |
| [Mooncake Store deployment](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/deployment/mooncake-store-deployment-guide.md) | Mooncake deployment modes, clients, and tuning |
| [Mooncake Ascend Direct Transport](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/design/transfer-engine/transport/ascend_direct_transport.md) | How Mooncake uses HIXL on Ascend |
| [vLLM-Ascend KV Pool](https://docs.vllm.ai/projects/ascend/zh-cn/latest/user_guide/feature_guide/kv_pool.html) | KV Cache pooling in vLLM-Ascend |
| [SGLang PD Disaggregation](https://docs.sglang.ai/advanced_features/pd_disaggregation.html) | SGLang PD disaggregation |
| [vllm_hixl_connector README](../../../src/experimental/python/vllm_hixl_connector/README_en.md) | Experimental lightweight HIXL Connector |

## FAQ

### What Is the Difference Between HIXL and HCCL

HCCL mainly provides collective communication, which usually requires both sides to participate together; HIXL provides point-to-point unilateral communication, where the initiator directly reads and writes memory registered by the peer. They target different scenarios and can be used together.

### Does HIXL Allocate Memory

No. HIXL only accesses registered memory by address; business memory is allocated, registered, and freed by users or frameworks.

### How Is Memory Shared in Compute-Storage Disaggregation

Usually Mooncake Store manages the memory pool: the storage process registers DDR segments, the Master maintains object and address mapping, and compute processes read and write directly through HIXL without copying through the Master. When using HIXL directly, both sides must register their own memory and exchange addresses.

### Does a Mooncake Standalone Storage Container Need Privileges

Storage containers hosting the DDR pool usually require privileged mode to lock and register Host memory and to access hugepages and devices. Least-privilege deployments must provide at least the `IPC_LOCK` and `SYS_RESOURCE` capabilities; the Mooncake deployment documentation prevails.

### How Many Cards Are Required at Minimum

Point-to-point transfer requires at least two endpoints, usually two Devices; on the same machine, two processes can also use different Devices. How many cards you need depends on your business deployment.

### Can It Work Across Machines

Yes. Cross-machine scenarios usually use network links such as RoCE; confirm device IPs, connectivity, TLS, and MTU configuration.

### Why Cannot Two Cards Ping Each Other on A3

A3 uses a dual-die-per-card architecture; the two dies on the same card are not interconnected by default. To use both dies, configure routes first; otherwise, select devices on different cards.

### Why Does HCCS Connection Establishment Fail

On A2, HCCS supports D2D only; using Host memory or non-D2D directions fails. A first address that is not 2 MB aligned can also cause connection failure.

### Why Does RoCE Connection Establishment Fail

Common causes: Host memory not allocated by `aclrtMallocHost`, MTU mismatch, TLS mismatch, or network connectivity problems.

### What to Do When Transferring Bulk Data Times Out

First confirm the link and network are healthy, then increase the `timeout_in_millis` of the interface appropriately. The default 1000 ms may not be enough for bulk cross-machine transfers.

### Can It Be Used on NVIDIA GPUs

HIXL targets Ascend devices and does not support NVIDIA GPUs.

### What if Logging Degrades Performance

Do not keep high-frequency INFO/DEBUG logs enabled for a long time in production environments. Enable them temporarily during troubleshooting and restore the default level once the problem is located.
