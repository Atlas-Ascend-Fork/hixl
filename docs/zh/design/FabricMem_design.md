# FabricMem 传输模式

## 需求描述

大模型推理里，KV Cache经常比权重还大。超节点内如果继续走RoCE，带宽会卡在大约20GB/s，拖住DRAM池化缓存。Atlas A3 的 Fabric Memory把超节点内DRAM统一编址，NPU可以经HCCS直接读写远端Host/Device内存。HIXL要在这条链路上提供单边D2RH、RH2D、D2D、H2H，源端发起，对端不参与数据面。

旧实现为FabricMem单独做了一套Engine、ControlServer、ChannelManager和SlotPool。这和HIXL CS的建链、注册、传输控制面重复。本需求把FabricMem收进 `HixlEngine` / `hixl_cs`：`ubmem` 只是一种传输后端，对外仍走现有 `Initialize` / `RegisterMem` / `Connect` / `TransferSync` / `TransferAsync`。

HCCL直传不支持D2RH。A3 上的 Buffer中转会占HBM，干扰推理。FabricMem用来补这两条短板。它只在同一超节点内选路；跨超节点要在 `protocol_desc` 里同时给出RoCE/UBOE等协议。

### 假设与待确认

- **批次上限校验挂在哪一层。** 接口文档把FabricMem的 `transfer_config.max_transfer_count_per_batch` 写成 `[1, 1920]`。代码里 `GlobalConfig` 先按全局范围 `[1, 32766]` 解析；`DirectClientTransport` 目前只对HCCS再卡1920。AICPU内核在途RTSQ预算是 `kFabricMemMaxInFlightRtsqTasks = 1920`。若要让文档和实现一致，需要确认是补Transport校验，还是改文档口径。这影响验收和错误码。
- **进程级VMM归谁管。** 进程内唯一的单例是 `VirtualMemoryManager`（VA池），生命周期跟随进程；endpoint和 `adxl::MallocMem` 分配都只是使用方。`UbMemEndpoint::EndpointCreate` 只负责按首个配置初始化VMM，`EndpointDestroy` 不释放全局VA池，最终由单例析构释放。本端注册表归每个 `UbMemEndpoint` 自己所有，随endpoint销毁而释放。

## 功能要点

- [ ] 用户打开FabricMem后，超节点内可以用HCCS做单边D2RH / RH2D / D2D / H2H，不必再走独立Engine。
- [ ] 本端注册内存并导出Fabric share handle。对端导入后映射到本地VA；对端发回的就是本endpoint自己导出的handle时，按原VA恒等绑定，不import、不map。传输只翻译对端地址，本端继续用原来的VA。
- [ ] 默认由AICPU展开SDMA；也可以改成Host在Device stream上逐条提交 `aclrtMemcpyAsync`。超节点之间不走ubmem，靠 `protocol_desc` 里的RoCE/UBOE等协议。
- [ ] 公开API、错误码保持现有HIXL语义。HDK 25.5的Host内存必须用ADXL `MallocMem` / `FreeMem`；26.0起可以用ACL自己管。

## 技术方案

### 设计思路

FabricMem不再是旁路引擎。传输集成层就是 `Endpoint` / `Channel` 本身：公共代码（注册表、channel表、编排、Host VA mapping）放在基类，`HcommEndpoint` / `HcommChannel` 与 `UbMemEndpoint` / `UbMemChannel` 只提供协议实现。`Endpoint::Create()` 按协议选具体子类：ubmem走 `UbMemEndpoint`，其他协议走 `HcommEndpoint`；`Endpoint` 通过内部 `ChannelFactory` 按协议与部署位置创建对应Channel子类，工厂不对外暴露。建Endpoint、注册/导出/导入内存、建逻辑Channel都落在这两层上；Hcomm拷贝继续走既有HcommProxy路径，UBMem memcpy模式由 `UbMemEngine` 经 `UbMemChannel` 提交。进程内唯一的单例是 `VirtualMemoryManager`（VA池），生命周期跟随进程；进程级配置就是client / server自己那份 `GlobalConfig`，随 `Endpoint::Create` 整份传进来。`UbMemAllocator` 里另有进程级状态：allocation表（每个allocation只export一次）和已导出区间台账，归属判定要用。Endpoint只按协议选择endpoint类型，channel类型由 `ChannelFactory` 按协议与部署位置选择，除此之外没有按协议的分支。方法归属：`EndpointCreate/Destroy/GetListenPort`、`MemReg/Unreg/Export/Import/Unimport`、`TranslateRemoteDescs` 属于Endpoint；Channel的两阶段生命周期 `Initialize`/`Connect`/`Disconnect`/`Destroy`，以及数据面 `BatchPut/Get{Sync,Async}`、完成态 `QueryCompleteStatus`、内存注册 `RegMem/UnregMem` 和远端完成标志 `SetRemoteMemInfo` 由Channel基类统一编排、子类按协议实现。`TransferPool` 在建任何channel之前就要注册slot，`ChannelContext` 随 `Initialize` 把endpoint、device id、配置和内存表交给channel，作为其内存注册与数据面的统一入参来源。这些钩子只接收自己处理不了的东西：一个Channel就是一个channel、一个Endpoint就是一个endpoint，所以除 `EndpointCreate` / `Connect`（要产出handle）外，钩子都不再传自身的handle，实现直接读 `GetHandle()`。

