# 直接调用 HIXL

本章介绍如何在自己的程序里直接调用 HIXL Engine 完成点对点传输。适合"我已经知道本地地址和远端地址，只需要一条高效通道"的场景。

> 本章代码用于说明调用顺序，省略了函数外壳、错误处理和部分资源释放细节。完整可运行代码请参考本章末尾列出的样例。

## 五步法

无论 C++ 还是 Python，调用顺序都可以归纳为五步：

| 步骤 | 做什么 | 关键接口 |
| --- | --- | --- |
| 1. 初始化 | 创建引擎，指定本端标识和可选配置 | `Initialize` / `initialize` |
| 2. 注册内存 | 把要传输的本地内存登记给 HIXL | `RegisterMem` / `register_mem` |
| 3. 建链 | 与远端 HIXL 建立控制面链路 | `Connect` / `connect` |
| 4. 传输 | 发起 READ 或 WRITE，可批量 | `TransferSync` / `transfer_sync`、`TransferAsync` / `transfer_async` |
| 5. 释放 | 断链、解注册、销毁引擎 | `Disconnect`、`DeregisterMem`、`Finalize` |

传输前，双方都必须完成初始化和内存注册。发起端还需要知道远端的 HIXL 标识和远端内存地址。

## 步骤 1：初始化

初始化时需要指定本端 HIXL 标识 `local_engine`。格式为 `host_ip:host_port` 或 `host_ip`：

- 配置了端口且端口大于 0 时，本端作为 Server 侦听该端口。
- 不配置端口或端口小于等于 0 时，本端作为 Client，不侦听。
- 不建议使用回环 IP，多实例场景下容易冲突。

C++：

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

Python：

```python
import torch
import hixl

torch.npu.set_device(0)

options = {"GlobalResourceConfig": '{"comm_resource_config.protocol_desc": ["hccs:device"]}'}
engine = hixl.Hixl()
ret = engine.initialize("127.0.0.1:16000", options)
```

Python 场景需要安装 `torch`/`torch_npu`，并在 `initialize` 前先设置 device，否则 HIXL 可能拿不到正确的设备上下文。`torch.npu.set_device(0)` 中的 `0` 替换为实际使用的 device。

