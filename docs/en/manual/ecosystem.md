# Ecosystem Integration

HIXL is usually called by upper-layer frameworks as the underlying transport capability. This chapter describes what must be prepared on the HIXL side and the typical integration paths for Mooncake, vLLM-Ascend, and SGLang. For framework installation, parameters, and internal implementation, refer to their official documentation.

## Where HIXL Sits in the Path

```text
Inference framework / KV Cache system
        |
        |  KV Cache read/write, memory registration, link establishment
        v
HIXL
        |
        |  HCCS / RoCE / UB links
        v
Ascend devices and network
```

The upper-layer framework decides "what to transfer and when"; HIXL decides "how to deliver the data to the peer efficiently".

## Mooncake

Mooncake can use HIXL as the KV Cache transfer backend on Ascend. The repository ships integration samples:

- Sample directory: `examples/third_parties/mooncake_store/python`
- Documentation: [Mooncake Store integration sample](../../../examples/third_parties/mooncake_store/python/README_en.md)
- Mooncake deployment guide: [Mooncake Store Deployment Guide](https://github.com/kvcache-ai/Mooncake/blob/main/docs/source/deployment/mooncake-store-deployment-guide.md)

### Deployment Modes

The Mooncake Store client has three forms for different scenarios:

| Form | Who owns the memory | Target scenario | Description |
| --- | --- | --- | --- |
| Embedded | Inference process | Single machine, quick verification | The inference process sets `global_segment_size > 0` and contributes memory |
| Dummy/Real Client | Real Client process | Multi-rank inference instances | One dummy client per rank and one real client per instance; dummy forwards over RPC, real owns memory and transfers |
| Standalone Store Service | Dedicated storage process | Compute-storage disaggregation, KV Cache pooling (recommended) | The storage process contributes DDR, compute processes set `global_segment_size=0` and use only compute and network resources |

For compute-storage disaggregation and pooling scenarios, prefer the standalone mode: storage nodes run `mooncake_store_service` or `mooncake_client`, and compute nodes access the storage pool through dummy clients. Compute processes no longer contribute device memory or host memory to the pool, and storage resources can scale independently.

### How Memory Is Shared in Compute-Storage Disaggregation

The Mooncake Store control plane and data plane are separated:

1. The Master Service maintains metadata, object locations, and space allocation, and is not on the data plane itself.
2. A storage node registers a contiguous DDR region with the Master, forming a segment in the global memory pool.
3. A compute node sets `global_segment_size=0` and only accesses pooled memory as a client.
4. When a compute node reads or writes an object, the Transfer Engine transfers directly between clients; on Ascend, the Transfer Engine uses HIXL's HCCS, RoCE, or UB capabilities, and HIXL handles registering and accessing the underlying memory.
5. The essence of cross-process sharing is therefore: the storage process registers the DDR pool, the Master provides object and address mapping, and compute processes read and write directly through HIXL, without copying data through the Master.

Without Mooncake, when calling HIXL directly, cross-process sharing requires both sides to register their own memory and exchange remote addresses; HIXL does not discover remote memory automatically. In FabricMem scenarios, Host memory can be exported as a shareable handle through `ExportToShareableHandle` so that other processes share the same physical memory; see the ADXL documentation for the interface.

### Storage Container Privileges and Hugepages

- Storage containers hosting the DDR pool usually require privileged mode (Docker `--privileged`, Kubernetes `securityContext.privileged: true`) to lock and register Host memory and access hugepages and devices.
- For least-privilege deployment, provide at least the `IPC_LOCK` and `SYS_RESOURCE` capabilities and reserve hugepages as described in the Mooncake documentation; the Mooncake deployment documentation and the actual environment prevail.
- When pooling a Store with `protocol=ascend`, reserve hugepages as described in the Mooncake documentation.
- `global_segment_size` must be 1 GB aligned.

### Preparing the HIXL Side

1. Install CANN and confirm that the devices can communicate. For version compatibility, see [Appendix](appendix.md#version-compatibility).
2. Enable the HIXL backend when building Mooncake. The integration sample in the repository recommends Mooncake `v0.3.7.post2`; vLLM-Ascend KV Pool scenarios require `0.3.11.post1` or later. Include the following build parameter:

   ```bash
   -DUSE_ASCEND_DIRECT=ON
   ```

3. Confirm that Mooncake can find the HIXL dependencies. Follow the Mooncake official documentation for build and installation steps.
4. Configure Ascend transfer in `mooncake.json`:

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

5. Choose the transfer mode for your workload:
   - HCCS by default, which supports D2D only.
   - For H2H, H2D, D2H, and other directions, enable RoCE or FabricMem. The samples select RDMA through `HCCL_INTRA_ROCE_ENABLE=1`, or enable FabricMem through `ASCEND_ENABLE_USE_FABRIC_MEM=1`.
   - A3 recommends `ASCEND_ENABLE_USE_FABRIC_MEM=1`; A2 usually requires `HCCL_INTRA_ROCE_ENABLE=1`.
   - Do not disable both RoCE and PCIe at the same time; otherwise, a link type configuration error is reported.
6. Inside containers, ensure `/etc/hccn.conf` exists or complete the mapping as described in the driver documentation.

### Running the Integration Sample

Run the following commands in the `examples/third_parties/mooncake_store/python` directory.

Start the Mooncake master:

```bash
mooncake_master \
  --enable_http_metadata_server=true \
  --http_metadata_server_host=0.0.0.0 \
  --http_metadata_server_port=8080
```

Configure the cluster and Mooncake Store parameters as in `config_example.yaml`, then run:

```bash
bash run.sh batch_put_get_sample.py --device_id=0 --schema="d2d" --rank=0
```

Common parameters:

| Parameter | Description |
| --- | --- |
| `device_id` | NPU device used by the current process, required |
| `schema` | Transfer type: `d2d`, `d2h`, `h2d`, `h2h` |
| `config` | Path to the YAML configuration file |
| `rank` | Unique identifier of the current process, in the range `[0, world_size - 1]` |
| `world_size` | Number of devices in the distributed cluster |
| `distributed` | Whether to enable the distributed cluster |
| `--use_dummy` | Use Dummy Client mode to connect to an independent Real Client process |

`schema` is case-insensitive.

The zero-copy interfaces covered by the sample include `batch_put_from`, `batch_get_into`, `batch_put_from_multi_buffers`, and `batch_get_into_multi_buffers`. Before use, complete memory registration through Mooncake Store's `register_buffer()`.

### Dummy / Real Client Example

Start the Real Client as an independent process:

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

Then add `--use_dummy` to the sample command.

## vLLM-Ascend

vLLM-Ascend has two typical paths: going through Mooncake, and using the experimental HIXL connector directly.

### Path 1: vLLM-Ascend -> Mooncake -> HIXL

This is the common path for KV Cache pooling and PD disaggregation. vLLM-Ascend manages KV Cache through Mooncake's connector and Store, and Mooncake's Ascend Direct Transport then calls HIXL for inter-device transfer.

Preparing the HIXL side:

1. Install CANN, confirm device connectivity, and prepare `/etc/hccn.conf` inside containers.
2. Install a Mooncake build that supports Ascend; the recommended version must satisfy vLLM-Ascend requirements. This documentation uses Mooncake `0.3.11.post1` or later.
3. Configure `mooncake.json`:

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

4. Start the master:

   ```bash
   mooncake_master --port 50088 --eviction_high_watermark_ratio 0.9 \
     --eviction_ratio 0.1 --default_kv_lease_ttl 11000
   ```

5. Set the link environment variables:
   - A3: `export ASCEND_ENABLE_USE_FABRIC_MEM=1`
   - A2: `export HCCL_INTRA_ROCE_ENABLE=1`

vLLM-Ascend uses the Mooncake Transfer Engine through the Mooncake connector; on Ascend, Mooncake's Ascend Direct Transport then calls HIXL to complete KV Cache transfer.

Key vLLM-side configuration:

- Use Mooncake as the KV transfer backend; the connector name and fields are governed by the vLLM-Ascend documentation.
- Configure Mooncake's `master_server_address`, `metadata_server`, and `protocol=ascend`.
- Set `ASCEND_ENABLE_USE_FABRIC_MEM=1` for A3; set `HCCL_INTRA_ROCE_ENABLE=1` for A2.

For complete parameters and scripts, see the [vLLM-Ascend KV Pool documentation](https://docs.vllm.ai/projects/ascend/zh-cn/latest/user_guide/feature_guide/kv_pool.html) and the [PD disaggregation documentation](https://docs.vllm.ai/projects/ascend/zh-cn/latest/developer_guide/Design_Documents/disaggregated_prefill.html).

Data path: vLLM-Ascend -> Mooncake -> Mooncake Ascend Direct Transport -> HIXL -> NPU device memory or DDR.

### Path 2: vLLM -> Experimental HIXL Connector -> HIXL

The HIXL repository provides an experimental lightweight vLLM V1 Connector: `src/experimental/python/vllm_hixl_connector`. It bypasses Mooncake; the Decode side directly pulls the Prefill side's KV Cache through a unilateral HIXL READ.

Characteristics:

- Control plane over ZMQ, data plane over HIXL, with the Decode side pulling actively.
- Supports different TP/DP configurations on the P/D sides, Prefill PP, PCP/DCP, GQA/MLA/sparse attention/hybrid architectures, and more.
- Located under `src/experimental/`, not built by default; the API and behavior may change. Not recommended for production environments.

Build and install:

```bash
bash build.sh --experimental
pip install <hixl wheel produced in build_out>
```

You can also skip the build and add `src/experimental/python` to `PYTHONPATH` to use the source package directly. Both P/D sides must use the same implementation.

Startup example (Prefill side):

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

On the Decode side, change `kv_role` to `kv_consumer` and keep the remaining configuration identical. When P/D are co-located on the same machine, the two sides must use different `kv_port` values. For port planning, complete parameters, and troubleshooting, see the [vllm_hixl_connector README](../../../src/experimental/python/vllm_hixl_connector/README_en.md).

## SGLang

SGLang uses HIXL through Mooncake, mainly along two paths: PD disaggregation and HiCache hierarchical caching.

### SGLang -> Mooncake -> HIXL

PD disaggregation scenarios use the Mooncake Transfer Engine:

```bash
python -m sglang.launch_server \
  --model-path <model> \
  --disaggregation-mode prefill \
  --disaggregation-transfer-backend mooncake \
  --disaggregation-bootstrap-port 8998
```

On the Decode side, change `--disaggregation-mode` to `decode`. On Ascend, the Mooncake Transfer Engine uses HIXL for inter-device transfer; the HIXL side still requires device connectivity, `protocol=ascend`, and the link environment variables.

HiCache hierarchical caching scenarios use Mooncake Store:

```bash
python -m sglang.launch_server \
  --model-path <model> \
  --enable-hierarchical-cache \
  --hicache-storage-backend mooncake \
  --hicache-storage-backend-extra-config '{"master_server_address": "127.0.0.1:50051", "metadata_server": "http://127.0.0.1:8080/metadata", "global_segment_size": "4gb", "protocol": "ascend"}'
```

When using standalone storage, configure the dummy client on the SGLang side:

```bash
--hicache-storage-backend-extra-config '{"standalone_storage": true, "client_server_address": "127.0.0.1:50052"}'
```

Data path: SGLang -> Mooncake Transfer Engine / Mooncake Store -> HIXL -> NPU device memory or DDR. Ascend scenarios require Mooncake to use Ascend Direct, usually by setting `protocol` or `MOONCAKE_PROTOCOL` to `ascend`.

Reference documentation:

- [SGLang PD Disaggregation](https://docs.sglang.ai/advanced_features/pd_disaggregation.html)
- [SGLang HiCache](https://docs.sglang.io/advanced_features/hicache_design.html)
- [SGLang Mooncake Store documentation](https://github.com/sgl-project/sglang/blob/main/python/sglang/srt/mem_cache/storage/mooncake_store/README.md)

## Mapping Framework Configuration to HIXL Concepts

| Framework-side configuration | Corresponding HIXL concept | Checkpoint |
| --- | --- | --- |
| Transfer backend, protocol | `protocol_desc`, HCCS/RoCE/UB | Whether the chip and direction are supported |
| Listen address | `local_engine` | IP, port, whether acting as a Server |
| Memory registration | `RegisterMem` | Alignment, memory type, count limit |
| Timeout | `timeout_in_millis` | Increase appropriately for cross-machine and large transfers |
| Pooled memory | Mooncake `global_segment_size`, `register_buffer` | 1 GB alignment, privileged container, hugepages, NUMA |

## Integration Checklist

Before integrating HIXL into any framework, confirm each item:

| Check item | What to confirm |
| --- | --- |
| CANN environment | `set_env.sh` sourced, version meets the requirements |
| Devices | Devices are visible and not occupied by other processes |
| Connectivity | Sender and receiver devices can ping each other, TLS configuration is consistent |
| MTU | In heterogeneous scenarios, both sides use the same MTU |
| Transfer direction | The selected link supports the target direction, for example HCCS on A2 supports D2D only |
| Memory | Registered; address alignment and allocation method meet the requirements |
| Link establishment | HIXL identities, IPs, and ports match on both ends; check connection results one by one |
| Resources | Registered memory count and size are within limits; link count is within the limit |
| Pooling | Storage container privileges, hugepages, `global_segment_size` alignment, and NUMA affinity |
| Logs | Necessary logs are enabled; return codes and context can be obtained on failure |

## Next Steps

- Abnormalities after integration: [Troubleshooting](troubleshooting.md)
- Performance below expectations after integration: [Performance Analysis and Tuning](performance.md)
- Query interfaces and parameters: [Appendix](appendix.md)