用户侧开关有两个，解析后等价：

1. `OPTION_ENABLE_USE_FABRIC_MEM=1`
2. `OPTION_GLOBAL_RESOURCE_CONFIG` 的 `protocol_desc` 含 `ubmem`

`HixlOptions::ApplyUbMemEquivalence()` 会把 `enable_fabric_mem` 置为true，并保证 `protocol_desc` 里有 `ubmem`。`fabric_memory.task_stream_num` 和 `multi_channel.num_workers` 对齐：只配一个就抄到另一个；两个都配则必须相等。AICPU展开只允许 `num_workers=1`。

`EngineFactory` 看到FabricMem开启，就创建 `HixlEngine`。后面的Listen、GetEndpointInfo、GetRemoteMem、Channel控制面全部复用CS。

`EndpointGenerator` 给endpoint列表追加一条 `protocol=ubmem, placement=device` 的记录。A5 的自动生成默认不追加这条记录；当 `protocol_desc` 显式包含 `ubmem`（例如开启 `enable_fabric_mem` 后由 `ApplyUbMemEquivalence` 补齐）时才追加，此时按协议过滤不会再丢弃它。`fabric_memory.enable_aicpu_unfold` 只选择数据面展开方式，不改变endpoint placement。这条endpoint不监听真实网卡端口。`EndpointGetListenPort` 返回不支持。`EndpointStore` 匹配ubmem时只看Host/Device位置，不看 `comm_id`。

同超节点优先选ubmem，再才是UB组、HCCS、UBOE、UB_RTP、RoCE。跨超节点规则里没有ubmem。所以 `["ubmem","roce:device"]` 的效果是：超内走FabricMem，跨超走Device RoCE。

Transport类型是DIRECT。ubmem始终是Device endpoint；AICPU展开只允许 `num_workers=1`，memcpy展开也保持一个 `DirectClientTransport`。

### 模块关系

```mermaid
classDiagram
    class EngineFactory {
        +CreateEngine() unique_ptr~Engine~
    }
    class HixlEngine {
        +Initialize()
        +RegisterMem()
        +Connect()
        +TransferSync()
        +TransferAsync()
    }
    class ClientTransportFactory {
        +Create()
    }
    class DirectClientTransport
    class DirectMultiChannelTransport
    class HixlCSClient {
        +Connect()
        +RegMem()
        +UnregMem()
        +BatchPutSync()
        +BatchGetSync()
        +BatchPutAsync()
        +BatchGetAsync()
        +QueryCompleteStatus()
    }
    class HixlCSServer
    class Endpoint {
        +Create() EndpointPtr
        +Initialize()
        +Finalize()
        +RegisterMem()
        +ExportMem()
        +TranslateRemoteDescs()
    }
    class Channel {
        +Initialize()
        +Connect()
        +Disconnect()
        +Destroy()
        +BatchPut()
        +BatchGet()
        +QueryCompleteStatus()
        +RegMem()
        +UnregMem()
    }
    class ChannelFactory {
        +Create(endpoint)
    }
    class HcommEndpoint
    class HcommChannel
    class UbMemEndpoint {
        +MemReg()
        +MemExport()
        +MemImport()
        +TranslateRemoteDescs()
    }
    class UbMemChannel {
    }
    class VirtualMemoryManager {
        +Initialize()
        +Finalize()
    }
    class UbMemMemory
    class UbMemAllocator
    class TransferPool

    EngineFactory --> HixlEngine : EnableFabricMem 或 ubmem
    HixlEngine --> HixlCSServer
    HixlEngine --> ClientTransportFactory
    ClientTransportFactory --> DirectClientTransport : 默认
    ClientTransportFactory --> DirectMultiChannelTransport : Host 且 workers 大于 1
    DirectClientTransport --> HixlCSClient
    HixlCSClient --> Endpoint
    Endpoint --> ChannelFactory : creates concrete channel
    Endpoint <|-- UbMemEndpoint
    Endpoint <|-- HcommEndpoint
    Channel <|-- UbMemChannel
    Channel <|-- HcommChannel
    UbMemEndpoint --> UbMemMemory
    UbMemMemory --> UbMemAllocator
    UbMemMemory --> VirtualMemoryManager
    HixlCSClient --> Channel : client_channel_
    Channel --> TransferPool : 传输时按次取 slot
```

