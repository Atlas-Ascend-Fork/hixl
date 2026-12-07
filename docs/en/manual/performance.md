# Performance Analysis and Tuning

Performance problems are usually not as simple as "one parameter was misconfigured". Define metrics and establish a baseline first, then run single-variable comparisons, and only then adjust configuration.

## Define What You Want to Measure

| Metric | Meaning | Focus |
| --- | --- | --- |
| Bandwidth | Data transferred per unit of time, usually in GB/s | Bulk data transfer capability |
| Latency | Time from initiating to completing one transfer | Small packets, control plane, connection overhead |
| Throughput | Requests or transfers completed per unit of time | Overall capability in concurrent scenarios |
| TTFT | Time to first token | Whether the Prefill stage and KV Cache pull slow down the first token |
| TBT | Interval between adjacent generated tokens | Whether the Decode stage is disturbed by transfer or scheduling |

HIXL directly affects bandwidth and transfer latency, which ultimately shows up in TTFT, TBT, and overall throughput. When locating problems, distinguish "HIXL transfers slowly" from "upper-layer scheduling is slow".

## Establish a Baseline

### Quick Baseline (Recommended, No Build Required)

HIXL provides the Python benchmark `benchmarks/hixl_benchmark`, which works with a full CANN package installation and does not require building the C++ benchmark. It supports single-machine dual-card and dual-machine modes, covers 8 transfer directions, and supports transport paths such as `hccs`, `roce:device`, `roce:host`, `uboe`, `ub_rtp`, `ub_ctp`, and `ub_mem`.

Environment requirements: Python 3.12, CANN >=9.2.0; source the CANN environment variables before running.

```bash
source /usr/local/Ascend/ascend-toolkit/set_env.sh

# Single machine, dual cards; defaults: D2rD, 16K:2M blocks, 128M transfer size
python3 benchmarks/hixl_benchmark/hixl_benchmark.py

# Specify direction, transport, and block sizes
python3 benchmarks/hixl_benchmark/hixl_benchmark.py \
  --device 0,1 --direction D2rD --transport hccs \
  --block_sizes 16K:2M --transfer_size 128M
```

Dual-machine mode:

```bash
# Server side
python3 benchmarks/hixl_benchmark/hixl_benchmark.py --listen

# Client side
python3 benchmarks/hixl_benchmark/hixl_benchmark.py --remote <server_ip>
```

The output includes `BW peak[GB/sec]`, `BW average[GB/sec]`, and `Data verify` for each block size. For complete parameters, see the [HIXL Python Benchmark](../../../benchmarks/hixl_benchmark/README_en.md).

When you need CSV/JSON results, more direction combinations, or finer statistics, use the C++ benchmark below.

### Full Protocol/Direction Benchmark (Build Required)

The repository provides two kinds of C++ benchmarks, communication and KV Cache; see the [benchmark guide](../../../benchmarks/README_en.md).

Build:

```bash
bash build.sh --examples
```

Run the full suite on a single machine:

```bash
bash benchmarks/run_all_bench.sh
```

Common parameters:

```bash
# Adjust repetition loops and devices
bash benchmarks/run_all_bench.sh --loops 10 --device-ids 0,1,2,3,4,5,6,7

# Specify the platform
bash benchmarks/run_all_bench.sh --platform a3

# Set the communication benchmark base port (default: 17000)
bash benchmarks/run_all_bench.sh --base-hixl-port 17000

# Run only communication, or only KV
bash benchmarks/run_all_bench.sh --skip-kv
bash benchmarks/run_all_bench.sh --skip-comm

# Pass options to HIXL Initialize
bash benchmarks/run_all_bench.sh --hixl-option 'LocalCommRes={"version":"1.3"}'

# Scan block sizes only (communication benchmark launcher)
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py \
  --direction D2rD --transport hccs --block_sizes 16K:2M --transfer_size 128M
```

After the run, `benchmarks/perf.md` is generated with performance tables and line charts for the current platform. Benchmarks must be executed in the repository root; relative paths and the default output directory depend on the working directory.

Unit conventions: K/M/G/T in parameters such as `--block_sizes` are parsed as 1024-based; bandwidth in GB/s is decimal, that is, 1 GB = 10^9 bytes. The default transport of the KV benchmark varies with the platform: `roce` on A2, `fabric_mem` on A3, and `ub` on Ascend 950PR&950DT.

For dual-machine scenarios, use the communication benchmark launcher and specify the target and initiator separately:

```bash
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py --role=target --host <target_ip>
python3 benchmarks/comm_benchmark/scripts/run_comm_benchmark.py --role=initiator --target-host <target_ip>
```

