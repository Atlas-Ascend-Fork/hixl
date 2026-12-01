# Calling HIXL Directly

This chapter describes how to call the HIXL Engine directly in your own program for point-to-point transfer. It suits the scenario "I already know the local address and the remote address, and only need an efficient channel".

> The code in this chapter illustrates the calling order, with function shells, error handling, and some resource release details omitted. For complete runnable code, refer to the samples listed at the end of this chapter.

## Five-Step Workflow

For both C++ and Python, the calling order boils down to five steps:

| Step | What to do | Key interfaces |
| --- | --- | --- |
| 1. Initialize | Create the engine, specifying the local identity and optional configuration | `Initialize` / `initialize` |
| 2. Register memory | Register the local memory to transfer with HIXL | `RegisterMem` / `register_mem` |
| 3. Establish a link | Establish the control-plane link with the remote HIXL | `Connect` / `connect` |
| 4. Transfer | Issue READ or WRITE, optionally in batches | `TransferSync` / `transfer_sync`, `TransferAsync` / `transfer_async` |
| 5. Release | Disconnect, deregister memory, destroy the engine | `Disconnect`, `DeregisterMem`, `Finalize` |

Before a transfer, both sides must complete initialization and memory registration. The initiator also needs to know the remote HIXL identity and the remote memory address.

## Step 1: Initialization

During initialization, specify the local HIXL identity `local_engine` in the format `host_ip:host_port` or `host_ip`:

- When a port is configured and the port is greater than 0, this side acts as a Server and listens on the port.
- When no port is configured or the port is less than or equal to 0, this side acts as a Client and does not listen.
- Loopback IPs are not recommended; they easily cause conflicts in multi-instance scenarios.

C++:

```cpp
#include <map>
#include <vector>
#include "acl/acl.h"
#include "hixl/hixl.h"

using namespace hixl;

aclrtSetDevice(0);

std::map<AscendString, AscendString> options;
options[OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"comm_resource_config.protocol_desc": ["hccs:device"]})";

Hixl engine;
Status ret = engine.Initialize("127.0.0.1:16000", options);
```

Python:

```python
import torch
import hixl

torch.npu.set_device(0)

options = {"GlobalResourceConfig": '{"comm_resource_config.protocol_desc": ["hccs:device"]}'}
engine = hixl.Hixl()
ret = engine.initialize("127.0.0.1:16000", options)
```

The Python scenario requires `torch`/`torch_npu`, and the device must be set before `initialize`; otherwise HIXL may not obtain the correct device context. Replace the `0` in `torch.npu.set_device(0)` with the device actually in use.