### 启用、选路与初始化

#### 核心流程

```mermaid
sequenceDiagram
    participant User
    participant Factory as EngineFactory
    participant Engine as HixlEngine
    participant Gen as EndpointGenerator
    participant Server as HixlCSServer
    participant Vmm as VirtualMemoryManager

    User->>Factory: Initialize(EnableUseFabricMem=1)
    Factory->>Engine: 创建 HixlEngine
    Engine->>Gen: BuildEndpointList
    Gen-->>Engine: 追加 ubmem endpoint
    Engine->>Server: Listen 并创建 endpoint
    Server->>Vmm: UbMemEndpoint::EndpointCreate 配置 capacity/start_address
    Vmm->>Vmm: 首次使用时预留全局 VA
```

`HixlCSServer` / `HixlCSClient` 把各自的 `GlobalConfig` 直接传给 `Endpoint::Create`，不挑子结构体：只有ubmem endpoint读它，其余协议忽略。容量和起始地址来自 `fabric_memory.max_capacity`、`fabric_memory.start_address`，单位TB，由 `UbMemEndpoint::EndpointCreate` 在 `VirtualMemoryManager::Initialize` 之前设置。后建的endpoint如果带了与已生效值不一致的配置就会失败，等价于原先「按协议先初始化一次」的冲突检查。在A3 平台上，未显式配置 `fabric_memory.start_address` 时默认在 `[40 TB, 80 TB)` 安全窗口内预留，因此 `max_capacity` 超过 `40 TB` 会在初始化时直接返回 `PARAM_INVALID`（若驱动支持 `VA >= 80 TB` 且需更大容量，可显式配置 `fabric_memory.start_address`，并在超 `80 TB` 时打印 `HIXL_EVENT` 提醒）；若整块预留失败降级为 `2 TB` 多区间分块，因 `ReserveMemory` 仅在单个连续区间内分配，单块连续内存（本端分配或对端单次 `Import` 的连续地址区间）上限为单个分块大小（默认 `2 TB`），超出返回 `RESOURCE_EXHAUSTED`。

`TransferPool` 对所有协议使用同一种Slot。每个slot都固定申请真实Hcomm thread，因此先以UB_MEM初始化的device client和后续其他协议的client共享同一套线程模型。slot另外带一个 `aclrtStream ubmem_stream`，只在UB_MEM AICPU路径懒创建，用于给内核参数提供RTSQ元数据，abort或slot销毁时释放。

### 内存申请、注册与共享句柄

Host内存在HDK 25.5不能 `aclrtMemRetainAllocationHandle`。这条路径必须走ADXL的 `AdxlEngine::MallocMem` / `FreeMem`，内部是 `UbMemAllocator`：预留VA、申请PA、`aclrtMapMem`。A5 的 PA从通用Host内存按2M页单次申请；A2/A3 先从通用Host内存申请1G页，失败再回退到2M页。Host在Malloc时 `aclrtMemSetAccess`，让NPU能访问这块DRAM。同一块物理内存只允许ACL export一次，句柄缓存在allocator里。HDK 26.0起可以用ACL自己申请，再 `RegisterMem`。

`HixlEngine::RegisterMem` 只打到CS Server的endpoint。如果 `protocol_desc` 同时有 `ubmem` 和 `roce:device`，同一块用户内存会在两条endpoint上都注册，不再另做 `extra_mem_handle`。

