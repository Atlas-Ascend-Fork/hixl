
# HIXL CS 接口说明

## 产品支持情况

<!-- npu="960" id7 -->
- Ascend 960DT系列产品：支持
<!-- end id7 -->
<!-- npu="950" id1 -->
- Ascend 950PR&950DT系列产品：支持
<!-- end id1 -->
<!-- npu="A3" id2 -->
- Atlas A3系列产品：支持
<!-- end id2 -->
<!-- npu="910b" id3 -->
- Atlas A2系列产品：支持
<!-- end id3 -->

## HixlStatus与返回码

接口返回码类型与常量。

```cpp
typedef uint32_t HixlStatus;
static const uint32_t HIXL_SUCCESS = 0U;
static const uint32_t HIXL_PARAM_INVALID = 103900U;
static const uint32_t HIXL_TIMEOUT = 103901U;
static const uint32_t HIXL_FAILED = 503900U;
static const uint32_t HIXL_RESOURCE_EXHAUSTED = 203900U;
static const uint32_t HIXL_UNSUPPORTED = 103905U;
```

具体错误码含义如下。

| 枚举值 | 含义 | 是否可恢复 | 解决办法 |
| --- | --- | --- | --- |
| HIXL_SUCCESS | 成功 | 无 | 不涉及。 |
| HIXL_PARAM_INVALID | 参数错误 | 是 | 基于日志排查错误原因。 |
| HIXL_TIMEOUT | 处理超时 | 否 | 保留现场，获取Host/Device日志，并备份。 |
| HIXL_FAILED | 通用失败 | 否 | 保留现场，获取Host/Device日志，并备份。 |
| HIXL_RESOURCE_EXHAUSTED | 资源耗尽（如传输任务槽位、传输描述符缓存池（含严格模式下的槽位和完成标志）或TLS并发握手数达到上限） | 是 | 先通过HixlCSClientQueryCompleteStatus确认在途传输任务状态并释放任务槽位与描述符缓存池资源后重试；TLS握手受限时降低建链并发。 |
| HIXL_UNSUPPORTED | 当前通道不支持该传输方向。PCIe 只支持 read，write 返回本码 | 是 | 改为 read 后在原链路上继续传输。本返回码不使 client 进入失败态。 |

## 句柄类型

句柄类型定义。

```cpp
typedef void *HixlServerHandle;
typedef void *HixlClientHandle;
typedef void *CompleteHandle;
typedef void *MemHandle;
```

## 结构体说明

以下是CS API中使用到的结构体定义。

### HixlServerConfig

Server配置。

```cpp
struct HixlServerConfig {
  const char *global_resource_config = nullptr;
  uint8_t reserved[120] = {};
};
```

字段说明：

| 字段 | 类型 | 描述 |
|---|---|---|
| global_resource_config | const char* | 全局资源配置，JSON字符串，当前用于配置Server侧通信资源参数。可传入NULL或空字符串表示不配置。 |
| reserved | uint8_t[120] | HixlServerConfig配置保留字段，用于未来扩展，结构体总大小保持为128字节。 |

### HixlClientConfig

Client配置。

```cpp
struct HixlClientConfig {
  const char *global_resource_config = nullptr;
  uint8_t reserved[120] = {};
};
```

字段说明：

| 字段 | 类型 | 描述 |
|---|---|---|
| global_resource_config | const char* | 全局资源配置，JSON字符串，当前用于配置Client侧通信资源参数。可传入NULL或空字符串表示不配置。 |
| reserved | uint8_t[120] | HixlClientConfig配置保留字段，用于未来扩展，结构体总大小保持为128字节。 |

### global_resource_config配置说明

同一进程中的多个HIXL CS对象必须使用一致的控制面TLS配置（包括TLS开关），否则创建返回参数错误。如需更换配置，须先销毁进程内所有相关对象，再重新创建。与HIXL、ADXL或LLM-DataDist混用时，上述要求同样适用。不配置任何`tls_config.*`字段时TLS关闭。

Server侧`global_resource_config`当前支持的配置项如下。