`protocol_desc` restricts the available protocols and NIC placements, for example `hccs:device`, `roce:device`, `roce:host`, and `ub_ctp:device`. When not configured, HIXL selects according to the environment. Supported protocols and options vary by product; see [Appendix](appendix.md#protocol-and-product-support-matrix) and the [interface documentation](../api/cpp/HIXL-interface.md#options-description).

## Step 2: Register Memory

HIXL can only access registered memory. The local memory to transfer, and the memory to be accessed remotely, must both be registered in their respective processes.

C++:

```cpp
constexpr size_t kSize = 1024 * 1024;
void *dev_buf = nullptr;
aclrtMalloc(&dev_buf, kSize, ACL_MEM_MALLOC_HUGE_ONLY);

MemDesc desc{};
desc.addr = reinterpret_cast<uintptr_t>(dev_buf);
desc.len = kSize;

MemHandle handle = nullptr;
ret = engine.RegisterMem(desc, MEM_DEVICE, handle);
```

Python:

```python
import torch

buf = torch.full((1024 * 1024,), 0, dtype=torch.uint8, device="npu")
desc = hixl.MemDesc(addr=int(buf.data_ptr()), len=1024 * 1024)
ret, handle = engine.register_mem(desc, hixl.MemType.MEM_DEVICE)
```

Memory types are specified with `MEM_DEVICE` / `MEM_HOST`, corresponding to Device memory and Host memory. Notes on registration:

- Complete all local memory registration before calling `Connect`.
- Keep the number of memory regions registered per HIXL instance at no more than 4K. Excessive registrations increase connection establishment time and may trigger Device OOM or connection timeouts.
- Larger registered memory consumes more system resources. The specific capacity limit depends on the chip and HDK version; see the [interface documentation](../api/cpp/HIXL-interface.md#registermem).
- For Device RoCE (`roce:device`), `aclrtMallocHost` is recommended for Host memory for the best performance.
- Host RoCE (`roce:host`, Ascend 950PR&950DT): currently, Host memory allocated by `aclrtMallocHost` and VMM interfaces cannot be registered; other methods are unrestricted, and pinned hugepages are recommended.
- A3 FabricMem on HDK 25.5 must use `AdxlEngine::MallocMem`; on HDK 26+, `aclrtMallocHost`/`aclrtFreeHost` or ACL VMM interfaces can be used.

## How to Allocate Memory

HIXL does not allocate business memory. Users or frameworks allocate memory first and register it with `RegisterMem`; HIXL only accesses registered memory. The allocation method is determined by the memory type and the link.

### Common Allocation Methods

| Memory type | Allocation method | Protocol/scenario | Version/prerequisite | Notes |
| --- | --- | --- | --- | --- |
| Device | `aclrtMalloc(..., ACL_MEM_MALLOC_HUGE_ONLY)` or torch_npu | D2D, D2H, H2D; HCCS/UB/FabricMem | — | HCCS requires 2 MB alignment of the first address |
| Host | `aclrtMallocHost` | Device RoCE (`roce:device`) | — | Best performance; the registered memory is pinned Host memory |
| Host | `malloc`, pinned hugepages, etc. | Host RoCE (`roce:host`) | Ascend 950PR&950DT | Host memory from `aclrtMallocHost` and VMM interfaces is currently not supported; other methods are unrestricted; pinned hugepages are preferred |
| Host | `AdxlEngine::MallocMem` / `FreeMem` | FabricMem (A3) | HDK 25.5 | Mandatory; `ExportToShareableHandle` can export a shareable handle |
| Host | `aclrtMallocHost` / `aclrtFreeHost`, or `aclrtMallocPhysical` + `aclrtReserveMemAddress` + `aclrtMapMem` | FabricMem (A3) | HDK >=26.0 | Managed through ACL interfaces |
| Framework-managed memory | torch_npu, framework allocators | Inside inference frameworks | — | Register with `data_ptr()`; confirm alignment and lifecycle |

> `aclrtMallocHost` is the performance recommendation for Device RoCE, not a mandatory requirement for all RoCE scenarios; Host RoCE currently does not support Host memory allocated by `aclrtMallocHost`/VMM interfaces, and pinned hugepages are recommended.

### Which Method Performs Best

When supported, D2D with Device memory over intra-node high-speed links is usually the fastest; Host memory is affected by NUMA and the link and is usually slower than D2D. For representative bandwidth per platform and more comparisons, see [Performance Analysis: Memory Types and Bandwidth](performance.md#memory-types-and-bandwidth).

A few suggestions:

- Allocate Host memory on the NPU-affine NUMA node when possible; cross-NUMA access increases latency and reduces bandwidth.
- Pay attention to 2 MB alignment in HCCS scenarios; use `aclrtMallocHost` for Host memory with Device RoCE, and pinned hugepages with Host RoCE.
- Do not frequently register and deregister large memory blocks; keep registered regions at no more than 4K.
- HIXL does not provide a global memory pool. Cross-process sharing requires both sides to register their own memory and exchange addresses; compute-storage disaggregation and pooling scenarios usually rely on Mooncake Store to manage the memory pool. For details, see [Ecosystem Integration](ecosystem.md).

## Step 3: Establish a Link

One side acts as the Client to connect to the remote Server:

```cpp
ret = engine.Connect("127.0.0.1:16001", 5000);
```

```python
ret = engine.connect("127.0.0.1:16001", timeout_in_millis=5000)
```

Notes on link establishment:

- Both sides must complete `Initialize` first.
- A timeout of at least 200 ms is recommended; increase it appropriately for cross-machine scenarios.
- If a channel pool or `AutoConnect` was enabled during initialization, an explicit `Connect` may not be required before transfers; follow the interface constraints.
- When establishing many links, watch the link count limit and memory consumption.

## Step 4: Transfer

### Synchronous Transfer

C++:

```cpp
TransferOpDesc op{};
op.local_addr = reinterpret_cast<uintptr_t>(dev_buf);
op.remote_addr = remote_addr;
op.len = kSize;

ret = engine.TransferSync("127.0.0.1:16001", READ, {op}, 30000);
```

Python:

```python
op = hixl.TransferOpDesc(local_addr=int(buf.data_ptr()), remote_addr=remote_addr, len=size)
ret = engine.transfer_sync("127.0.0.1:16001", hixl.TransferOp.READ, [op], timeout_in_millis=30000)
```

- `READ`: read remote memory into local memory; `local_addr` is the destination address, and `remote_addr` is the source address.
- `WRITE`: write local memory to remote memory; `local_addr` is the source address, and `remote_addr` is the destination address.

One call can accept multiple `TransferOpDesc` values for batch transfer. In batch scenarios, organize addresses and lengths into lists to reduce the number of interface calls.

### Asynchronous Transfer

For large data volumes or when overlapping with computation, use the asynchronous interfaces:

C++:

```cpp
TransferReq req = nullptr;
TransferArgs args{};
ret = engine.TransferAsync("127.0.0.1:16001", WRITE, op_descs, args, req);

TransferStatus status = TransferStatus::WAITING;
ret = engine.GetTransferStatus(req, status);
```

Python:

```python
ret, req = engine.transfer_async("127.0.0.1:16001", hixl.TransferOp.WRITE, op_descs)
ret, status = engine.get_transfer_status(req)
```

Note: after `COMPLETED` or `FAILED` is returned, the related resources are released, and the same request cannot be queried again.

### Notification

HIXL also provides `SendNotify` / `GetNotifies` for passing simple control messages outside of transfers. It is not a data transfer interface and suits lightweight state synchronization.

## Step 5: Release

The recommended release order:

1. Stop initiating new transfers.
2. `Disconnect` to tear down the link.
3. `DeregisterMem` to deregister memory.
4. Free the business memory.
5. `Finalize` to destroy the engine.

The Server must wait for all Clients to disconnect before exiting; otherwise, the Clients' disconnect and transfer calls will fail.

Threading and concurrency notes:

- Interfaces such as `DeregisterMem` and `TransferSync` must be called in the same thread as `Initialize`; to switch threads, set the context in the new thread through `aclrtSetCurrentContext`.
- `Finalize` must not be called concurrently with other interfaces.

## Choosing Common Configuration

| Requirement | Suggested configuration | Notes |
| --- | --- | --- |
| Force HCCS or RoCE | `protocol_desc` in `GlobalResourceConfig` | For example `["hccs:device"]`, `["roce:device"]` |
| Access remote Host memory inside an A3 SuperPoD | `EnableUseFabricMem = "1"` | A3 only; HDK, CANN, and LingQu version requirements must be met |
| Skip redundant explicit connections | `AutoConnect = "1"` | Suits scenarios with infrequent link changes and a desire for a simpler workflow |
| Improve small-packet concurrent bandwidth | `multi_channel.num_workers` | Range 1 to 16, recommended no more than 8; consumes extra threads and Streams |
| Adjust the number of active device-side channels | `max_active_channels` | Range 1 to 8192, default 128; each channel consumes 2 Streams |
| Custom communication resources | `LocalCommRes` | For advanced scenarios that need specific NICs, ports, or protocols |

Configuration items constrain each other; read the corresponding option description before modifying them.

## Complete Samples

| Sample | Description |
| --- | --- |
| `examples/cpp/hixl_example_quickstart.cpp` | Minimal READ workflow, good for getting started |
| `examples/cpp/hixl_example_d2rd.cpp` | D2D transfer with READ/WRITE and batched addresses |
| `examples/cpp/hixl_example_d2rh.cpp` | Device to remote Host transfer |
| `examples/cpp/hixl_example_d2rd_multiproc.cpp` | Multi-process D2D transfer |
| `examples/cpp/ubmem_d2d.cpp` | D2D transfer in UBMEM mode |
| `examples/python/hixl/hixl_d2rd_multiproc_sample.py` | Python multi-process D2D transfer |

For how to run the samples, see the [C++ sample guide](../../../examples/cpp/README_en.md) and the [Python sample guide](../../../examples/python/README_en.md).

## Next Steps

- Use HIXL in frameworks: [Ecosystem Integration](ecosystem.md)
- Running into problems: [Troubleshooting](troubleshooting.md)
- Want performance tuning: [Performance Analysis and Tuning](performance.md)