`UbMemEndpoint::MemReg` 调用本endpoint的 `UbMemMemory::RegisterMem`：

- 地址是本次 `MallocMem` 得到的，走本端export，不再本地import。传输用原来的VA。
- 别人申请的内存走foreign路径：`aclrtMemRetainAllocationHandle` 拿到整段PA，按页export。相邻用户区间可以共用同一段PA。

`MemExport` 把 `ShareHandleInfo` 编成JSON字节，塞进CS的 `export_desc`。建链时client先 `GetRemoteMem`，server `ExportMem`，client `ImportMem`。`ImportMem` 解码后把整批handle交给 `UbMemMemory::Import()`；归属判定、恒等绑定和普通import都封装在 `ubmem_memory.cc` 内。server侧 `ExportMem` 只导出自己store里的server endpoint，client endpoint的注册不会被任何人取走，所以ubmem链路的 `HixlCSClient::RegMem` / `UnregMem` 直接成功返回，不做本端注册导出。

- **对端发的是本端进程的导出**：归属判定由 `UbMemMemory::Import()` 在memory模块内部完成，证据有两个来源：本endpoint的导出记录，以及进程级已导出区间台账（`UbMemAllocator::RecordExportedRange` / `IsRangeExportedHere`）。判定用share handle字节 + `va_addr` + `len`，命中说明这块buffer在本端本来就可寻址，直接按原地址做恒等绑定：翻译表key与value都是对端地址，不走import、不 `aclrtMapMem`、不占VMM。判定不看地址数值——两个进程的VMM池默认在 `[40 TB, 80 TB)` 安全窗口内优先从40TB整块预留（冲突时按2TB多区间分块拼凑）、按1GB对齐分配，跨进程地址仍会撞车；ACL share handle内含导出方身份，别人导出的handle不会误命中。注册表不按device索引：ubmem只会注册当前实例所在device的内存，所以没有device维度的判定。

  进程级台账是必需的，不是冗余：ACL的fabric share handle只在**跨进程**之间可用（export的语义就是share to other process，import也没有允许同进程导入的开关），所以本进程导出的区间在这里无法import，只能恒等绑定。判定原先只认本endpoint的导出记录，这在"同一个进程里server和client都注册同一块内存"时露不出来（各有一条自己的注册记录），但ubmem的CS client已经跳过注册，此时本endpoint的记录是空的，归属证据只能来自进程级台账。台账在本端每次export成功后登记 `{va, len, share_handle}` 并引用计数——同一个export可能被多个注册共用（allocator路径一个allocation只export一次）——在注册注销释放该区间时注销。
- **其余情况**（本进程没导出过的区间，含跨进程对端）：归属判定未命中的句柄由memory模块统一import：先按对端这次export的总跨度在本地VMM预留**一整块连续地址范围**，再对每个PA段 `aclrtMemImportFromShareableHandleV2` + `aclrtMapMem`，映射位置按该段在整段里的偏移来放。所以对端一段地址即便物理上是多段PA，本端映射出来仍是同一块连续地址范围，且偏移与对端一致。翻译表的key是对端用户地址，value是本端映射地址。

`UbMemMemory` 内部逐条记录该映射是import来的还是恒等绑定的。恒等条目既没 `aclrtMapMem` 也没预留VMM，释放时只丢弃；import条目由 `Unimport()` 按share handle身份反查，逐条unmap、`aclrtFreePhysical`。一次 `Import` 预留的那块地址范围由这批range共享，逐条释放只减引用，最后一条释放后才把整块还给VMM，所以部分 `Unimport` 不会动到同批其他range。反查用的是句柄字节而不是地址，因为跨进程地址会撞车，也因为本端那条注册记录可能已经注销掉了。两种条目都会进翻译表，所以传输侧的 `TranslateRemoteDescs` 不用区分。

虚钩子 `MemUnimport` 承接的就是这套释放：解码 `export_desc` 后交给 `Unimport()`。Endpoint的 `UnimportMem()` 会做校验后调它，CS client侧的 `HixlCSClient::CloseImportedBufs()` 对每个已import的desc调一次 `UnimportMem()`，`ClearRemoteMemInfo()` 再回收desc buffer。所以import的生命周期是跟着descriptor走的：`ImportRemoteMem()` 开头先 `ClearRemoteMemInfo()` 放掉上一轮，Connect重试不会累积映射；`HixlCSClient::Destroy()` 里再放一次，`EndpointDestroy` 里的释放只是兜底。没映射过的句柄只记一条WARN，不当失败处理。