Note that `run_all_bench.sh` supports single machines only; for dual machines, use the `--role=target|initiator` mode of `run_comm_benchmark.py`, where the initiator specifies the target machine IP through `--target-host`.

## Analyzing Transfer Directions

Direction names in the benchmarks follow "source → remote target" from the initiator's point of view:

| Direction | Initiator local | Peer | Operation |
| --- | --- | --- | --- |
| D2rD | Device | Device | write |
| rD2D | Device | Device | read |
| D2rH | Device | Host | write |
| rH2D | Device | Host | read |
| H2rH | Host | Host | write |
| rH2H | Host | Host | read |
| H2rD | Host | Device | write |
| rD2H | Host | Device | read |

The same direction can perform very differently on different links; always keep "direction, link, and data volume" identical when comparing.

## Memory Types and Bandwidth

HIXL memory is allocated by users or frameworks, and the allocation method affects the available links and final bandwidth. The following table shows representative values from [performance.md](../../../benchmarks/performance.md) in the repository.

| Platform/link | Representative D2D bandwidth | Representative Host-direction bandwidth | Notes |
| --- | --- | --- | --- |
| A3 FabricMem | About 165-180 GB/s | About 32-92 GB/s, varies by direction | Preferred for intra-SuperPoD Host access |
| A3 HCCS | About 160-165 GB/s | H2rD about 60 GB/s, rD2H about 54 GB/s | A3 HCCS supports H2rD/rD2H |
| A3 RoCE | About 24 GB/s | About 24 GB/s | Cross-machine scenarios |
| Ascend 950PR&950DT UB_RTP / UBOE | About 43-45 GB/s | About 35-38 GB/s | Single machine and SuperPoD |
| A2 HCCS | About 20-27 GB/s | Host directions not supported | A2 HCCS supports D2D only |
| A2 RoCE | About 24 GB/s | About 18-24 GB/s | Host directions require RoCE |

Conclusions:

- Prefer Device memory with intra-node high-speed links for D2D. FabricMem/HCCS on A3 and UB on Ascend 950PR&950DT are usually faster than cross-machine RoCE.
- Host memory suits pooling, cross-machine, and paths that involve the CPU, but is usually slower than D2D; FabricMem on A3 can significantly improve Host access.
- Pay attention to NUMA affinity for Host memory; cross-NUMA access increases latency and reduces bandwidth.
- HCCS on A2 does not support Host directions; Host transfers must go over RoCE.
- For complete data, block sizes, and dual-machine results, see [performance.md](../../../benchmarks/performance.md).

## Performance Analysis in Practice

Performance analysis can proceed in the order "define the problem → establish a baseline → collect data → read the data → locate the bottleneck → tune and verify".

### Step 1: Define the Problem

- Is it low bandwidth, high latency, long-tail jitter, or low overall throughput?
- Is the impact single-machine or cross-machine, one direction or all directions, one card or multiple cards?
- What are the business metrics: TTFT, TBT, or throughput? What fraction of the end-to-end latency is HIXL transfer?

### Step 2: Establish a Baseline

Run baselines with the same direction, link, and data volume, and keep `perf.md`, CSVs, and PNGs. At minimum, record:

- Platform, CANN/HDK versions, and device IDs.
- transport, direction, block size, and transfer size.
- Synchronous/asynchronous mode, concurrency, and channel count.
- `bandwidth_gbps`, `avg_latency_us`, `error_count`, and `consistency`.

### Step 3: Collect Runtime Data

- **In-application timing**: record time around `TransferSync` and compute bandwidth as `total bytes / elapsed`; for asynchronous transfers, record submission and completion times, noting that polling `GetTransferStatus` itself has overhead.
- **HIXL profiling**: collect with CANN msProf and enable the ACL API/Profiling dimensions. HIXL appears in the timeline as `hixlOpBatchRead` and `hixlOpBatchWrite`, showing the start and end of each batched transfer.
- **System side**: `npu-smi info` for device utilization and status; `hccn_tool -link -g`, `hccn_tool -ping -g`, and `hccn_tool -tls -g` for links, connectivity, and TLS.
- **Logs**: transfer duration, byte counts, error codes, and consistency results in HIXL logs.

### Step 4: Read the Data

- **Bandwidth vs block size curve**: small packets show protocol and call overhead; large packets show how close you are to the link limit.
- **Average latency and long tail**: normal averages with high long tails point to retransmission, congestion, or resource contention.
- **Errors and consistency**: abnormal `error_count` or `consistency` drags down effective bandwidth; do not look at averages alone.
- **Direction and link comparison**: compare D2D, Host directions, and HCCS/RoCE/UB at the same data volume to confirm the link was not misselected.
- **Host memory**: check NUMA affinity; cross-NUMA noticeably reduces bandwidth.

