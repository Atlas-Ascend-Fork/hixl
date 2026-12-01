# Troubleshooting

Most HIXL problems can be located in the order "environment → devices and network → initialization → memory → link establishment → transfer → release". Confirm the lower layer is healthy before looking at the upper layer; this is usually faster than guessing at interface parameters.

## Ask Three Questions First

1. Does it fail in all scenarios, or only for a specific direction, a specific framework, or a specific machine?
2. Does the failure occur during initialization, link establishment, transfer, or release?
3. Can it be reproduced with a minimal sample (for example, `hixl_example_quickstart`)?

The answers to these three questions usually narrow the problem down to a single layer.

## Collect This Information First

Prepare the following materials before troubleshooting; it noticeably shortens the time to locate a problem:

| Information | How to obtain |
| --- | --- |
| Chip model and count | `npu-smi info` |
| CANN version | Check the CANN installation directory or version files |
| HDK and driver versions | `npu-smi info` or driver installation information |
| Device IPs | `hccn_tool -i <id> -ip -g`, `hccn_tool -i <id> -vnic -g` |
| Connectivity | `hccn_tool -i <id> -ping -g address <peer_ip>` |
| TLS status | `hccn_tool -i <id> -tls -g` |
| Environment variables | `env`; focus on `HCCL_*` and `ASCEND_*` |
| Return codes | Print interface return values and `aclGetRecentErrMsg()` |
| Logs | Host logs, Device logs, business logs |

Also prepare a minimal reproduction case, such as `hixl_example_quickstart` or the sample in `examples` closest to your scenario. A minimal case that reproduces the problem is easier to analyze than full business logs.

## Layered Troubleshooting

### Layer 1: Environment and Versions

- Whether `source /usr/local/Ascend/cann/set_env.sh` was executed, or the environment of the actual installation path was loaded.
- Whether the CANN version meets the HIXL requirements. Building requires CANN 9.1.0 or later (governed by the `version.cmake` of the corresponding branch); running requires 8.5 or later.
- Whether the HIXL library, headers, and Python package come from the same version.
- Whether devices are accessible inside the container, that is, whether `/dev/davinci*` is visible.
- Whether `hccn_tool` is accessible inside the container, and whether `/etc/hccn.conf` is mapped.

### Layer 2: Devices and Network

Check in order:

1. Whether devices are occupied: `npu-smi info`.
2. Whether device IPs are correct: `hccn_tool -i <id> -ip -g`.
3. Whether the two cards can reach each other: `hccn_tool -i <a> -ping -g address <ip_b>`.
4. Whether TLS is consistent: `hccn_tool -i <id> -tls -g`.
5. Whether MTU is consistent: in heterogeneous scenarios, both sides must use the same MTU.
6. Whether the wrong A3 die was selected: the two dies on the same card are not interconnected by default; routes must be configured before use.

If `hccn_tool` is missing, first check whether the driver tools were mapped when the container was created. You can symlink `/usr/local/Ascend/driver/tools/hccn_tool` to `/usr/bin/hccn_tool`, or add the tool directory to `PATH`.

### Layer 3: Initialization

- Whether `local_engine` is unique among the parties involved. Do not use loopback IPs in multi-instance scenarios; they easily cause conflicts.
- On the side that must act as a Server, whether the port is greater than 0 and not already occupied.
- Whether `options` is valid JSON, and whether field names and values are within the supported range.
- Whether the selected protocol or feature is supported by the current chip; for example, FabricMem supports only Atlas A3 series products and Ascend 950PR&950DT series products inside a SuperPoD, and Ascend 950PR&950DT does not support HCCS.
- Whether other interfaces were called before `Initialize`.

### Layer 4: Memory Registration