恒等绑定不持有ACL引用，也不占VMM。连接存续期间用户若 `FreeMem` / `DeregisterMem` 这块内存，通道里的地址会悬空——这条约束和本端注册内存一致。

传输前 `Endpoint::TranslateRemoteDescs` 只改 `remote_buf`。一次import在本地就是一段连续VA、翻译表里也就一条，所以落在这段里的用户range不会再被拆；只有跨了多次import，或其中一段已被部分 `Unimport` 掉，才按段拆成多条描述符。本端 `local_buf` 保持原VA。

#### 核心流程

```mermaid
sequenceDiagram
    participant User
    participant Engine as HixlEngine
    participant Server as HixlCSServer
    participant Client as HixlCSClient
    participant Ub as UbMemEndpoint
    participant Local as UbMemMemory
    participant Memory as UbMemMemory
    participant Acl as ACL_VMM

    User->>Engine: RegisterMem(addr, len, HOST/DEVICE)
    Engine->>Server: RegisterMem
    Server->>Ub: MemReg
    Ub->>Local: RegisterMem
    Local->>Acl: Retain 或复用 Malloc 的 PA，Export share handle

    User->>Engine: Connect(remote)
    Engine->>Client: CS TCP MatchEndpoint
    Client->>Server: GetRemoteMem
    Server->>Ub: MemExport
    Client->>Ub: ImportMem
    Ub->>Memory: Import(handles)
    Memory->>Memory: 内部判定归属
    alt 命中本 endpoint 的导出记录
        Memory->>Memory: 恒等绑定原地址，不 import 不 map
    else 其余
        Memory->>Acl: ImportFromShareableHandle + MapMem
    end
    Client->>Ub: Connect
    Note over Ub: 逻辑 channel，Connect 直接分配逻辑 handle
    opt Device client
      Ub->>Ub: TransferPool 取 slot，AICPU 展开时懒建 ubmem_stream
    end
```

### 数据传输

CS client的endpoint始终是Device。`HixlCSClient` 只调用 `Channel` 的数据面入口（`BatchPut/Get{Sync,Async}`、`QueryCompleteStatus`）；UB_MEM由 `UbMemChannel` 转发给 `UbMemEngine`，非UB_MEM由对应的 `HcommHostChannel` / `HcommDeviceChannel` 处理。UBMem引擎负责模式选择、地址翻译、描述符准备、AICPU下发、Host提交memcpy和完成句柄；失败锁存由 `Channel` 基类统一负责。

`enable_aicpu_unfold=true` 走AICPU kernel；false走Device stream上的Host提交memcpy。两条路径都先进入 `UbMemEngine::TranslateUbMemOpDescs`，再委托 `Endpoint::TranslateRemoteDescs`。该hook只有ubmem实现，只改 `remote_buf`，且可能一条拆成多条；Hcomm走基类默认实现，什么都不返回。

返回的vector为空表示没有发生改写，此时提交调用方原数组。翻译不能原地改：调用方数组是const，且改写可能变长。

**AICPU（默认）**

1. `BuildUbMemTransferDescs` 把每条op拆成AICPU描述符。单条长度超过4 GiB时按 `uint32` 上限切开，一条描述符对应一条SDMA SQE。
2. 描述符拷到Device后，launch `HixlUbMemBatchRead` / `HixlUbMemBatchWrite`。内核参数是 `UbMemAicpuKernelParam`：已翻译的VA、worker RTSQ、可选Notify、超时，以及 `transfer_ctx_key`——它直接取slot的 `thread`，和hcomm AICPU算子一样，没有第二个字段。内核按Host下发的 `sqe_format` 选择STARS SQE布局：A2/A3 用stars v1，A5 用stars v2（传输长度在word 12、目的流id在word 7），两种布局都由内核直接写入worker RTSQ。内核不碰通信Channel对象。
3. 单个kernel最多128条描述符。`max_transfer_count_per_batch` 是逻辑批次和Notify边界，kernel不跨批次。STARS队列深度仍按2K模型预留：在途1920 + NotifyRecord + 环空一位。Hcomm device 链路的传输队列深度不小于 N + 2：池化完成路径的 chunk 落在批次边界时，在途元素最多为 N + 2（N 个描述符加两次远端 flag 读取）。
4. 同步传输 `aclrtSynchronizeStreamWithTimeout`。异步传输在copy stream上追加host flag D2H，轮询flag。传输失败（err flag置位、超时或提交失败）时置位该slot的err flag，并推迟到该slot最后一个在途请求释放时才 `TransferPool::Abort` 再回收，避免abort仍被其他handle共享的slot；引擎本身不锁存失败，由 `Channel` 基类在状态查询或传输返回失败时统一latch。