`protocol_desc` 用于限定可用的协议和网卡位置，例如 `hccs:device`、`roce:device`、`roce:host`、`ub_ctp:device`。不配置时由 HIXL 按环境选择。各产品支持的协议和选项不同，详见[附录](appendix.md#协议与产品支持矩阵)和[接口文档](../api/cpp/HIXL-interface.md#options选项说明)。

## 步骤 2：注册内存

HIXL 只能访问注册过的内存。需要传输的本地内存，以及远端要访问的内存，都必须在各自的进程中注册。

C++：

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

Python：

```python
import torch

buf = torch.full((1024 * 1024,), 0, dtype=torch.uint8, device="npu")
desc = hixl.MemDesc(addr=int(buf.data_ptr()), len=1024 * 1024)
ret, handle = engine.register_mem(desc, hixl.MemType.MEM_DEVICE)
```

内存类型通过 `MEM_DEVICE` / `MEM_HOST` 指定，对应 Device 内存和 Host 内存。注册时注意：

- 在调用 `Connect` 之前完成所有本地内存注册。
- 建议单个 HIXL 实例注册的内存个数不超过 4K 个。注册过多会增加建链耗时，并可能触发 Device OOM 或建链超时。
- 注册的内存越大，占用的系统资源越多。具体容量上限与芯片、HDK 版本有关，见[接口文档](../api/cpp/HIXL-interface.md#registermem)。
- Device RoCE（`roce:device`）的 Host 内存推荐用 `aclrtMallocHost`，性能最优。
- Host RoCE（`roce:host`，Ascend 950PR&950DT）：当前不支持注册 `aclrtMallocHost` 和 VMM 接口申请的 Host 内存；其他方式不限制，推荐 pin 大页。
- A3 FabricMem 在 HDK 25.5 上必须用 `AdxlEngine::MallocMem`；HDK 26+ 可用 `aclrtMallocHost`/`aclrtFreeHost` 或 ACL VMM 接口。

## 内存怎么申请

HIXL 不负责分配业务内存。用户或框架先申请内存，再通过 `RegisterMem` 注册；HIXL 只访问已注册的内存。申请方式由内存类型和链路决定。

### 常见申请方式

| 内存类型 | 申请方式 | 协议/场景 | 版本/前提 | 说明 |
| --- | --- | --- | --- | --- |
| Device | `aclrtMalloc(..., ACL_MEM_MALLOC_HUGE_ONLY)` 或 torch_npu | D2D、D2H、H2D；HCCS/UB/FabricMem | — | HCCS 首地址需要 2 MB 对齐 |
| Host | `aclrtMallocHost` | Device RoCE（`roce:device`） | — | 性能最优，注册的是 pin 住的 Host 内存 |
| Host | `malloc`、pin 大页等 | Host RoCE（`roce:host`） | Ascend 950PR&950DT | 当前不支持 `aclrtMallocHost` 和 VMM 接口申请的 Host 内存；其他方式不限制；pin 大页更优 |
| Host | `AdxlEngine::MallocMem` / `FreeMem` | FabricMem（A3） | HDK 25.5 | 必须使用；可用 `ExportToShareableHandle` 导出共享句柄 |
| Host | `aclrtMallocHost` / `aclrtFreeHost`，或 `aclrtMallocPhysical` + `aclrtReserveMemAddress` + `aclrtMapMem` | FabricMem（A3） | HDK >=26.0 | 可用 ACL 接口管理 |
| 框架托管内存 | torch_npu、框架分配器 | 推理框架内 | — | 用 `data_ptr()` 注册，确认对齐和生命周期 |

> `aclrtMallocHost` 是 Device RoCE 的性能推荐，不是所有 RoCE 场景的强制要求；Host RoCE 当前不支持 `aclrtMallocHost`/VMM 接口申请的 Host 内存，推荐 pin 大页。

### 哪种方式性能最好

在支持的前提下，Device 内存加节点内高速链路的 D2D 通常最高；Host 内存受 NUMA 和链路影响，通常低于 D2D。各平台代表带宽和更多对比见[性能分析：内存类型与带宽](performance.md#内存类型与带宽)。

几点建议：

- Host 内存尽量分配在 NPU 亲和的 NUMA 节点，跨 NUMA 会增加时延、降低带宽。
- HCCS 场景注意 2 MB 对齐；Device RoCE 的 Host 内存推荐 `aclrtMallocHost`，Host RoCE 推荐 pin 大页。
- 不要频繁注册和解注册大块内存；注册项建议不超过 4K 个。
- HIXL 不提供全局内存池。跨进程共享需要双方各自注册并交换地址；存算分离和池化场景通常由 Mooncake Store 管理内存池，详见[生态接入](ecosystem.md)。

## 步骤 3：建链

由一方作为 Client 向远端 Server 发起建链：

```cpp
ret = engine.Connect("127.0.0.1:16001", 5000);
```

```python
ret = engine.connect("127.0.0.1:16001", timeout_in_millis=5000)
```

建链注意：

- 双方都要先完成 `Initialize`。
- 建议超时时间不少于 200 ms，跨机场景可以适当增大。
- 如果初始化时开启了链路池或 `AutoConnect`，传输时可能不需要显式 `Connect`，具体以接口约束为准。
- 建链数量较多时，注意链路数上限和内存占用。

## 步骤 4：传输

### 同步传输

C++：

```cpp
TransferOpDesc op{};
op.local_addr = reinterpret_cast<uintptr_t>(dev_buf);
op.remote_addr = remote_addr;
op.len = kSize;

ret = engine.TransferSync("127.0.0.1:16001", READ, {op}, 30000);
```

Python：

```python
op = hixl.TransferOpDesc(local_addr=int(buf.data_ptr()), remote_addr=remote_addr, len=size)
ret = engine.transfer_sync("127.0.0.1:16001", hixl.TransferOp.READ, [op], timeout_in_millis=30000)
```

- `READ`：把远端内存读到本地，`local_addr` 是目的地址，`remote_addr` 是源地址。
- `WRITE`：把本地内存写到远端，`local_addr` 是源地址，`remote_addr` 是目的地址。

一次调用可以传入多个 `TransferOpDesc`，实现批量传输。批量场景下建议把地址和长度整理成列表，减少接口调用次数。

### 异步传输

数据量大或需要与计算重叠时，可以使用异步接口：

C++：

```cpp
TransferReq req = nullptr;
TransferArgs args{};
ret = engine.TransferAsync("127.0.0.1:16001", WRITE, op_descs, args, req);

TransferStatus status = TransferStatus::WAITING;
ret = engine.GetTransferStatus(req, status);
```

Python：

```python
ret, req = engine.transfer_async("127.0.0.1:16001", hixl.TransferOp.WRITE, op_descs)
ret, status = engine.get_transfer_status(req)
```

注意：查询到 `COMPLETED` 或 `FAILED` 后，相关资源会被释放，不能再次查询同一个请求。

### 通知

HIXL 还提供 `SendNotify` / `GetNotifies`，用于在传输之外传递简单的控制消息。它不是数据传输接口，适合做轻量的状态同步。

## 步骤 5：释放

推荐的释放顺序：

1. 停止发起新的传输。
2. `Disconnect` 断开链路。
3. `DeregisterMem` 解注册内存。
4. 释放业务内存。
5. `Finalize` 销毁引擎。

Server 端需要等所有 Client 完成断链后再退出，否则 Client 的断链和传输会报错。

线程和并发注意：

- `DeregisterMem`、`TransferSync` 等接口需要和 `Initialize` 在同一个线程调用；如需切换线程，需要在新线程通过 `aclrtSetCurrentContext` 设置 context。
- `Finalize` 不能和其他接口并发调用。

## 常用配置怎么选

| 需求 | 建议配置 | 说明 |
| --- | --- | --- |
| 指定走 HCCS 或 RoCE | `GlobalResourceConfig` 中的 `protocol_desc` | 例如 `["hccs:device"]`、`["roce:device"]` |
| A3 超节点内访问远端 Host 内存 | `EnableUseFabricMem = "1"` | 仅 A3 支持，需满足 HDK、CANN、灵衢版本要求 |
| 跳过多余的显式建链 | `AutoConnect = "1"` | 适合链路变化不频繁、希望简化流程的场景 |
| 提升小包并发带宽 | `multi_channel.num_workers` | 范围 1 到 16，建议不超过 8，会额外占用线程和 Stream |
| 调整设备侧活跃通道数 | `max_active_channels` | 范围 1 到 8192，默认 128，每个通道消耗 2 个 Stream |
| 自定义通信资源 | `LocalCommRes` | 适合需要指定网卡、端口或协议的高级场景 |

配置项之间有约束，修改前请先阅读对应选项说明。

## 完整样例

| 样例 | 说明 |
| --- | --- |
| `examples/cpp/hixl_example_quickstart.cpp` | 最小 READ 流程，适合入门 |
| `examples/cpp/hixl_example_d2rd.cpp` | D2D 传输，含 READ/WRITE 和批量地址 |
| `examples/cpp/hixl_example_d2rh.cpp` | Device 到远端 Host 传输 |
| `examples/cpp/hixl_example_d2rd_multiproc.cpp` | 多进程 D2D 传输 |
| `examples/cpp/ubmem_d2d.cpp` | UBMEM 模式下的 D2D 传输 |
| `examples/python/hixl/hixl_d2rd_multiproc_sample.py` | Python 多进程 D2D 传输 |

样例的运行方式见 [C++ 样例说明](../../../examples/cpp/README.md)和 [Python 样例说明](../../../examples/python/README.md)。

## 下一步

- 在框架中使用 HIXL：[生态接入](ecosystem.md)
- 遇到问题：[问题定位](troubleshooting.md)
- 想做性能优化：[性能分析与调优](performance.md)