- Whether addresses and lengths are valid, and whether addresses are aligned.
- Whether `MemType` matches the actual memory type.
- Whether the memory to be accessed remotely is registered on both ends.
- Whether the registration count is too large. Keep registered regions per HIXL instance at no more than 4K.
- Device RoCE (`roce:device`): `aclrtMallocHost` is recommended for Host memory for the best performance.
- Host RoCE (`roce:host`, Ascend 950PR&950DT): do not register Host memory allocated by `aclrtMallocHost` or VMM interfaces; use `malloc` or pinned hugepages instead; other methods are unrestricted.
- A3 FabricMem on HDK 25.5 must use `AdxlEngine::MallocMem`; on HDK 26+, `aclrtMallocHost`/`aclrtFreeHost` or ACL VMM interfaces can be used.
- Whether first addresses are 2 MB aligned in D2D HCCS scenarios.
- Whether Host memory is allocated on the NPU-affine NUMA node.

### Layer 5: Link Establishment

- Whether the peer has completed `Initialize` and memory registration.
- Whether `remote_engine` matches the peer.
- Whether the IP and port are reachable, and whether a firewall or security group blocks them.
- Whether the Server is really listening, and whether the port is occupied by another process. Check with `ss -lntp | grep <port>` or `netstat -lntp | grep <port>`.
- Whether the timeout is too short; increase it appropriately for cross-machine scenarios.
- Whether the number of links exceeds the link count limit.
- Whether `hccn.conf` is mapped or the `hccn_tool` path is configured inside the container.

### Layer 6: Transfer

- Whether a link has been established, or whether the channel pool or `AutoConnect` is enabled.
- Whether the transfer direction is supported by the current link. For example, HCCS on A2 supports D2D only.
- Whether local and remote addresses are registered in their respective processes.
- Whether all `op_desc` entries in a batch transfer use the same transfer type.
- Whether memory type, address alignment, and link match; for example, HCCS requires 2 MB alignment; Device RoCE recommends `aclrtMallocHost`, Host RoCE recommends pinned hugepages.
- Whether the timeout is sufficient; the default 1000 ms may not be enough for large data volumes.
- Whether Stream resources are exhausted; wait for resources to be released or reduce concurrency.

### Layer 7: Release

- Whether links are disconnected before memory is deregistered.
- Whether the Server exits only after all Clients disconnect.
- Whether `Finalize` is called concurrently, or concurrently with other interfaces.
- Whether error exit paths miss releases, leaving insufficient resources for the next run.

## Quick Reference for Error Codes

### HIXL Return Codes

| Error code | Meaning | Direction to handle |
| --- | --- | --- |
| `SUCCESS` (0) | Success | No action needed |
| `PARAM_INVALID` (103900) | Invalid parameter | Check addresses, lengths, types, options, and the interface calling order |
| `TIMEOUT` (103901) | Timeout | Check links and network, increase the timeout appropriately, keep the logs at hand |
| `NOT_CONNECTED` (103902) | No link established | Call `Connect` first, or confirm the channel pool is enabled and the link is available |
| `ALREADY_CONNECTED` (103903) | Duplicate connection | Avoid duplicate `Connect` calls; reuse the existing link |
| `NOTIFY_FAILED` (103904) | Notification failed | Reserved error code, currently not returned in practice |
| `UNSUPPORTED` (103905) | Unsupported parameter or interface | Check whether the chip, protocol, and option combination is supported |
| `FAILED` (503900) | Generic failure | Collect Host/Device logs and the return code context |
| `RESOURCE_EXHAUSTED` (203900) | Resources exhausted | Currently mainly Stream resources; reduce concurrency or wait for release |

## Logs and Environment Variables

| Variable | Purpose |
| --- | --- |
| `ASCEND_SLOG_PRINT_TO_STDOUT` | Print logs to standard output for collection inside containers |
| `HCCL_INTRA_ROCE_ENABLE` | Controls whether the intra-Server path uses RoCE; samples commonly use `1` to select RDMA |
| `HCCL_RDMA_TC` / `HCCL_RDMA_SL` | RoCE traffic class and service level |
| `HCCL_RDMA_RETRY_CNT` / `HCCL_RDMA_TIMEOUT` | RDMA retry count and timeout; set according to network quality |
| `HCCL_CONNECT_TIMEOUT` | Total HCCL connection timeout, 120 s by default |
| `HCCL_INTRA_PCIE_ENABLE` | Controls the PCIe path; do not disable it together with `HCCL_INTRA_ROCE_ENABLE` |