**Memcpy展开**

1. `UbMemEngine`（经 `UbMemChannel`）按描述符顺序直接调用 `aclrtMemcpyAsync(..., DEVICE_TO_DEVICE)`，用的是它为本次传输认领的slot的Device stream（`slot.stream`），并持有该slot到completion handle释放，这样一次传输里的所有拷贝（含完成事件）都落在同一条有序stream上。
2. READ和WRITE都是直接下发，没有fence。UB不发描述符，同一stream上的拷贝本来就有序；fence没有东西可排空，只会把host卡住。
3. `max_transfer_count_per_batch` 只切开提交循环，不在边界加额外同步。异步路径先追加host flag D2H，再追加 `aclrtRecordNotify`；完成判定要求flag已写入且NotifyRecord已记录。失败路径同样置位err flag并在slot最后一个在途请求释放时Abort再回收（见AICPU第4条）。
4. 两端共享的仍是slot notify，不需要server侧FabricMem flag。

   Memcpy展开用的是 `slot.stream`，不是 `ubmem_stream`：后者只服务AICPU展开，且只在展开时懒创建。

```mermaid
sequenceDiagram
    participant User
    participant Engine as HixlEngine
    participant Client as HixlCSClient
    participant Chan as Channel
    participant Ub as UbMemChannel / UbMemEngine
    participant Pool as TransferPool
    participant Acl as ACL

    User->>Engine: TransferSync(WRITE, op_descs)
    Engine->>Client: BatchPutSync / BatchGetSync
    Client->>Chan: BatchPutSync / BatchGetSync
    Chan->>Ub: SubmitSync / SubmitAsync
    Ub->>Ub: TranslateUbMemOpDescs → Endpoint::TranslateRemoteDescs
    alt Device AICPU
        Ub->>Pool: Acquire slot
        Ub->>Acl: H2D 描述符 + Launch HixlUbMemBatchWrite
        Acl-->>Ub: Notify 或 SynchronizeStream
    else Device memcpy
        loop 每条已翻译描述符
            Ub->>Acl: aclrtMemcpyAsync on slot stream
        end
        Ub->>Acl: host flag D2H + RecordNotify
    end
    Chan-->>Client: SUCCESS 或错误码
    Client-->>User: SUCCESS 或错误码
```

### 清理、并发与心跳

`Disconnect` / `Finalize` 走CS原路径：`ClientManager::DestroyClient` → transport `Finalize` → `HixlCSClient::Destroy`。Destroy先 `client_channel_->Destroy()`（device channel先Abort在途句柄并释放notify资源，`UbMemChannel` 先关闭 `UbMemEngine`，再拆channel），随后 `ClearRemoteMemInfo()`，最后 `Endpoint::Finalize`：MemUnreg、`EndpointDestroy`。`EndpointDestroy` 释放本端注册；已import的远端映射由 `UnimportMem`（经 `ClearRemoteMemInfo`）正常释放，`UbMemMemory` 的unmap在endpoint销毁时兜底。传输的slot由channel / engine持有并在completion handle释放时归还；slot上的 `ubmem_stream` 由pool在abort和销毁时释放。

对端存活仍靠CS：`auto_connect` 开启时 `ClientManager` 发心跳；失败则DestroyClient。Server用 `EPOLLRDHUP` 和TCP keepalive回收会话。`enable_fabric_mem` 本身不单独拉心跳线程。

并发约定：不考虑 `Finalize` 和对外API并行。单条CS client的Connect、传输、Destroy由 `HixlCSClient::mutex_` 串行。`VirtualMemoryManager::global_virtual_memory_mutex_` 保护VA池和配置；本端注册表是per-endpoint的，`UbMemMemory` 内部的注册表互斥量保护注册和overlap检查，映射表互斥量保护import映射。`TransferPool` 自己管slot池和 `ubmem_stream` 生命周期。断链先abort在途device任务，再unmap，避免stream还在跑时拆映射。