| 配置项 | 类型 | 是否必选 | 描述 |
|---|---|---|---|
| comm_resource_config.listen_port | 整数 | 可选 | 配置CS建链时Server侧通信资源监听端口，取值范围为[1, 65535]。Server配置该字段后，会在Client建链匹配Endpoint阶段通过响应返回该端口；未配置时，Server保持原有自动查询监听端口逻辑；取值不在范围内时，Server创建失败并返回参数错误。 |
| comm_resource_config.max_active_channels | 整数 | 可选 | 配置Server设备侧同时活跃传输通道数量。取值范围为[1, 8192]；未配置时默认值为128；每个active channel消耗2个Stream资源，配置值需结合当前卡形态的Stream资源上限及业务中已创建的Stream数量预留余量；不同卡形态的Stream资源上限参见CANN Runtime API [aclrtCreateStream](https://www.hiascend.com/document/detail/zh/canncommercial/latest/API/runtimeapi/aclcppdevg_03_0066.html)资料；取值小于1、大于8192或非数字时，Server创建失败并返回参数错误。 |
| roce_config.hixl_backend | 布尔 | 可选 | 控制`roce:host`是否使用HIXL原生RDMA verbs实现，默认false（沿用HCOMM）。非布尔值时初始化返回参数错误；通信两端须保持一致且均为`roce:host`，不一致时建链失败。 |
| transfer_config.max_inflight_desc | 数字或十进制数字字符串 | 可选 | 传输任务下发时允许同时在途的描述符总数上限，取值为 128 的整数倍，规则与 Client 侧一致。Server 侧初始化同 device 共享的传输描述符缓存池（同一 device 以首个生效的配置模式为准，后续冲突配置记录告警并保持现有模式）：未配置时默认开启约 32 MB 可溢出缓存池（10240 个槽位，1310720 个描述符），池满自动回退临时运行时申请（默认池初始化失败亦自动降级）；显式配置 `[128, 42000000]` 内 128 的整数倍时启用严格上限，按实际下发的 kernel 数预占槽位，槽位不足返回 `HIXL_RESOURCE_EXHAUSTED`；`-1` 表示关闭缓存池。缓存池内存来源因产品而异，详见下文 Client 侧说明与内存来源列表。 |
| fabric_memory.max_capacity | 整数 | 可选 | UB_MEM虚拟内存池大小，单位TB，取值范围(0, 1024]，默认32。仅当本次创建的endpoint协议为UB_MEM时生效；必须在本进程第一次创建UB_MEM的Server或Client之前配置，取值不在范围内时创建失败并返回参数错误。A3平台未显式配置`fabric_memory.start_address`时默认限制在[40TB, 80TB)安全窗口内，容量超过40TB初始化会返回参数错误（确认驱动支持VA >= 80TB时可显式配置`fabric_memory.start_address`）；若默认整块预留失败并降级为2TB分段预留，单块连续注册/申请的内存上限为2TB。 |
| fabric_memory.start_address | 整数 | 可选 | UB_MEM虚拟内存池起始地址，单位TB，取值范围[0, 1024]，默认40。仅当本次创建的endpoint协议为UB_MEM时生效；必须在本进程第一次创建UB_MEM的Server或Client之前配置，取值不在范围内时创建失败并返回参数错误。 |
| fabric_memory.task_stream_num | 整数 | 可选 | 单个任务使用的流数量，取值范围[1, 8]。CS解析并保存该字段；取值不在范围内时创建失败并返回参数错误。经HIXL Engine下发时，`fabric_memory.enable_aicpu_unfold`为true仅支持1。 |
| fabric_memory.enable_aicpu_unfold | 布尔 | 可选 | 是否由AI CPU展开UB_MEM。默认true。true表示Device侧AI CPU展开SDMA；false表示Host在Device stream上逐条提交`aclrtMemcpyAsync`。非布尔值时创建失败并返回参数错误。 |
| tls_config.cert_file | 字符串 | TLS启用时必选 | 控制面TCP TLS证书文件路径。必须与`tls_config.key_pem`成对配置；不成对时创建失败并返回参数错误，不会降级为明文。 |
| tls_config.key_pem | 字符串 | TLS启用时必选 | 控制面TCP TLS私钥PEM内容，单份内容最大64KB。必须与`tls_config.cert_file`成对配置；不成对或超过64KB时创建失败并返回参数错误，不会降级为明文。 |
| tls_config.ca_file | 字符串 | TLS启用时必选 | 用于校验对端证书的CA文件路径，TLS启用时必选。 |
| tls_config.ciphers | 字符串 | 可选 | OpenSSL加密套件，仅对TLS 1.2生效。例如`ECDHE-RSA-AES256-GCM-SHA384`，非法取值时创建返回参数错误。 |

Client侧`global_resource_config`当前支持的配置项如下。

| 配置项 | 类型 | 是否必选 | 描述 |
|---|---|---|---|
| comm_resource_config.qos | 数字 | 可选 | 配置通信协议qos，当前仅支持[0-7]。 |
| comm_resource_config.max_active_channels | 整数 | 可选 | 配置Client设备侧同时活跃传输通道数量。取值范围为[1, 8192]；未配置时默认值为128；每个active channel消耗2个Stream资源，配置值需结合当前卡形态的Stream资源上限及业务中已创建的Stream数量预留余量；不同卡形态的Stream资源上限参见CANN Runtime API [aclrtCreateStream](https://www.hiascend.com/document/detail/zh/canncommercial/latest/API/runtimeapi/aclcppdevg_03_0066.html)资料；取值小于1、大于8192或非数字时，Client创建失败并返回参数错误。 |
| roce_config.hixl_backend | 布尔 | 可选 | 控制`roce:host`是否使用HIXL原生RDMA verbs实现，默认false（沿用HCOMM）。非布尔值时初始化返回参数错误；通信两端须保持一致且均为`roce:host`，不一致时建链失败。 |
| roce_config.retry_cnt | 数字或十进制数字字符串 | 可选 | RDMA重传次数上限，取值范围[1, 7]，默认7。优先级高于环境变量`HCCL_RDMA_RETRY_CNT`；超出范围或非整数时创建返回参数错误。 |
| roce_config.timeout | 数字或十进制数字字符串 | 可选 | RDMA重传超时指数，取值范围[5, 20]，默认20。优先级高于环境变量`HCCL_RDMA_TIMEOUT`；超出范围或非整数时创建返回参数错误。 |
| transfer_config.max_transfer_count_per_batch | 数字或十进制数字字符串 | 可选 | 单个内部传输批次最多包含的 buffer 数量。默认值为**1920**。CANN 9.2.0 及以上版本支持该配置。<br><br>**取值范围**：取值为 `[1, 32766]` 的整数；HCCS和UB_MEM链路限制为 `[1, 1920]`。<br><br>**使用场景**：适用于传输大量 KV Cache 数据块等一次传输包含多个 buffer、需要调整内部批次大小的场景。该参数控制 buffer 数量，不是单个 buffer 大小或传输总字节数；参与分批时，超过批次上限的 buffer 按原始顺序分批。<br><br>**配置影响**：调小该参数可能增加批次数量和处理开销；调大可能减少批次数量，并增大适用链路的 Client SQ/SCQ 深度和资源占用。性能影响需结合业务实测。<br><br>**SQ/SCQ 深度说明**：Client 侧按 `max(64, nextPowerOfTwo(配置值 + 2))` 计算，其中 `nextPowerOfTwo` 表示向上取到最近的 2 的幂。例如，配置为 **1022** 时深度为 **1024**，配置为 **1920** 时深度为 **2048**。Server 侧 SQ/SCQ 深度固定为 **64**。上述深度计算适用于支持该配置的 RoCE/URMA 链路。<br><br>**UB_MEM 说明**：`fabric_memory.enable_aicpu_unfold=false` 时，该参数不参与分批，但仍校验取值范围。|
| transfer_config.max_inflight_desc | 数字或十进制数字字符串 | 可选 | 传输任务下发时允许同时在途的描述符总数上限，取值为 128 的整数倍，同一 device 以首个生效的配置模式为准（包括默认开启、显式正值严格上限与 `-1` 关闭，后续冲突配置记录告警并保持现有模式）。未配置时默认开启约 32 MB 的可溢出缓存池（10240 个槽位，1310720 个描述符），池满时自动回退为临时运行时申请（若默认池初始化失败亦自动降级为临时申请）；显式配置取值为 [128, 42000000] 内 128 的整数倍时启用严格上限，按实际下发的 kernel 数预占槽位，槽位不足返回 `HIXL_RESOURCE_EXHAUSTED`，链路保持连接，待在途传输完成后重试即可；`-1` 表示关闭缓存池。每个槽位最多承载 128 个描述符（约 3.2 KB），每个在途传输至少占用一个槽位，传输完成后归还；当内部拆批（如较小的 `max_transfer_count_per_batch` 或跨批次边界）产生更多 kernel 时会额外占用槽位；例如取值 819200（约 20 MB）时约支持 6400 个单批次在途传输。开启后缓存池占用的内存来源因产品而异（host 内存模式下仅默认缓存池在初始化时额外预分配最多约 32 MB device 镜像用于多描述符批次，申请失败自动回退；显式配置时仅使用 host 映射内存），见下文。 |
| fabric_memory.max_capacity | 整数 | 可选 | UB_MEM虚拟内存池大小，单位TB，取值范围(0, 1024]，默认32。仅当本次创建的endpoint协议为UB_MEM时生效；必须在本进程第一次创建UB_MEM的Server或Client之前配置，取值不在范围内时创建失败并返回参数错误。A3平台未显式配置`fabric_memory.start_address`时默认限制在[40TB, 80TB)安全窗口内，容量超过40TB初始化会返回参数错误（确认驱动支持VA >= 80TB时可显式配置`fabric_memory.start_address`）；若默认整块预留失败并降级为2TB分段预留，单块连续注册/申请的内存上限为2TB。 |
| fabric_memory.start_address | 整数 | 可选 | UB_MEM虚拟内存池起始地址，单位TB，取值范围[0, 1024]，默认40。仅当本次创建的endpoint协议为UB_MEM时生效；必须在本进程第一次创建UB_MEM的Server或Client之前配置，取值不在范围内时创建失败并返回参数错误。 |
| fabric_memory.task_stream_num | 整数 | 可选 | 单个任务使用的流数量，取值范围[1, 8]。CS解析并保存该字段；取值不在范围内时创建失败并返回参数错误。经HIXL Engine下发时，`fabric_memory.enable_aicpu_unfold`为true仅支持1。 |
| fabric_memory.enable_aicpu_unfold | 布尔 | 可选 | 是否由AI CPU展开UB_MEM。默认true。true表示Device侧AI CPU展开SDMA；false表示Host在Device stream上逐条提交`aclrtMemcpyAsync`。非布尔值时创建失败并返回参数错误。 |
| tls_config.cert_file | 字符串 | TLS启用时必选 | 控制面TCP TLS证书文件路径。必须与`tls_config.key_pem`成对配置；不成对时创建失败并返回参数错误，不会降级为明文。 |
| tls_config.key_pem | 字符串 | TLS启用时必选 | 控制面TCP TLS私钥PEM内容，单份内容最大64KB。必须与`tls_config.cert_file`成对配置；不成对或超过64KB时创建失败并返回参数错误，不会降级为明文。 |
| tls_config.ca_file | 字符串 | TLS启用时必选 | 用于校验对端证书的CA文件路径，TLS启用时必选。 |
| tls_config.ciphers | 字符串 | 可选 | OpenSSL加密套件，仅对TLS 1.2生效。例如`ECDHE-RSA-AES256-GCM-SHA384`，非法取值时创建返回参数错误。 |

<!-- npu="960,950" id14 -->
#### transfer_config.max_transfer_count_per_batch参数的补充说明 <a id="refer"></a>
<!-- npu="950" id15 -->
- Ascend 950PR&950DT系列产品：Host RoCE的默认值为1022，配置时不可超过该上限。自定义配置后如业务报错，请根据错误日志中的具体提示排查。Host RoCE的支持范围为 `[1, 1022]`。实际可用配置还受协议和硬件能力限制。
<!-- end id15 -->
<!-- npu="960" id16 -->
- Ascend 960DT系列产品：Host RoCE的默认值为1022，配置时不可超过该上限。自定义配置后如业务报错，请根据错误日志中的具体提示排查。Host RoCE的支持范围为 `[1, 1022]`。实际可用配置还受协议和硬件能力限制。
<!-- end id16 -->
<!-- end id14 -->

开启 `transfer_config.max_inflight_desc` 后，缓存池占用的内存来源因产品而异：

<!-- npu="910b" id4 -->
- Atlas A2系列产品：占用 device 内存。
<!-- end id4 -->
<!-- npu="A3" id5 -->
- Atlas A3系列产品：占用 device 内存。
<!-- end id5 -->
<!-- npu="950" id6 -->
- Ascend 950PR&950DT系列产品：PCIe 连接时占用 device 内存，其余情况占用 host 内存（仅默认缓存池在初始化时额外预分配最多约 32 MB device 镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用 host 映射内存，不额外申请 device 镜像）。
<!-- end id6 -->
<!-- npu="960" id8 -->
- Ascend 960DT系列产品：PCIe 连接时占用 device 内存，其余情况占用 host 内存（仅默认缓存池在初始化时额外预分配最多约 32 MB device 镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用 host 映射内存，不额外申请 device 镜像）。
<!-- end id8 -->

其他机型占用 host 内存（仅默认缓存池在初始化时额外预分配最多约 32 MB device 镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用 host 映射内存，不额外申请 device 镜像）。

原生Host RoCE的异步提交在返回前提交本次传输的全部数据WR。等待发送队列空间时，提交线程负责回收CQE（单次异步提交等待发送队列空间上限与HCOMM Host路径一致，为20分钟，超时返回TIMEOUT）。调用完成状态查询时，查询线程继续推进CQ、针对本地HBM目标的默认回环flush（每个网卡与目标设备共享一对回环QP，在读取完成标志前按目标设备追加一次8字节本地flush）和完成标志。同步提交由调用线程推进到完成或超时。

Server配置示例：

```json
{
  "comm_resource_config.listen_port": 26666
}
```

Client配置示例（`max_transfer_count_per_batch` 默认值为1920）：

<!-- npu="950" id9 -->
- Ascend 950PR&950DT系列产品Host RoCE默认值及产品支持的最大值为1022。
<!-- end id9 -->
<!-- npu="960" id10 -->
- Ascend 960DT系列产品Host RoCE默认值及产品支持的最大值为1022。
<!-- end id10 -->

```json
{
  "comm_resource_config.qos": 7,
  "transfer_config.max_transfer_count_per_batch": 1022
}
```

UB_MEM配置示例（Server与Client均可使用），该配置支持的产品如下：
<!-- npu="A3" id12 -->
- Atlas A3系列产品
<!-- end id12 -->
<!-- npu="950" id11 -->
- Ascend 950PR&950DT系列产品
<!-- end id11 -->
<!-- npu="960" id13 -->
- Ascend 960DT系列产品
<!-- end id13 -->

```json
{
  "fabric_memory.max_capacity": 32,
  "fabric_memory.start_address": 40,
  "fabric_memory.task_stream_num": 1,
  "fabric_memory.enable_aicpu_unfold": true
}
```

### HixlClientDesc

Client描述信息。

```cpp
struct HixlClientDesc {
  const EndpointDesc *local_endpoint;
  const EndpointDesc *remote_endpoint;
  const char *server_ip;
  uint32_t server_port;
  uint8_t tc;
  uint8_t sl;
  uint8_t reserved[98] = {};
};
```

字段说明：

| 字段 | 类型 | 描述 |
|---|---|---|
| local_endpoint | const EndpointDesc* | 本端Endpoint描述（定义见 <https://gitcode.com/cann/hcomm/blob/master/include/hcomm_res_defs.h> ）。|
| remote_endpoint | const EndpointDesc* | 远端Endpoint描述（定义见 <https://gitcode.com/cann/hcomm/blob/master/include/hcomm_res_defs.h> ）。|
| server_ip | const char* | 目标server Host IP。|
| server_port | uint32_t | 目标server Host端口。取值范围[1, 65535]。|
| tc | uint8_t | RDMA网卡的traffic class。|
| sl | uint8_t | RDMA网卡的service level。|
| reserved | uint8_t[98] | HixlClientDesc配置保留字段，用于未来扩展，结构体总大小保持为128字节。|

### HixlServerDesc

Server描述信息。

```cpp
struct HixlServerDesc {
  const EndpointDesc *endpoint_list;
  const char *server_ip;
  uint32_t server_port;
  uint32_t endpoint_list_num;
  uint8_t reserved[104] = {};
};
```

字段说明：

| 字段 | 类型 | 描述 |
|---|---|---|
| server_ip | const char* | 侦听IP。|
| server_port | uint32_t | 侦听端口。取值范围[0, 65535]，0表示不启动侦听。|
| endpoint_list | const EndpointDesc* | Endpoint描述数组指针。Endpoint描述定义见 <https://gitcode.com/cann/hcomm/blob/master/include/hcomm_res_defs.h>|
| endpoint_list_num | uint32_t | Endpoint数量。|
| reserved | uint8_t[104] | HixlServerDesc配置保留字段，用于未来扩展，结构体总大小保持为128字节。|

### HixlOneSideOpDesc

单向操作描述（用于批量put/get）。

```cpp
struct HixlOneSideOpDesc {
  void *remote_buf;
  void *local_buf;
  uint64_t len;
};
```

字段说明：

| 字段 | 类型 | 描述 |
|---|---|---|
| remote_buf | void* | 远端（server）数据地址。|
| local_buf | void* | 本端（client）数据地址。|
| len | uint64_t | 传输长度（字节）。|

Put与Get对 `HixlOneSideOpDesc` 的语义：

- **BatchPut（同步/异步）**：数据从 `local_buf` 拷贝到 `remote_buf`，长度为 `len`。
- **BatchGet（同步/异步）**：数据从 `remote_buf` 拷贝到 `local_buf`，长度为 `len`。

## 枚举

异步任务完成状态定义：

```cpp
enum HixlCompleteStatus {
  HIXL_COMPLETE_STATUS_WAITING,
  HIXL_COMPLETE_STATUS_COMPLETED,
  HIXL_COMPLETE_STATUS_TIMEOUT,
  HIXL_COMPLETE_STATUS_FAILED
};

```

说明：
其中HIXL_COMPLETE_STATUS_TIMEOUT当前为预留字段。HIXL_COMPLETE_STATUS_FAILED在传输任务失败时返回，查询到该状态时相关资源将被自动释放，不支持使用相同的complete_handle再次查询。

## 接口说明

每个接口包含：功能说明、函数原型、参数说明、返回值说明、调用示例与约束说明。

### HixlCSServerCreate

**功能说明**

创建并初始化Server实例。

**函数原型**

```cpp
HixlStatus HixlCSServerCreate(const HixlServerDesc *server_desc,
                              const HixlServerConfig *config,
                              HixlServerHandle *server_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| server_desc | 输入 | Server描述信息，包含侦听IP/端口与端点列表。 |
| config | 输入 | Server配置，不支持传入NULL；如需配置通信资源监听端口，填写 `HixlServerConfig.global_resource_config`。 |
| server_handle | 输出 | 返回创建的HixlServerHandle。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败或错误码（见常量）。

**约束说明**

- 如果使用本地device的Endpoint，调用该接口前需要先调用“aclrtSetDevice”。
- 调用失败时server_handle不保证有效。

### HixlCSServerRegMem

**功能说明**

Server注册共享内存供Client访问。

**函数原型**

```cpp
HixlStatus HixlCSServerRegMem(HixlServerHandle server_handle,
                              const char *mem_tag,
                              const CommMem *mem,
                              MemHandle *mem_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| server_handle | 输入 | Server实例句柄。 |
| mem_tag | 输入 | 内存标签字符串，用于标识此内存，可选，可传入为NULL。 |
| mem | 输入 | 指向CommMem，描述内存位置与大小（定义见 <https://gitcode.com/cann/hcomm/blob/master/include/hcomm_res_defs.h> ）。 |
| mem_handle | 输出 | 返回的内存句柄，用于后续注销，失败时置为 nullptr。 |

**返回值说明**

- HIXL_SUCCESS：注册成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 在client调用HixlCSClientConnect与本端建链之前需要完成所有本地内存的注册。
- 使用host RoCE网卡当前不支持注册“aclrtMallocHost”申请出来的内存，可使用malloc等方式。
- 注册Device内存使用“aclrtMalloc”进行申请。

### HixlCSServerListen

**功能说明**

启动Server侦听，接受来自Client的连接。

**函数原型**

```cpp
HixlStatus HixlCSServerListen(HixlServerHandle server_handle, uint32_t backlog);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| server_handle | 输入 | Server实例句柄。 |
| backlog | 输入 | 连接队列最大长度。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

在client调用HixlCSClientConnect与本端建链之前需要完成侦听。
同一Server已在侦听时再次调用本接口会返回失败，原有侦听保持可用。

### HixlCSServerUnregMem

**功能说明**

注销之前注册的内存。

**函数原型**

```cpp
HixlStatus HixlCSServerUnregMem(HixlServerHandle server_handle, MemHandle mem_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| server_handle | 输入 | Server实例句柄。 |
| mem_handle | 输入 | 需注销的内存句柄（HixlCSServerRegMem返回）。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

确保远端不再访问该内存后，且与当前server建链的client均断链以后再注销。

### HixlCSServerDestroy

**功能说明**

销毁Server实例并释放相关资源。

**函数原型**

```cpp
HixlStatus HixlCSServerDestroy(HixlServerHandle server_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| server_handle | 输入 | Server实例句柄。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 需要和HixlCSServerCreate配对使用。
- 建议在调用HixlCSServerDestroy前，链路进行断链以及对注册的内存进行解注册。
- Server需要等所有Client完成断链后调用该接口，如果Server提前退出，Client断链以及数据传输过程会发生报错。
- 当Client需要操作Server端地址进行远端读写，Server端需要等Client完成远端读写之后才调用该接口；否则会出现失败。
- 该接口不能和其他接口并发调用。

### HixlCSClientCreate

**功能说明**

创建Client实例并初始化本端资源。

**函数原型**

```cpp
HixlStatus HixlCSClientCreate(const HixlClientDesc *client_desc,
                              const HixlClientConfig *config,
                              HixlClientHandle *client_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_desc | 输入 | Client描述，包含server IP/port与端点。 |
| config | 输入 | Client配置，不支持传入NULL；如需配置通信资源参数，填写 `HixlClientConfig.global_resource_config`。 |
| client_handle | 输出 | 返回创建的客户端句柄。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 如果使用本地device的Endpoint，调用该接口前需要先调用“aclrtSetDevice”。
- 调用失败时 `client_handle` 不保证有效。

### HixlCSClientConnect

**功能说明**

发起与Server的同步建链（阻塞直到成功或超时）。

**函数原型**

```cpp
HixlStatus HixlCSClientConnect(HixlClientHandle client_handle, uint32_t timeout_ms);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| timeout_ms | 输入 | 连接超时时间（毫秒）。 |

**返回值说明**

- HIXL_SUCCESS：连接成功
- HIXL_PARAM_INVALID：参数错误
- HIXL_TIMEOUT：连接超时
- 其他：失败

**约束说明**

- 调用当前接口与server建链前，需要完成所有本地内存的注册。
- 调用当前接口与server建链前，需要确保server已经处于侦听状态。
- 调用当前接口建链时，内部会自动预取远端内存描述信息。如需重新获取或刷新远端内存信息，可调用HixlCSClientGetRemoteMem接口。

### HixlCSClientGetRemoteMem

**功能说明**

获取Server已注册的内存信息。

**函数原型**

```cpp
HixlStatus HixlCSClientGetRemoteMem(HixlClientHandle client_handle,
                                    CommMem **remote_mem_list,
                                    char ***mem_tag_list,
                                    uint32_t *list_num,
                                    uint32_t timeout_ms);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| remote_mem_list | 输出 | 返回的 `CommMem` 数组指针，内存生命周期由接口内部管理。重复调用该接口，将释放上一次申请的内存，如有需要按需拷贝至本地内存（定义见 <https://gitcode.com/cann/hcomm/blob/master/include/hcomm_res_defs.h>）。 |
| mem_tag_list | 输出 | 字符串数组，对应每个 `CommMem` 的标签，内存生命周期由接口内部管理。重复调用该接口，将释放上一次申请的内存，如有需要按需拷贝至本地内存。 |
| list_num | 输出 | 返回的列表长度，内存生命周期由接口内部管理。重复调用该接口，将释放上一次申请的内存，如有需要按需拷贝至本地内存。 |
| timeout_ms | 输入 | 请求超时时间（毫秒）。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败或超时

**约束说明**

- 输出参数内存生命周期由接口内部管理。重复调用该接口，将释放上一次申请的内存，如有需要按需拷贝至本地内存。
- 调用HixlCSClientConnect接口时已自动预取远端内存描述信息。如需重新获取或刷新远端内存信息，可调用当前接口。

### HixlCSClientRegMem

**功能说明**

Client注册本地内存。

**函数原型**

```cpp
HixlStatus HixlCSClientRegMem(HixlClientHandle client_handle,
                              const char *mem_tag,
                              const CommMem *mem,
                              MemHandle *mem_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| mem_tag | 输入 | 内存标签字符串。 |
| mem | 输入 | `CommMem` 描述。 |
| mem_handle | 输出 | 返回的内存句柄，失败时置为 nullptr。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 在调用HixlCSClientConnect与server端建链之前需要完成所有本地内存的注册。
- 使用host RoCE网卡当前不支持注册“aclrtMallocHost”申请出来的内存，可使用malloc等方式。
- 注册Device内存使用“aclrtMalloc”进行申请。

### HixlCSClientUnregMem

**功能说明**

注销Client注册的内存。

**函数原型**

```cpp
HixlStatus HixlCSClientUnregMem(HixlClientHandle client_handle, MemHandle mem_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| mem_handle | 输入 | 要注销的内存句柄。 |

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

确保本地不再访问该内存后，且与server均断链以后再注销。

### HixlCSClientBatchPutAsync

**功能说明**

异步批量向Server写多组数据。

**函数原型**

```cpp
HixlStatus HixlCSClientBatchPutAsync(HixlClientHandle client_handle,
                                     uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list,
                                     CompleteHandle *complete_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| list_num | 输入 | 子任务条数，须大于0；为0时返回 `HIXL_PARAM_INVALID`。 |
| desc_list | 输入 | 指向 `HixlOneSideOpDesc` 数组，长度为 `list_num`；`list_num > 0` 时不可为NULL。每项为 **local_buf → remote_buf**，`len` 为字节数。 |
| complete_handle | 输出 | 返回的完成句柄，用于用户异步查询任务状态，当查询成功后，将自动释放相关资源。不可为NULL。 |

**返回值说明**

- HIXL_SUCCESS：任务提交成功（不代表完成）
- HIXL_PARAM_INVALID：参数错误
- HIXL_RESOURCE_EXHAUSTED：并发任务资源耗尽，需调用HixlCSClientQueryCompleteStatus释放已完成任务后重试
- HIXL_UNSUPPORTED：PCIe 通道不支持 write。client 不进入失败态，随后仍可提交 read
- 其他：提交失败

**约束说明**

- 最大支持4K个并发未查询完成的传输任务（非单次下发的list_num上限），下发任务后需及时调用HixlCSClientQueryCompleteStatus接口查询任务状态以释放资源。
- 如果任一次批量传输返回 `HIXL_FAILED` 或 `HIXL_TIMEOUT`，当前client会进入失败态，后续批量传输接口会直接返回 `HIXL_FAILED`；如需继续使用，请重新创建client。
- 返回 `HIXL_UNSUPPORTED` 或 `HIXL_RESOURCE_EXHAUSTED` 时，client 不进入失败态。

### HixlCSClientBatchGetAsync

**功能说明**

异步批量从Server读多组数据到本地。

**函数原型**

```cpp
HixlStatus HixlCSClientBatchGetAsync(HixlClientHandle client_handle,
                                     uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list,
                                     CompleteHandle *complete_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| list_num | 输入 | 子任务条数，须大于0；为0时返回 `HIXL_PARAM_INVALID`。 |
| desc_list | 输入 | 指向 `HixlOneSideOpDesc` 数组，长度为 `list_num`；`list_num > 0` 时不可为NULL。每项为 **remote_buf → local_buf**，`len` 为字节数。 |
| complete_handle | 输出 | 返回的完成句柄，用于用户异步查询任务状态，当查询成功后，将自动释放相关资源。不可为NULL。 |

**返回值说明**

- HIXL_SUCCESS：任务提交成功（不代表完成）
- HIXL_PARAM_INVALID：参数错误
- HIXL_RESOURCE_EXHAUSTED：并发任务资源耗尽，需调用HixlCSClientQueryCompleteStatus释放已完成任务后重试
- 其他：提交失败

**约束说明**

- 最大支持4K个并发未查询完成的传输任务（非单次下发的list_num上限），下发任务后需及时调用HixlCSClientQueryCompleteStatus接口查询任务状态以释放资源。
- 如果任一次批量传输返回 `HIXL_FAILED` 或 `HIXL_TIMEOUT`，当前client会进入失败态，后续批量传输接口会直接返回 `HIXL_FAILED`；如需继续使用，请重新创建client。

### HixlCSClientBatchPutSync

**功能说明**

同步批量向Server写入多组数据：在整批传输完成、超时或失败前阻塞当前线程，不返回 `CompleteHandle`。

**函数原型**

```cpp
HixlStatus HixlCSClientBatchPutSync(HixlClientHandle client_handle,
                                    uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list,
                                    uint32_t timeout_ms);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄，不可为NULL。 |
| list_num | 输入 | 子任务条数，须大于0；为0时返回 `HIXL_PARAM_INVALID`。 |
| desc_list | 输入 | 长度为 `list_num` 的 `HixlOneSideOpDesc` 数组；`list_num > 0` 时不可为NULL。数据方向为 **local_buf（源）→ remote_buf（目标）**，`len` 为每次传输的字节数。 |
| timeout_ms | 输入 | 整批任务的总等待超时（毫秒）。超时返回 `HIXL_TIMEOUT`。Host端实现为轮询等待完成；Device端为流同步超时预算。 |

**返回值说明**

- HIXL_SUCCESS：整批传输已完成
- HIXL_PARAM_INVALID：参数错误（如 `list_num == 0`、`desc_list` 非法、`client_handle` 为NULL等）
- HIXL_TIMEOUT：在 `timeout_ms` 内未完成
- HIXL_UNSUPPORTED：PCIe 通道不支持 write。client 不进入失败态，随后仍可提交 read
- 其他：传输或内部错误（见日志与 `HixlStatus` 码）

**约束说明**

- 调用前须已完成与Server的建链（如 `HixlCSClientConnect`），且 `desc_list` 中的地址须为已注册/已通过 `HixlCSClientGetRemoteMem` 等途径获得的合法单边访问地址。
- 与异步接口相同，建议关注最大并发子任务规模等限制（参见异步批量接口说明）。
- 返回 `HIXL_UNSUPPORTED` 或 `HIXL_RESOURCE_EXHAUSTED` 时，client 不进入失败态。

### HixlCSClientBatchGetSync

**功能说明**

同步批量从Server读取多组数据到本地：在整批传输完成、超时或失败前阻塞当前线程，不返回 `CompleteHandle`。

**函数原型**

```cpp
HixlStatus HixlCSClientBatchGetSync(HixlClientHandle client_handle,
                                    uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list,
                                    uint32_t timeout_ms);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄，不可为NULL。 |
| list_num | 输入 | 子任务条数，须大于0；为0时返回 `HIXL_PARAM_INVALID`。 |
| desc_list | 输入 | 长度为 `list_num` 的 `HixlOneSideOpDesc` 数组；`list_num > 0` 时不可为NULL。数据方向为 **remote_buf（源）→ local_buf（目标）**，`len` 为每次传输的字节数。 |
| timeout_ms | 输入 | 整批任务的总等待超时（毫秒）。超时返回 `HIXL_TIMEOUT`。Host端实现为轮询等待完成；Device端为流同步超时预算。 |

**返回值说明**

- HIXL_SUCCESS：整批传输已完成
- HIXL_PARAM_INVALID：参数错误（如 `list_num == 0`、`desc_list` 非法、`client_handle` 为NULL等）
- HIXL_TIMEOUT：在 `timeout_ms` 内未完成
- 其他：传输或内部错误（见日志与 `HixlStatus` 码）

**约束说明**

- 调用前须已完成与Server的建链（如 `HixlCSClientConnect`），且 `desc_list` 中的地址须为已注册/已通过 `HixlCSClientGetRemoteMem` 等途径获得的合法单边访问地址。
- 与异步接口相同，建议关注最大并发子任务规模等限制（参见异步批量接口说明）。

### HixlCSClientQueryCompleteStatus

**功能说明**

查询异步批量任务的完成状态。

**函数原型**

```cpp
HixlStatus HixlCSClientQueryCompleteStatus(HixlClientHandle client_handle,
                                           CompleteHandle complete_handle,
                                           HixlCompleteStatus *complete_status);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| client_handle | 输入 | 客户端句柄。 |
| complete_handle | 输入 | 要查询的任务句柄。 |
| complete_status | 输出 | 返回任务状态枚举（见 `HixlCompleteStatus`）。 |

**返回值说明**

- HIXL_SUCCESS：查询成功，传输状态需要根据complete_status确定。
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 最大支持4K个并发未查询完成的传输任务（非单次下发的list_num上限），下发任务后需及时调用HixlCSClientQueryCompleteStatus接口查询任务状态以释放资源。
- 查询传输任务状态为HIXL_COMPLETE_STATUS_COMPLETED或HIXL_COMPLETE_STATUS_FAILED后，相关资源将自动释放，不支持使用相同的complete_handle再次查询。
- 查询传输任务状态为HIXL_COMPLETE_STATUS_WAITING，需用户自行判断当前传输任务是否已经发生超时，如果超时可重建传输链路进行重试，并销毁当前异常链路。

### HixlCSClientDestroy

**功能说明**

销毁Client实例并释放资源。

**函数原型**

```cpp
HixlStatus HixlCSClientDestroy(HixlClientHandle client_handle);
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
|---|---:|---|
| client_handle | 输入 | 客户端句柄。|

**返回值说明**

- HIXL_SUCCESS：成功
- HIXL_PARAM_INVALID：参数错误
- 其他：失败

**约束说明**

- 需要和HixlCSClientCreate配对使用。
- 建议在调用HixlCSClientDestroy前，链路进行断链以及对注册的内存进行解注册。
- 该接口不能和其他接口并发调用。

## 使用建议

1. 环境准备：调用 `aclrtSetDevice(device_id)`。
2. 准备Endpoint描述（`EndpointDesc`）。
3. Server流程：

   - 构造 `HixlServerDesc` 与 `HixlServerConfig`，如需指定通信资源监听端口或设备侧同时活跃传输通道数量，在 `HixlServerConfig.global_resource_config` 中配置 `comm_resource_config.listen_port` 或 `comm_resource_config.max_active_channels`。
   - 调用 `HixlCSServerCreate` 创建 `HixlServerHandle`。
   - 为要被远端访问的内存分配并准备 `CommMem`（Host/Device内存），调用 `HixlCSServerRegMem` 注册并保存返回的 `MemHandle`。
   - 调用 `HixlCSServerListen` 开始侦听连接。
   - 等待Client建链并发起数据传输。
   - 传输结束后调用 `HixlCSServerUnregMem` 注销内存并 `HixlCSServerDestroy` 销毁服务。

4. Client流程：

   - 构造 `HixlClientDesc` 与 `HixlClientConfig`，如需指定QoS或设备侧同时活跃传输通道数量，在 `HixlClientConfig.global_resource_config` 中配置 `comm_resource_config.qos` 或 `comm_resource_config.max_active_channels`。
   - 调用 `HixlCSClientCreate` 创建 `HixlClientHandle`。
   - 准备本端 `CommMem` 并通过 `HixlCSClientRegMem` 注册（保存 `MemHandle`）。
   - 调用 `HixlCSClientConnect` 建链（阻塞或等待超时），确保Server处于侦听状态。
   - 调用 `HixlCSClientGetRemoteMem` 获取Server已注册的内存，从而获取远端地址用于后续操作。
   - 构造一组 `HixlOneSideOpDesc`（local/remote地址、长度），任选其一：
     - 调用 `HixlCSClientBatchPutAsync` / `HixlCSClientBatchGetAsync` 提交异步批量操作，并轮询 `HixlCSClientQueryCompleteStatus` 直到状态为 `HIXL_COMPLETE_STATUS_COMPLETED`；
     - 或调用 `HixlCSClientBatchPutSync` / `HixlCSClientBatchGetSync` 同步完成整批传输（需传入整批超时时间 `timeout_ms`）。
   - 完成后按需读取/校验内存内容，最后 `HixlCSClientUnregMem` 注销本端内存并 `HixlCSClientDestroy`。

## 示例

下面给出简化版的流程代码片段，体现基准程序中的关键步骤与顺序（省略细节错误处理与平台初始化代码）：

```c
// --- Server (伪代码) ---
HixlServerHandle server = NULL;
HixlServerDesc sdesc = {};
HixlServerConfig sconfig = {};
sconfig.global_resource_config = "{\"comm_resource_config.listen_port\":26666}";
sdesc.endpoint_list = &endpoint;
sdesc.server_ip = "0.0.0.0";
sdesc.server_port = 12345;
sdesc.endpoint_list_num = 1;
HixlCSServerCreate(&sdesc, &sconfig, &server);

// 分配并初始化 server 内存（Host 或 Device）
CommMem server_mem = { .addr = server_buf, .size = size, .type = COMM_MEM_TYPE_DEVICE };
MemHandle server_mem_h = NULL;
HixlCSServerRegMem(server, "server_mem", &server_mem, &server_mem_h);

HixlCSServerListen(server, 1024);

// 等待 client 发起并完成传输（可用 TCP 信令同步）

// 注销并销毁
HixlCSServerUnregMem(server, server_mem_h);
HixlCSServerDestroy(server);

// --- Client (伪代码) ---
HixlClientHandle client = NULL;
HixlClientDesc cdesc = {};
cdesc.local_endpoint = &local_ep;
cdesc.remote_endpoint = &remote_ep;
cdesc.server_ip = "server.ip";
cdesc.server_port = 12345;
HixlClientConfig cconfig = {};
cconfig.global_resource_config = "{\"comm_resource_config.qos\":7}";
HixlCSClientCreate(&cdesc, &cconfig, &client);

// 分配并注册本地内存
CommMem client_mem = { .addr = client_buf, .size = size, .type = COMM_MEM_TYPE_DEVICE };
MemHandle client_mem_h = NULL;
HixlCSClientRegMem(client, "client_mem", &client_mem, &client_mem_h);

// 建链
HixlCSClientConnect(client, 5000);

// 获取远端内存地址（通过 mem_tag）
CommMem *remote_list = NULL; char **tags = NULL; uint32_t num = 0;
HixlCSClientGetRemoteMem(client, &remote_list, &tags, &num, 2000);

// 构造批量操作描述，示例：分块循环 varying block size
std::vector<HixlOneSideOpDesc> ops = ...; // 填写 local/remote addr 与 len

// 方式一：异步 + 轮询完成
CompleteHandle ch;
HixlCSClientBatchPutAsync(client, ops.size(), ops.data(), &ch);
HixlCompleteStatus st;
do {
  HixlCSClientQueryCompleteStatus(client, ch, &st);
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
} while (st == HIXL_COMPLETE_STATUS_WAITING);

// 方式二：同步（整批在 timeout 内完成则返回 HIXL_SUCCESS）
// HixlCSClientBatchPutSync(client, ops.size(), ops.data(), 5000);

// 清理
HixlCSClientUnregMem(client, client_mem_h);
HixlCSClientDestroy(client);
```

---