### Step 5: Locate the Bottleneck

| Symptom | Likely bottleneck | How to verify |
| --- | --- | --- |
| Low small-packet bandwidth, normal for large packets | Call and protocol overhead | Merge into batched submissions; evaluate multiple channels |
| Stable but below-expected bandwidth | Link or hardware limit | Compare with [performance.md](../../../benchmarks/performance.md) on the same platform |
| Normal average, long-tail jitter | Retransmission, congestion, resource contention | Check RDMA retries, concurrency, and Stream usage |
| Only Host directions are slow | NUMA or link restriction | Pin cores, check NUMA; evaluate FabricMem on A3; use RoCE on A2 |
| Business is slow but HIXL transfers are fast | Upper-layer scheduling or computation | Compare HIXL profiling with end-to-end duration |
| Degrades as concurrency rises | Stream or channel resources exhausted | Reduce `max_active_channels` or `num_workers` |

### Step 6: Tune and Verify

1. Change one variable at a time, and record the configuration and data.
2. Re-run the same benchmark and compare bandwidth, average latency, long tail, and error count.
3. Verify in the business scenario whether TTFT, TBT, or throughput improves.
4. Run stability checks to see whether timeouts, resource exhaustion, or memory growth appear over long runs.

### How to Read Benchmark Output

- **`perf.md`**: tables and line charts aggregated by platform, link, direction, and block size.
- **CSV**: `comm_result_*.csv`, with fields including `bandwidth_gbps`, `ops_per_sec`, `avg_latency_us`, `p99_us`, `error_count`, and `consistency`. The exact statistical definition of `p99_us` is governed by the current version.
- **JSONL**: one record per line, suitable for secondary analysis.
- **KV CSV**: includes fields such as `put_bandwidth_gbps`, `get_bandwidth_gbps`, `put_avg_us`, `get_avg_us`, `put_p99_us`, `get_p99_us`, and `total_bytes`.
- **PNG**: `plot_comm_benchmark.py` generates bandwidth and P99 charts, and `plot_kv_benchmark.py` generates KV charts.
- **Note**: `total_bytes` is the sum of bytes actually transferred, not "single-key size × key count".

### Viewing HIXL with msProf

HIXL registers two profiling types, `hixlOpBatchRead` and `hixlOpBatchWrite`, reported together with the ACL API/Profiling switches. After collecting an application with CANN msProf, filter the timeline by these two types to observe the start, end, and duration of each batched READ/WRITE, then compare with end-to-end request duration to determine whether the bottleneck is in HIXL transfer.

For msProf collection commands, dimensions, and result parsing, refer to the CANN tool documentation.

## Main Factors Affecting Performance

| Factor | Impact | How to judge |
| --- | --- | --- |
| Link and protocol | HCCS, RoCE, and UB differ noticeably in bandwidth and latency | Compare different transports under the same direction |
| Chip and generation | A2, A3, and Ascend 950PR&950DT differ in capabilities and supported directions | Confirm the link support matrix first |
| Memory type and allocation method | Device, Host, and FabricMem take different paths | Compare D2D, D2H, and H2D, and confirm the allocation method meets link requirements |
| Data block size | Too small and protocol overhead dominates; too large and concurrency drops | Sweep block sizes and watch the bandwidth curve |
| Concurrency | Insufficient concurrency underutilizes bandwidth; excessive concurrency causes contention | Adjust request count, channel count, and Stream count |
| Synchronous/asynchronous | Synchronous calls block the initiator; asynchronous calls can overlap with computation | Compare `TransferSync` with `TransferAsync` |
| Batched submission | Turning many small calls into one batched call reduces overhead | Merge `op_desc` entries |
| Registration count | Excessive registrations increase connection time and memory pressure | Control the number of registered regions |
| Network quality | Packet loss, retransmission, and MTU mismatch noticeably affect RoCE | Check retry and timeout statistics |
| NUMA affinity | Host memory crossing NUMA increases latency | Allocate Host memory on NPU-affine nodes |
| Pooled deployment | Standalone storage, privileged containers, hugepages, and `global_segment_size` affect usable bandwidth | Check the Mooncake deployment and container privileges |

## Common Tuning Methods