### 关键伪代码

```cpp
Status EnableFabricMem(HixlOptions &options) {
  if (!options.EnableFabricMem() && !options.HasProtocolDesc("ubmem")) {
    return SUCCESS;
  }
  options.SetEnableFabricMem(true);
  options.EnsureProtocolDescContains("ubmem");
  return AlignTaskStreamNumWithWorkers(options);
}

EndpointPtr Endpoint::Create(const EndpointDesc &local_endpoint, const EndpointDesc &remote_endpoint,
                             const GlobalConfig &global_config) {
  if (IsUbMemProtocol(local_endpoint.protocol)) {
    return MakeShared<UbMemEndpoint>(local_endpoint, remote_endpoint, global_config);
  }
  return MakeShared<HcommEndpoint>(local_endpoint, remote_endpoint);
}

Status UbMemEndpoint::InitializeProcessWideVaPool() {
  ApplyFabricMemoryConfig(global_config_.UbMemory());  // capacity / start_address，若非空
  return VirtualMemoryManager::GetInstance().Initialize();
}

Status TransferOneBatch(UbMemEngine &engine, bool is_get, const HixlOneSideOpDesc *ops, uint32_t n,
                        uint32_t timeout_ms, void **query_handle) {
  return engine.SubmitAsync(is_get, n, ops, query_handle);
}
```

## 相关文档

- `docs/zh/design/FabricMem_design.md`、`docs/en/design/FabricMem_design.md`：本设计。
- `docs/zh/FabricMem.md`、`docs/en/FabricMem.md`：使用说明、依赖和数据流向。
- `docs/zh/api/cpp/HIXL-interface.md`、`docs/en/api/python/HIXL-interface.md`：`OPTION_ENABLE_USE_FABRIC_MEM`、`fabric_memory.*`、Host内存约束。公开 `protocol_desc` 表目前未列出 `ubmem` 令牌，和实现不等价，后续接口文档需要对齐。
- `docs/zh/api/cpp/HIXL_CS-interface.md`：CS `global_resource_config` 中的 `fabric_memory.enable_aicpu_unfold` 及UB_MEM容量、起始地址、流数量。CS传输路径仍由endpoint的 `locType` 决定。
- `docs/zh/api/cpp/deprecated_ADXL-interface.md`：`AdxlEngine::MallocMem` / `FreeMem` / `ExportToShareableHandle`。
- `benchmarks/performance.md`：性能参考。
- 不新增公开C API。行为变化以现有HIXL/ADXL接口文档为准。

## 测试方案

### 单元测试

- `tests/cpp/hixl/cs/endpoint_factory_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_endpoint_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_cs_client_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_cs_server_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_aicpu_param_unittest.cc`
- `tests/cpp/hixl/engine/client_transport_factory_unittest.cc`
- `tests/cpp/hixl/engine/endpoint_generator_unittest.cc`
- `tests/cpp/hixl/engine/hixl_options_unittest.cc`
- `tests/cpp/hixl/engine/hixl_engine_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_virtual_memory_manager_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_config_parser_unittest.cc`
- `tests/cpp/hixl/ubmem/ubmem_aicpu_kernel_unittest.cc`
- `tests/cpp/adxl/adxl_malloc_mem_unittest.cc`