For log level switches, refer to the CANN logging documentation. Do not keep high-frequency INFO/DEBUG logs enabled for a long time in production environments, to avoid performance impact.

## Common Symptoms

| Symptom | Possible cause | Direction to handle |
| --- | --- | --- |
| `hccn_tool: command not found` | Driver tools not mapped into the container | Symlink the tool or add it to `PATH` |
| Ping fails | Inconsistent link, route, TLS, or MTU | Check network configuration item by item |
| `Connect` times out | Server not listening, wrong IP/port, firewall | Confirm the listening port and reachability |
| Transfer returns `NOT_CONNECTED` | No link, or the link was cleaned up | Establish the link first, or check the channel pool |
| `RegisterMem` returns a parameter error | Invalid address/length, type mismatch, misalignment | Check the memory description and alignment |
| `RESOURCE_EXHAUSTED` returned | Stream resources exhausted | Reduce concurrency or wait for resources to be released |
| HCCS connection fails on A2 | First address not 2 MB aligned, or Host memory used | Adjust alignment and memory type |
| Device RoCE connection fails | Host memory not from `aclrtMallocHost`, or MTU/TLS mismatch | Device RoCE recommends `aclrtMallocHost`; check MTU/TLS |
| Host RoCE connection fails | Memory from `aclrtMallocHost` or VMM interfaces, or MTU/TLS mismatch | Switch to `malloc`/pinned hugepages; check MTU/TLS |
| A3 FabricMem connection fails | HDK 25.5 without `AdxlEngine::MallocMem`, or version/LingQu mismatch | Check against the version table; use MallocMem on older versions |
| Two cards unreachable on A3 | Two dies on the same card selected; they are not connected by default | Switch devices, or configure routes between the dies first |
| Mooncake fails for non-D2D | RoCE or FabricMem not enabled | Set `HCCL_INTRA_ROCE_ENABLE=1` or `ASCEND_ENABLE_USE_FABRIC_MEM=1` |
| `Initialize` fails | Invalid options, insufficient resources, or unmet environment | Check options, versions, and device status |
| Mooncake master unreachable | Wrong master address, port, or metadata configuration | Check `master_server_address`, `metadata_server`, and the network |
| Storage node fails to register DDR | Insufficient container privileges, hugepages not reserved, memlock limited | Use a privileged container or `IPC_LOCK`/`SYS_RESOURCE`, reserve hugepages, check `ulimit -l` |
| Compute node also contributes memory | `global_segment_size` not set to 0 in standalone mode | Set it to 0 on compute nodes; storage nodes provide the DDR |
| vLLM HIXL Connector import fails | Built without `--experimental`, or P/D `PYTHONPATH` mismatch | Rebuild and install; both P/D use the same implementation |
| SGLang fails to connect to Mooncake | Wrong `protocol`, master address, or standalone client address | Check the Mooncake configuration and network |
| Low pooled bandwidth | Host path, cross-NUMA, or A2 HCCS not supporting Host directions | Set NUMA affinity; evaluate FabricMem on A3; use RoCE on A2 |

## Ecosystem Integration Problems

| Symptom | Check first |
| --- | --- |
| Mooncake fails to start | Whether `protocol` is `ascend`, whether `/etc/hccn.conf` is mapped, whether the driver and CANN are healthy |
| Mooncake storage node cannot register DDR | Whether the container is privileged or has sufficient capabilities, whether hugepages are reserved, whether `ulimit -l` is sufficient |
| Compute node memory swallowed by the pool | Whether `global_segment_size` is set to 0 in standalone mode |
| vLLM-Ascend / SGLang cannot find HIXL | Whether Mooncake was built with `USE_ASCEND_DIRECT=ON`, whether the HIXL library is in `LD_LIBRARY_PATH` |
| vLLM HIXL Connector fails to load | Whether `bash build.sh --experimental` was executed, whether `PYTHONPATH` matches on both P/D sides |
| SGLang standalone storage connection fails | Whether `standalone_storage` and `client_server_address` match the Real Client |

## Next Steps

- Verify performance after the problem is fixed: [Performance Analysis and Tuning](performance.md)
- Query default values and environment variables: [Appendix](appendix.md)