| Method | Configuration | Target scenario | Notes |
| --- | --- | --- | --- |
| Select an appropriate protocol | `protocol_desc` | Direction or bandwidth mismatched with the current link | Confirm the chip and transfer direction support the protocol first |
| Prefer Device memory | Use Device memory and D2D where possible | Insufficient bandwidth | Host memory is usually slower than D2D |
| Set NUMA affinity | Bind Host memory to NPU-affine nodes | Insufficient Host-direction bandwidth | Requires OS and container cooperation |
| Enable FabricMem | `EnableUseFabricMem = "1"` | Accessing remote Host memory inside an A3 SuperPoD | A3 only; version requirements must be met; configuration must be consistent across all nodes |
| Multi-channel concurrency | `multi_channel.num_workers` | Insufficient small-packet bandwidth | Range 1 to 16, recommended no more than 8; consumes more threads and Streams |
| Adjust active channels | `max_active_channels` | Insufficient channels or tight Stream resources | Range 1 to 8192, default 128; each channel consumes 2 Streams |
| Use asynchronous transfer | `TransferAsync` / `transfer_async` | Needs to overlap with computation | Query status and release requests promptly |
| Merge batched transfers | Submit multiple `op_desc` entries in one call | Many small blocks | Keep transfer types consistent within one batch |
| Adjust RDMA priority | `RdmaTrafficClass`, `RdmaServiceLevel` | Multiple workloads sharing the network | Requires network-side planning |
| Adjust RDMA retries | `HCCL_RDMA_RETRY_CNT`, `HCCL_RDMA_TIMEOUT` | Network jitter | Too large to react, too small to stay connected |
| Increase transfer timeout | `timeout_in_millis` on the interface | Large data volumes, cross-machine | The default 1000 ms may not be enough for bulk transfers |

## Suggestions for Typical Scenarios

### Many Small Packets, Bandwidth Stuck

Check protocol overhead and concurrency first:

1. Sweep block sizes to confirm whether the current block size is too small.
2. Merge small blocks into batched submissions to reduce per-call and protocol overhead.
3. Evaluate `multi_channel.num_workers` to raise small-packet concurrency.
4. Check whether Host memory or cross-NUMA access introduces extra path overhead.

### Bulk Transfer Below Expectations

1. Confirm the right link was selected, for example HCCS instead of RoCE.
2. Confirm the transfer direction is supported by the current link.
3. Check whether the peer is the bottleneck, for example single-threaded processing or insufficient memory bandwidth.
4. Compare synchronous and asynchronous modes to confirm the initiator is not blocked.
5. Confirm the transfer volume is large enough to avoid measurement error.

### Slow Host Memory Access Inside an A3 SuperPoD

Evaluate the FabricMem mode. It significantly improves intra-SuperPoD D2RH and RH2D bandwidth, but requires A3 plus the HDK, CANN, and LingQu versions, and consistent configuration across all nodes.

### Insufficient Bandwidth in Disaggregated and Pooled Scenarios

1. Confirm the storage container has the required privileges (privileged mode or least-privilege capabilities) and that hugepages are reserved per the Mooncake documentation.
2. Confirm `global_segment_size` is 1 GB aligned and set to 0 on compute nodes in standalone mode.
3. Confirm Host memory is allocated on NPU-affine NUMA nodes.
4. Evaluate FabricMem on A3; Host directions on A2 require RoCE.
5. Confirm the data path is direct client-to-client transfer, not copies through the Master or other intermediate processes.

### RoCE Cross-Machine Latency Jitter

1. Check packet loss, retransmission, and MTU.
2. Adjust `HCCL_RDMA_RETRY_CNT` and `HCCL_RDMA_TIMEOUT` according to network quality.
3. Confirm TLS and QoS configuration matches the network plan.
4. Distinguish transfer latency from upper-layer scheduling latency.

### Performance Degrades as Concurrency Rises

1. Check whether `RESOURCE_EXHAUSTED` (Stream exhaustion) was triggered.
2. Reduce `max_active_channels` or `num_workers`.
3. Check whether too much memory was registered, raising connection and lookup overhead.
4. Watch for lock contention or single-point bottlenecks.

## How to Run Comparison Experiments

1. Fix the environment: same devices, same versions, same network configuration.
2. Fix data volume and direction: change only one variable at a time.
3. Run multiple rounds per configuration and take the median or the stable range.
4. Record bandwidth, latency, and error codes together; do not judge by throughput alone and miss failed retries.
5. Keep the raw CSVs and logs for reproducibility.

Do not draw conclusions from a single run, and do not keep high-frequency logs enabled on performance-sensitive paths for a long time.

## Verification and Regression

After tuning, do at least three things:

- Re-run the same benchmark to confirm the gain is not measurement noise.
- Verify in the business scenario that TTFT, TBT, or throughput actually improved.
- Run stability checks to see whether timeouts, resource exhaustion, or memory growth appear over long runs.

## Next Steps

- Troubleshoot abnormalities first: [Troubleshooting](troubleshooting.md)
- Query default values and environment variables: [Appendix](appendix.md)