| 测试场景 | 测试功能 | 验证点 |
| --- | --- | --- |
| 集成层级选择 | `Endpoint::Create` | `COMM_PROTOCOL_UB_MEM` 拿到 `UbMemEndpoint`，RoCE拿到 `HcommEndpoint`；ubmem不支持listen port |
| 初始化冲突 | `UbMemEndpoint::EndpointCreate` | 后建的endpoint带与已生效容量不一致的配置时失败 |
| Initialize/Finalize配对 | `UbMemEndpoint` / `VirtualMemoryManager` | 每个endpoint成对占/放一个引用；最后一个endpoint销毁才拆全局VA池；本端注册表是per-endpoint的，由endpoint自己释放 |
| 等价开关 | `HixlOptions::ApplyUbMemEquivalence` | `EnableUseFabricMem=1` 写入 `ubmem`；`task_stream_num` 与 `num_workers` 对齐；AICPU且workers>1返回 `PARAM_INVALID` |
| Endpoint生成 | `AppendUbMemIfRequested`（V1）/ `AppendRequestedUbMemEndpoint`（V2） | 生成device ubmem；A5（V2）仅当 `protocol_desc` 显式包含ubmem时追加；`enable_aicpu_unfold` 只选择数据面展开方式；可与 `roce:device` 共存；`ubmem:host` 非法 |
| Transport选择 | `ClientTransportFactory` | Device保持单client；memcpy展开不切换DirectMultiChannelTransport |
| 注册/导出/导入 | `UbMemMemory` / `UbMemEndpoint` | 本端export、对端import后 `TranslateRemoteDescs` 改写远端地址；空地址拒绝；重复区间复用handle |
| 自连判归属 | `UbMemMemory::Import` | 命中本endpoint或本进程的导出记录；伪造handle字节、同handle改va/len都不命中；恒等路径不import、不map，`Finalize` 不unmap；伪造handle的desc仍走import；导出随注册注销而失效 |
| 描述符编解码 | `EncodeShareHandles` / `DecodeShareHandles` | 往返后va/len/share_handle/mem_type一致；空payload失败 |
| 地址翻译 | `TranslateRemoteOpDescs` | 落在import段内成功；恒等绑定段内remote VA不变；一段export由多段PA组成时import后翻译表合成一条、整段传输不拆分；跨import或部分释放仍按段拆分；越界或长度为0失败 |
| 逻辑Channel | `UbMemChannel::Connect` | 不调Hcomm；建channel不占slot；`Connect` 直接分配逻辑handle |
| Memcpy完成 | `UbMemEngine`（经 `UbMemChannel`） | memcpy展开使用slot stream；异步路径host flag D2H后记录一次NotifyRecord，且NotifyRecord是完成必要条件 |
| AICPU参数 | `BuildUbMemTransferDescs` / kernel UT | 超4 GiB拆分；方向、RTSQ、Notify、timeout、`transfer_ctx_key` 写入 `UbMemAicpuKernelParam` |
| VMM分配 | `VirtualMemoryManager` / `UbMemAllocator` | 预留/释放、Host SetAccess、Map失败回滚、非Malloc地址不能export |
| 引擎选路 | `EngineFactory` / `HixlEngine` | FabricMem开启创建 `HixlEngine`；允许Connect自己；未开启时拒绝自连 |

### 系统/集成测试

旧的独立 `fabric_mem_st` 已随旁路引擎删除。CS路径用现有hixl_cs / engine UT覆盖控制面。真正的HCCS SDMA、跨进程import、AICPU RTSQ不能用stub代替。

| 测试场景 | 测试功能 | 验证点 |
| --- | --- | --- |
| 同超建链传输 | Initialize + RegisterMem + Connect + TransferSync | 超内选ubmem；WRITE/READ数据正确；Disconnect后import映射释放 |
| 两种展开 | `enable_aicpu_unfold` true/false | AICPU走 `HixlUbMemBatch*`；Host提交Device stream `aclrtMemcpyAsync`；结果一致 |
| 超内加跨超 | `protocol_desc=["ubmem","roce:device"]` | 同 `net_instance_id` 走FabricMem；不同超走Device RoCE |
| 异步与断链 | TransferAsync + Disconnect | 状态可查；Destroy先abort再unmap；无use-after-unmap |

### 上机集成测试

必须在真实硬件环境中跑，HDK ≥ 25.5、灵衢 ≥ 1.5.0、CANN ≥ 9.0。原因是VMM share handle、SDMA、AICPU RTSQ和真实带宽都依赖硬件与CANN runtime，UT/ST stub验证不了。

| 测试场景 | 测试功能 | 验证点 |
| --- | --- | --- |
| D2RH / RH2D正确性 | 跨进程Host DRAM与Device HBM | 数据比对通过；HDK 25.5必须用 `AdxlEngine::MallocMem` |
| 带宽 | benchmarks中FabricMem用例 | 相对RoCE有数量级提升，见 `benchmarks/performance.md` |
| 长稳与异常下线 | 对端kill、超时、重复Initialize/Finalize | 无VA/PA泄漏；心跳或 `EPOLLRDHUP` 能回收会话 |
