# HIXL接口

## 产品支持情况

<!-- npu="960" id4 -->
- Ascend 960DT系列产品：支持
<!-- end id4 -->
<!-- npu="950" id1 -->
- Ascend 950PR&950DT系列产品：支持
<!-- end id1 -->
<!-- npu="A3" id2 -->
- Atlas A3系列产品：支持
<!-- end id2 -->
<!-- npu="910b" id3 -->
- Atlas A2系列产品：支持
<!-- end id3 -->

<!-- npu="910b" id37 -->
说明：针对Atlas A2系列产品，仅支持Atlas 800I A2推理服务器、A200I A2 Box异构组件。
<!-- end id37 -->

## HIXL构造函数

**功能说明**

创建HIXL对象。

**函数原型**

```cpp
Hixl()
```

**参数说明**

无

**返回值说明**

无

**异常处理**

无

**约束说明**

无

## \~Hixl\(\)

**功能说明**

HIXL对象析构函数。

**函数原型**

```cpp
~Hixl();
```

**参数说明**

无

**返回值说明**

无

**异常处理**

无

## Initialize

**功能说明**

初始化HIXL，在调用其他接口前需要先调用该接口。

**函数原型**

```cpp
Status Initialize(const AscendString &local_engine, const std::map<AscendString, AscendString> &options)
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| local_engine | 输入 | HIXL标识，在所有参与建链的范围内需要确保唯一。如果是ipv4，格式为host_ip:host_port或host_ip。如果是ipv6，格式为[host_ip]:host_port或[host_ip]。不建议配置为回环IP，在多个HIXL交互场景，回环IP容易冲突。<br>当设置host_port且host_port>0时代表当前HIXL作为Server端，需要对配置端口进行侦听。如果没设置host_port或者host_port<=0代表是Client，不启动侦听。<br>named engine：传入非ip:port格式的唯一字符串（如node-0；IPv6地址形式 [ip] 或 [ip]:port视为地址），未配置connect_config.listen_info时初始化自动探测IP并自动分配端口，始终作为Server端侦听，实际地址通过ExportLocalMD导出；名字不含':'、'/'、空格、制表符及控制字符，长度1~255字节；可通过GlobalResourceConfig的connect_config.listen_info指定侦听地址。 |
| options | 输入 | HIXL初始化参数字典（key-value均为字符串）。支持的选项及取值见 [options选项说明](#options选项说明)。 |

<a id="options选项说明"></a>

**options选项说明**

`options` 为key-value字符串字典，key为下表的"选项键"，value均为字符串。取值与约束见后续各选项小节，各产品支持的选项见下方的"各产品支持的选项"。

**表1** options清单

| 选项键 | 常量 | 取值格式 | 必选/可选 | 默认值 | 说明 |
| --- | --- | --- | --- | --- | --- |
| `"EnableUseFabricMem"` | `OPTION_ENABLE_USE_FABRIC_MEM` | `"0"`/`"1"` | 可选 | 不配置（不开启） | 开启Fabric Mem模式，见 [EnableUseFabricMem](#option_enable_use_fabric_mem)。 |
| `"BufferPool"` | `OPTION_BUFFER_POOL` | `"${BUFFER_NUM}:${BUFFER_SIZE}"`，单位MB | 可选 | `"4:8"` | 中转内存池配置，见 [BufferPool](#option_buffer_pool)。 |
| `"RdmaTrafficClass"` | `OPTION_RDMA_TRAFFIC_CLASS` | 整数，[0,255]且为4的整数倍 | 可选 | `132` | RDMA网卡traffic class，见 [RDMA配置](#option_rdma)。 |
| `"RdmaServiceLevel"` | `OPTION_RDMA_SERVICE_LEVEL` | 整数，[0,7] | 可选 | `4` | RDMA网卡service level，见 [RDMA配置](#option_rdma)。 |
| `"AutoConnect"` | `OPTION_AUTO_CONNECT` | `"0"`/`"1"` | 可选 | 不配置（不开启） | 自动建链模式，见 [AutoConnect](#option_auto_connect)。 |
| `"GlobalResourceConfig"` | `OPTION_GLOBAL_RESOURCE_CONFIG` | JSON字符串 | 可选 | 不配置 | 全局资源配置，见 [GlobalResourceConfig](#option_global_resource_config)。 |
| `"LocalCommRes"` | `OPTION_LOCAL_COMM_RES` | JSON字符串 | 可选 | 不配置 | 本地通信资源，见 [LocalCommRes](#option_local_comm_res)。 |

**各产品支持的选项**

<!-- npu="910b" id56 -->
- Atlas A2系列产品：`BufferPool`、`RdmaTrafficClass`、`RdmaServiceLevel`、`AutoConnect`、`GlobalResourceConfig`、`LocalCommRes`。
<!-- end id56 -->
<!-- npu="A3" id57 -->
- Atlas A3系列产品：`EnableUseFabricMem`、`BufferPool`、`RdmaTrafficClass`、`RdmaServiceLevel`、`AutoConnect`、`GlobalResourceConfig`、`LocalCommRes`。
<!-- end id57 -->
<!-- npu="950" id58 -->
- Ascend 950PR&950DT系列产品：`EnableUseFabricMem`、`RdmaTrafficClass`、`RdmaServiceLevel`、`AutoConnect`、`GlobalResourceConfig`、`LocalCommRes`。
<!-- end id58 -->
<!-- npu="960" id5 -->
- Ascend 960DT系列产品：`EnableUseFabricMem`、`RdmaTrafficClass`、`RdmaServiceLevel`、`AutoConnect`、`GlobalResourceConfig`、`LocalCommRes`。
<!-- end id5 -->

> 说明：`RdmaTrafficClass`、`RdmaServiceLevel` 仅适用于RoCE场景。环境变量请参考[HCCL环境变量参考](https://gitcode.com/cann/hccl/blob/master/docs/zh/user_guide/hccl_env/README.md)，ranktable请参考《[HCCL集合通信库](https://gitcode.com/cann/hccl/blob/master/docs/zh/user_guide/README.md)》。

<a id="option_enable_use_fabric_mem"></a>

**EnableUseFabricMem（OPTION_ENABLE_USE_FABRIC_MEM）**

- 选项键：`"EnableUseFabricMem"`。
- 取值：`"0"`表示不开启Fabric Mem模式；`"1"`表示开启Fabric Mem模式。
- 默认值：不配置（不开启）。
- 作用：开启Fabric Mem模式，适用于需要使用HCCS进行D2RH、RH2D传输的场景。
- 约束：
  - 集群场景下，所有节点的配置值需保持一致。
  - 与 `"BufferPool"` 同时配置时，`"BufferPool"` 仅支持 `"0:0"`（关闭中转内存池）。
- 示例：

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
```

<a id="option_buffer_pool"></a>

**BufferPool（OPTION_BUFFER_POOL）**

- 选项键：`"BufferPool"`。
- 取值：`"${BUFFER_NUM}:${BUFFER_SIZE}"`，单位MB；配置为 `"0:0"` 时关闭中转内存池。
- 默认值：`"4:8"`。
- 作用：配置中转内存池并开启中转传输模式，适用于需要使用中转buffer进行传输的场景，例如RDMA注册Host内存大小受限，或多个小块内存（如128K）需要经中转提升性能。
- 约束：
  - 使用 `hixl_cs` 引擎时（如启用 Fabric Mem、配置 `LocalCommRes` 的 `version` 为 `"1.3"`、配置 `protocol_desc` 等），省略 `BufferPool` 表示不启用中转内存池。显式配置时仅支持 `"0:0"`。
  - 所有使用该配置的位置需填写相同的值。
  - 并发场景下建议增大 `${BUFFER_NUM}`。
  <!-- npu="A3,910b" id51 -->
  - 配置为 `"0:0"` 且hcomm/toolkit版本大于等于9.1.0时，HIXL使用HixlCS能力进行建链，默认不限制链路数，可通过channel_pool.max_channel限制本端作为client主动建出的链路数。
  - Atlas A2系列产品场景下，若不配置本选项，Server侧采用HCCS传输协议时仅支持D2D。
  <!-- end id51 -->
- 示例：

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_BUFFER_POOL] = "4:8";
```

<a id="option_rdma"></a>

**RDMA配置（OPTION_RDMA_TRAFFIC_CLASS / OPTION_RDMA_SERVICE_LEVEL）**

- 选项键：`"RdmaTrafficClass"`、`"RdmaServiceLevel"`。
- 取值：
  - `"RdmaTrafficClass"`：整数，取值范围[0,255]，且必须为4的整数倍。
  - `"RdmaServiceLevel"`：整数，取值范围[0,7]。
- 默认值：`"RdmaTrafficClass"` 默认 `132`；`"RdmaServiceLevel"` 默认 `4`。
- 作用：配置RDMA网卡的traffic class与service level，分别与环境变量 `HCCL_RDMA_TC`、`HCCL_RDMA_SL` 功能相同。两者同时配置时以本选项为准；仅配置一方时以配置的一方为准。
- 约束：适用于RoCE场景。
- 示例：

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
options[hixl::OPTION_RDMA_SERVICE_LEVEL] = "4";
```

<a id="option_auto_connect"></a>

**AutoConnect（OPTION_AUTO_CONNECT）**

- 选项键：`"AutoConnect"`。
- 取值：`"0"`表示不开启Auto Connect模式；`"1"`表示开启Auto Connect模式。
- 默认值：不配置（不开启）。
- 作用：开启后可跳过建链直接进行传输。
- 约束：传输发生异常或对端销毁后会自动清理异常链路；对端销毁依赖心跳机制检测，心跳间隔默认10s。
- 示例：

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_AUTO_CONNECT] = "1";
```

<a id="option_global_resource_config"></a>

**GlobalResourceConfig（OPTION_GLOBAL_RESOURCE_CONFIG）**

- 选项键：`"GlobalResourceConfig"`。
- 取值：JSON字符串。
- 默认值：不配置。
- 作用：配置HIXL全局资源，包含通信资源与建链、数据传输批次、Fabric Mem、异步建链/断链连接池、链路池，以及本地通信资源文件（与 [LocalCommRes](#option_local_comm_res) 配套）等，全部字段见下表。

以下 `jsonc` 代码块保留字段注释，仅用于配置说明；传入接口的值必须是去除注释后的合法 JSON 字符串。配置字符串的构造示例：

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"})";
```

**表 GlobalResourceConfig 字段清单**

| 字段名 | 数据类型 | 必选/可选 | 简介 |
| --- | --- | --- | --- |
| comm_resource_config.protocol_desc | 字符串或字符串数组 | 可选 | 限定可用的通信协议与通信设备位置范围，详见 [protocol_desc](#grc_protocol_desc)。 |
| comm_resource_config.link_priority | 字符串或单元素字符串数组 | 可选 | 同实例UB CTP的D2D链路优先级，严格大写，默认`"PEER2NET"`，详见[link_priority](#grc_link_priority)。 |
| comm_resource_config.listen_port | JSON数字或纯数字字符串 | 可选 | device侧网卡监听端口，详见 [listen_port](#grc_listen_port)。 |
| comm_resource_config.qos | 数字 | 可选 | 通信协议qos，详见 [qos](#grc_qos)。 |
| comm_resource_config.max_active_channels | 数字 | 可选 | CS场景下设备侧同时活跃传输通道数量，详见 [max_active_channels](#grc_max_active_channels)。 |
| roce_config.hixl_backend | 布尔 | 可选 | 控制`roce:host`是否使用HIXL原生verbs路径，默认false，详见 [hixl_backend](#grc_hixl_backend)。 |
| roce_config.retry_cnt | 数字或十进制数字字符串 | 可选 | RDMA重传次数上限，范围[1, 7]，默认7，优先级高于环境变量`HCCL_RDMA_RETRY_CNT`，详见 [roce](#grc_roce)。 |
| roce_config.timeout | 数字或十进制数字字符串 | 可选 | RDMA重传超时指数，范围[5, 20]，默认20，优先级高于环境变量`HCCL_RDMA_TIMEOUT`，详见 [roce](#grc_roce)。 |
| comm_resource_config.multi_channel.num_workers | 数字 | 可选 | 多通道并发传输的worker数，详见 [multi_channel](#grc_multi_channel)。 |
| comm_resource_config.multi_channel.split_batch_size | 数字 | 可选 | 多通道并发传输的buffer拆分粒度，详见 [multi_channel](#grc_multi_channel)。 |
| comm_resource_config.failover.enable | 布尔 | 可选 | 传输链路异常时是否切换到其他协议链路重传并保留链路，默认false，详见 [failover](#grc_failover)。 |
| comm_resource_config.failover.pause_seconds | 数字或十进制数字字符串 | 可选 | 链路异常后重新尝试恢复的间隔时间，单位秒，详见 [failover](#grc_failover)。 |
| comm_resource_config.nic_topo_path | 字符串 | 可选 | 指定Host RoCE网卡与device设备的亲和关系，详见[nic_topo_path](#grc_nic_topo_path)。 |
| transfer_config.max_transfer_count_per_batch | 数字或十进制数字字符串 | 可选 | 单个内部传输批次最多包含的buffer数量，详见 [max_transfer_count_per_batch](#grc_transfer_batch)。 |
| transfer_config.max_inflight_desc | 数字或十进制数字字符串 | 可选 | 传输任务下发时允许同时在途的描述符总数上限，详见 [max_inflight_desc](#grc_max_inflight_desc)。 |
| fabric_memory.max_capacity | 数字或数字字符串 | 可选 | 虚拟内存池大小，详见 [fabric_memory](#grc_fabric_memory)。 |
| fabric_memory.start_address | 数字或数字字符串 | 可选 | 虚拟内存池起始地址，详见 [fabric_memory](#grc_fabric_memory)。 |
| fabric_memory.task_stream_num | 数字或数字字符串 | 可选 | 单个任务使用的流数量，详见 [fabric_memory](#grc_fabric_memory)。 |
| fabric_memory.enable_aicpu_unfold | 布尔 | 可选 | 是否由AI CPU展开，详见 [fabric_memory](#grc_fabric_memory)。 |
| connect_pool.thread_num | 数字或数字字符串 | 可选 | 连接池线程数量，详见 [connect_pool](#grc_connect_pool)。 |
| connect_pool.task_queue_capacity | 数字或数字字符串 | 可选 | 连接池任务队列容量，详见 [connect_pool](#grc_connect_pool)。 |
| channel_pool.max_channel | 数字或数字字符串 | 可选 | 最大链路个数，详见 [channel_pool](#grc_channel_pool)。 |
| channel_pool.high_waterline | 数字或数字字符串 | 可选 | 链路回收高水位阈值，仅通信域模式，详见 [channel_pool](#grc_channel_pool)。 |
| channel_pool.low_waterline | 数字或数字字符串 | 可选 | 链路回收低水位阈值，仅通信域模式，详见 [channel_pool](#grc_channel_pool)。 |
| tls_config.cert_file | 字符串 | TLS启用时必选 | 控制面TCP TLS证书文件路径，详见 [tls_config](#grc_tls_config)。 |
| tls_config.key_pem | 字符串 | TLS启用时必选 | 控制面TCP TLS私钥PEM内容，单份内容最大64KB，超过时返回参数错误，详见 [tls_config](#grc_tls_config)。 |
| tls_config.ca_file | 字符串 | TLS启用时必选 | 用于校验对端证书的CA文件路径，详见 [tls_config](#grc_tls_config)。 |
| tls_config.ciphers | 字符串 | 可选 | OpenSSL加密套件，仅对TLS 1.2生效，详见 [tls_config](#grc_tls_config)。 |
| local_comm_res_path | 字符串 | 可选 | 本地通信资源JSON文件路径，与LocalCommRes配套，详见 [local_comm_res_path](#grc_local_comm_res_path)。 |
| topo_file_path | 字符串 | 可选 | 自动生成LocalCommRes时使用的硬件拓扑JSON文件路径，详见 [topo_file_path](#grc_topo_file_path)。 |
| connect_config.listen_info | 字符串 | 可选 | named engine的侦听地址，格式 `ip:port`（IPv6为 `[ip]:port`），端口必须为 [1,65535]，端口0返回参数错误。建议使用非通配（`0.0.0.0`/`::`）、非回环（`127.x`/`::1`）、非链路本地（`169.254.x`/`fe80:`）的地址，否则对端可能无法拨通。仅named engine生效，ip:port形式的引擎或CommEngine配置该字段返回PARAM_INVALID。 |
| connect_config.timeout | 整数或数字字符串 | 可选 | 内部隐式建链的超时时间，单位ms，取值范围 [1, 3600000]，默认3000；`TransferSync` 未配置时沿用其 `timeout_in_millis` 入参。仅HixlEngine生效（ip:port形式的引擎与named engine均可配置），CommEngine配置该字段返回PARAM_INVALID。 |

**产品支持情况**

<!-- npu="960,950" id70 -->
- `comm_resource_config.link_priority`：支持的产品如下
  <!-- npu="950" id6 -->
  - Ascend 950PR&950DT系列产品
  <!-- end id6 -->
  <!-- npu="960" id7 -->
  - Ascend 960DT系列产品
  <!-- end id7 -->
<!-- end id70 -->
<!-- npu="960,950" id69 -->
- `comm_resource_config.nic_topo_path`：支持的产品如下
  <!-- npu="950" id47 -->
  - Ascend 950PR&950DT系列产品
  <!-- end id47 -->
  <!-- npu="960" id48 -->
  - Ascend 960DT系列产品
  <!-- end id48 -->
<!-- end id69 -->
<!-- npu="960,950,A3" id64 -->
- `fabric_memory.*`：支持的产品如下
  <!-- npu="A3" id49 -->
  - Atlas A3系列产品
  <!-- end id49 -->
  <!-- npu="950" id50 -->
  - Ascend 950PR&950DT系列产品
  <!-- end id50 -->
  <!-- npu="960" id55 -->
  - Ascend 960DT系列产品
  <!-- end id55 -->
<!-- end id64 -->
<!-- npu="A3,910b" id65 -->
- `channel_pool.high_waterline`、`channel_pool.low_waterline`：仅通信域模式下支持如下产品
  <!-- npu="910b" id60 -->
  - Atlas A2系列产品
  <!-- end id60 -->
  <!-- npu="A3" id61 -->
  - Atlas A3系列产品
  <!-- end id61 -->
<!-- end id65 -->

**详细说明与使用示例**

**通信资源与建链（`comm_resource_config.*`）**

<a id="grc_protocol_desc"></a>

- **protocol_desc**：配置可使用的通信协议以及通信设备位置范围。UB CTP纯URMA模式可使用 `ub_ctp`，其他配置使用 `${protocol}:${placement}`。
  - 支持值：`"ub_ctp"`、`"ubmem"`、`"pcie:device"`、`"roce:device"`、`"hccs:device"`、`"ub_ctp:device"`、`"ub_ctp:host"`、`"uboe:device"`、`"ub_rtp:device"`、`"roce:host"`。PCIe 必须写成 `"pcie:device"`，不支持 `"pcie"` 简写，`pcie:host` 非法。未配置 `protocol_desc` 时，只要 topo 中当前 NPU 有 `PCIE` 边，默认生成 PCIe；显式配置 `protocol_desc` 时，仅当包含 `"pcie:device"` 才生成并保留 PCIe。
  - 过滤行为：配置后会对 `LocalCommRes` 中显式配置的 `endpoint_list` 和自动生成的 `endpoint_list` 按该范围进行过滤；显式配置的 `LocalCommRes` 在未配置本字段时不进行额外过滤。
  - 优先级：配置多个取值时，书写顺序代表使用优先级，排在前面的取值优先。`protocol:placement`对应协议和位置都相同的链路，`"ubmem"`对应ubmem链路；`"ub_ctp"`、`"ub_ctp:device"`、`"ub_ctp:host"`都对应UB CTP组；配置中出现`"ub_ctp:device"`时，仅Device的UB CTP专用规则也按这三个取值中最早的位置参与排序，并先于UB CTP组尝试（两侧的UB CTP端点都只有Device时才参与）。未配置的协议不参与选边，没有可用规则命中时建链失败。该顺序决定首选链路，以及开启failover后备用链路的尝试顺序，例如配置为`["roce:device", "hccs:device"]`时优先使用RoCE。该顺序仅在本端生效，对端配置不影响本端发起传输所使用的链路。设置环境变量`HCCL_INTRA_ROCE_ENABLE=1`时，本字段在选边阶段不参与排序和校验。
  - 内置顺序：未配置本字段或配置为空时，同实例下先尝试仅Device的UB CTP链路（两侧的UB CTP都只有Device时才参与），再依次为`"ubmem"`、`ub_ctp`、`"hccs:device"`、`"pcie:device"`、`"uboe:device"`、`"ub_rtp:device"`、`"roce:device"`、`"roce:host"`；跨实例下依次为`"uboe:device"`、`"ub_rtp:device"`、`"roce:device"`、`"roce:host"`。
  <!-- npu="950" id59 -->
  - Ascend 950PR&950DT系列产品说明：
    - 未配置该字段或`protocol_desc`配置为空时，HIXL会尝试生成`"ub_ctp:device"`、`"uboe:device"`、`"ub_rtp:device"`所需的LocalCommRes资源，且不对生成结果过滤。topo中当前NPU有`PCIE`边时，同时默认生成`pcie:device`。`pcie:device`由V2自动生成，适用于Ascend 950PR&950DT。Atlas A2、Atlas A3的V1路径不生成PCIe端点，只配置`"pcie:device"`时过滤后的列表可能为空并导致初始化失败。
    - 仅配置`"ub_ctp:device"`时，自动生成Device UB资源，Host内存通过UBMEM映射到Device地址后使用Device UB链路传输；同时配置`"ub_ctp:device"`和`"ub_ctp:host"`时，自动生成Device+Host UB资源并使用纯URMA路径；配置`"ub_ctp"`与上述组合等价；单独配置`"ub_ctp:host"`时仅保留Host UB CTP Endpoint。
    - 显式配置`"roce:host"`时，hixl engine会生成Host RoCE所需的资源。可配置`nic_topo_path`指定亲和关系；满足部分条件时，未配置`nic_topo_path`将按DCMI接口探测结果自动选择，具体详见[nic_topo_path](#grc_nic_topo_path)。
    - 显式配置`"ubmem"`时，自动生成Device ubmem endpoint。
    - 环境变量中设置`HCCL_INTRA_ROCE_ENABLE=1`时，表示仅使用RoCE进行传输，此时无论protocol_desc配置了什么，初始化成功后都只使用RoCE进行传输。
  <!-- end id59 -->
  <!-- npu="960" id66 -->
  - Ascend 960DT系列产品说明：
    - 未配置该字段或`protocol_desc`配置为空时，HIXL会尝试生成`"ub_ctp:device"`、`"uboe:device"`、`"ub_rtp:device"`所需的LocalCommRes资源，且不对生成结果过滤。
    - 仅配置`"ub_ctp:device"`时，自动生成Device UB资源，Host内存通过UBMEM映射到Device地址后使用Device UB链路传输；同时配置`"ub_ctp:device"`和`"ub_ctp:host"`时，自动生成Device+Host UB资源并使用纯URMA路径；配置`"ub_ctp"`与上述组合等价；单独配置`"ub_ctp:host"`时仅保留Host UB CTP Endpoint。
    - 显式配置`"roce:host"`时，hixl engine会生成Host RoCE所需的资源。可配置`nic_topo_path`指定亲和关系；满足部分条件时，未配置`nic_topo_path`将按DCMI接口探测结果自动选择，具体详见[nic_topo_path](#grc_nic_topo_path)。
    - 显式配置`"ubmem"`时，自动生成Device ubmem endpoint。
    - 环境变量中设置`HCCL_INTRA_ROCE_ENABLE=1`时，表示仅使用RoCE进行传输，此时无论protocol_desc配置了什么，初始化成功后都只使用RoCE进行传输。
  <!-- end id66 -->
  - 手工配置 `LocalCommRes` 时，`"ub_ctp"` 要求同时提供Device和Host UB CTP Endpoint。
  <!-- npu="960,950,A3" id63 -->
  - `ubmem` 仅支持超节点内传输，支持的产品如下
    <!-- npu="A3" id67 -->
    - Atlas A3系列产品：如果要使能跨超节点自动选择roce协议，需要同时配置为 `["ubmem", "roce:device"]`。
    <!-- end id67 -->
    <!-- npu="950" id68 -->
    - Ascend 950PR&950DT系列产品：当前仅支持单server内。
    <!-- end id68 -->
    <!-- npu="960" id71 -->
    - Ascend 960DT系列产品：当前仅支持单server内。
    <!-- end id71 -->
  <!-- end id63 -->

<a id="grc_link_priority"></a>

- **link_priority**：配置同实例`ub_ctp`的D2D建链优先级。取值严格大写，仅支持`"PEER2NET"`（CLOS）和`"PEER2PEER"`（fullmesh直连），不转换大小写或去除空白。
  - 支持字符串或单元素字符串数组，例如`"PEER2NET"`或`["PEER2NET"]`。空字符串、空数组、多元素数组、非法值或类型均返回`PARAM_INVALID`。
  - 未配置时默认`"PEER2NET"`，双类型可匹配时优先CLOS；配置`"PEER2PEER"`可恢复原有直连优先行为。优先类型无法匹配时自动回落，同类型内沿用既有平面选择顺序。
  - 在默认生成设备侧UB CTP资源的场景下，未配置`comm_resource_config.protocol_desc`时，本字段同样生效，无需显式指定协议。
  - 当前每个通信方向仍只选择一条链路。本字段仅影响同实例UB CTP的D2D链路选择。
  - 默认行为变更：同时存在可匹配的CLOS与fullmesh链路时，默认由fullmesh优先改为CLOS优先。

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"comm_resource_config.protocol_desc":["ub_ctp:device"],
        "comm_resource_config.link_priority":"PEER2PEER"})";
```

仅配置链路优先级、保留默认协议选择的示例：

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"comm_resource_config.link_priority":"PEER2PEER"})";
```

<a id="grc_listen_port"></a>

- **listen_port**：配置device侧网卡监听端口，取值范围[1, 65535]。使用说明如下。

<!-- npu="910b" id44 -->
  - Atlas A2系列产品：未配置时，固定使用 `16666` 端口。
<!-- end id44 -->
<!-- npu="A3" id45 -->
  - Atlas A3系列产品：未配置时，固定使用 `16666` 端口。
<!-- end id45 -->
<!-- npu="950" id46 -->
  - Ascend 950PR&950DT系列产品：未配置时，由底层通信组件自动选择可用端口，HIXL自动查询实际监听端口。
<!-- end id46 -->
  <!-- npu="960" id72 -->
  - Ascend 960DT系列产品：未配置时，由底层通信组件自动选择可用端口，HIXL自动查询实际监听端口。
  <!-- end id72 -->

<a id="grc_qos"></a>

- **qos**：配置通信协议qos，取值范围[0, 7]，未配置时默认为0。

<a id="grc_max_active_channels"></a>

- **max_active_channels**：CS场景下配置设备侧同时活跃传输通道数量，取值范围[1, 8192]，未配置时默认值为128。每个active channel消耗2个Stream资源，配置值需结合当前卡形态的Stream资源上限及业务中已创建的Stream数量预留余量；不同卡形态的Stream资源上限参见《[Runtime运行时API](https://gitcode.com/cann/runtime/blob/master/docs/zh/api_ref/README.md)》中的aclrtCreateStream。超出[1, 8192]时Initialize返回参数错误。

<a id="grc_hixl_backend"></a>

- **roce_config.hixl_backend**：控制Host RoCE（`roce:host`）通信路径是否使用HIXL原生RDMA verbs实现。
  - 取值：布尔值（`true`或`false`），未配置时默认为`false`。传入非布尔类型时初始化返回`PARAM_INVALID`。
  - 生效范围：仅对`roce:host`端点生效；设为`false`时沿用原有HCOMM实现，设为`true`时由HIXL直接调用RDMA verbs执行建链与单边传输。其他协议（如`roce:device`、`hccs:device`、`ub_ctp`、`ubmem`）不受本字段影响。
  - 建链约束：通信两端（服务端与客户端）的该配置须保持一致，且两端端点均为`roce:host`；配置不一致或对端非`roce:host`时，建链或客户端创建将返回失败。

使用示例：

```json
{
    "comm_resource_config.protocol_desc": ["roce:host"],
    "roce_config.hixl_backend": true
}
```

<a id="grc_roce"></a>

- **roce_config.retry_cnt / roce_config.timeout**：RoCE RDMA重传配置。
  - `retry_cnt`：取值范围[1, 7]，默认7。配置RDMA RC QP硬重传次数上限（对应`ibv_qp_attr.retry_cnt`）；显式配置时优先级高于环境变量`HCCL_RDMA_RETRY_CNT`，未配置时回退读取`HCCL_RDMA_RETRY_CNT`（仍未设置则使用默认值7）。
  - `timeout`：取值范围[5, 20]，默认20。配置RDMA RC QP ACK超时指数（对应`ibv_qp_attr.timeout`，单次ACK超时约为 $4.096\ \mu\text{s} \times 2^{\text{timeout}}$）；显式配置时优先级高于环境变量`HCCL_RDMA_TIMEOUT`，未配置时回退读取`HCCL_RDMA_TIMEOUT`（仍未设置则使用默认值20）。

使用示例：

```json
{
    "comm_resource_config.protocol_desc": ["roce:host"],
    "roce_config.hixl_backend": true,
    "roce_config.retry_cnt": 7,
    "roce_config.timeout": 20
}
```

<a id="grc_multi_channel"></a>

- **multi_channel.num_workers / multi_channel.split_batch_size**：多通道并发传输配置。
  - `num_workers`：取值范围[1, 16]，默认值1（关闭多通道）。配置后，对UBOE、UB_RTP、Host RoCE、UB_CTP、HCCS和Device RoCE协议在建链时创建N个独立CS client，同步传输和异步传输均支持多通道并发，提升小包场景带宽。worker数越大占用的线程、Stream等设备资源越多，建议不超过8。
  - `split_batch_size`：取值范围[1, 4294967295]，默认值128。当单次传输的buffer数量大于split_batch_size时启用多通道拆分，拆分后的实际worker数由num_workers和buffer数量共同决定，不超过num_workers。

使用示例：

```jsonc
{
    "comm_resource_config.protocol_desc": ["ub_ctp:device", "ub_ctp:host"], //可选，限定可用的通信协议与通信设备位置范围
    "comm_resource_config.listen_port": "26666", //可选，device侧网卡监听端口，取值范围[1, 65535]
    "comm_resource_config.qos": 0, //可选，通信协议qos，取值范围[0, 7]，默认0
    "comm_resource_config.max_active_channels": "128", //可选，CS场景下设备侧同时活跃传输通道数量，取值范围[1, 8192]，默认128
    "comm_resource_config.multi_channel.num_workers": 1, //可选，多通道并发传输的worker数，取值范围[1, 16]，默认1
    "comm_resource_config.multi_channel.split_batch_size": 128 //可选，多通道并发传输的buffer拆分粒度，取值范围[1, 4294967295]，默认128
}
```

<a id="grc_failover"></a>

- **failover.enable / failover.pause_seconds**（`comm_resource_config.failover.enable`、`comm_resource_config.failover.pause_seconds`）：链路异常切换与恢复配置。
  - 同一个远端引擎存在多种可用协议（例如同实例下的`hccs:device`与`roce:device`）时，优先使用[protocol_desc](#grc_protocol_desc)中书写顺序靠前的协议链路（例如配置为`["hccs:device", "roce:device"]`时优先`hccs:device`）。可用协议由[protocol_desc](#grc_protocol_desc)限定。
  - 开启failover后，首次建链时若首选协议链路不可用，会尝试其他可用协议链路。
  - `enable`：取值为布尔值，默认false。配置为false时，传输失败后HIXL断开并销毁该远端引擎的链路，下次传输时重新建链（仅在开启AutoConnect时生效；显式Connect的链路在传输失败后保留）。配置为true时，链路异常时自动切换到其他可用协议链路，本次提交的整个buffer批次重新提交一次；全部可用链路均失败时本次传输返回失败（提交阶段返回NOT_CONNECTED，重传失败时返回最后一次传输的错误码），但保留链路并周期性尝试恢复。
  - `pause_seconds`：取值范围[1, 4294967295]，单位秒，默认值3600。表示链路异常后重新尝试恢复的间隔时间；存在多条可用链路时，它也是某条链路失败后允许恢复线程再次重连该链路的最短间隔。仅有一条可用链路时，失败后会立即重连该链路并重试一次，不受该参数限制。仅在`enable`为true时生效。
  - 仅在HixlEngine下生效（配置`protocol_desc`后会选用HixlEngine）；CommEngine不读取本配置。
  - 异步请求在切换过程中若备用链路尚未建立，查询状态时会先完成建链，最长等待建链超时时间。
  - 参数类错误（如地址非法）与资源不足（RESOURCE_EXHAUSTED）不会触发链路切换，直接返回错误。
  - **注意**：切换重传以一次传输接口提交的整个buffer批次为单位。链路异常后，该批次会在下一条可用链路上整体重新提交一次；批次内已经传输成功的buffer不会回滚，并可能被再次写入，即至少一次（at-least-once）语义。由于单边读写对相同地址幂等，重复写入不会破坏数据。

使用示例：

```text
{
    "comm_resource_config.protocol_desc": ["hccs:device", "roce:device"], //可选，限定可用的通信协议与通信设备位置范围
    "comm_resource_config.failover.enable": true, //可选，链路异常时切换到其他可用协议链路重传，默认false
    "comm_resource_config.failover.pause_seconds": 3600 //可选，链路异常后重新尝试恢复的间隔时间，单位秒，默认3600
}
```

<a id="grc_nic_topo_path"></a>

- **nic_topo_path**（`comm_resource_config.nic_topo_path`）：指定Host RoCE网卡与device设备的亲和关系，取值为主机网卡拓扑JSON文件路径。空串视为未配置。本字段仅未指定LocalCommRes时生效；已通过`LocalCommRes`或`local_comm_res_path`指定本地通信资源时，不会读取本字段，也不校验该路径。
  - 配置非空路径时，使用该JSON文件指定亲和关系。目标文件必须是大小在[1字节,1MiB]范围内的普通文件。文件不存在、不是普通文件、为空、超出大小或无法打开时，Initialize失败。JSON内容在生成Host RoCE端点时校验，内容不合法则生成失败。
  - 不配置或配置为空串时，会尝试使用DCMI接口探测网卡亲和性。仅server、pod产品形态且HDK版本不低于`26.2.RC1.B082`、1825版本不低于`30.1.2.72`时，hixl engine按DCMI探测结果自动选择Host RoCE网卡。可通过`hinicadm5 version -i hinic0`查询1825版本。如果DCMI不支持或选不出可用IPv4网卡时，生成失败。
  - JSON文件为对象，每个成员描述一张NPU对应的网卡亲和关系。

| 字段 | 含义 | 约束 |
| --- | --- | --- |
| key | `npu:<user_device_id>` | `user_device_id`为用户可见设备号（`aclrtGetDevice`的返回值，受`ASCEND_RT_VISIBLE_DEVICES`影响），须为十进制非负整数。重复key以后出现的值为准 |
| value | 长度为2的数组`[preferred, avail]` | `preferred`为优先网卡，仅支持配置1个。网卡名为ibverbs设备名（例如`hrn5_0`，可通过`hiroce5 gids`查看NPU对应的ib_dev名），不能为空，长度不超过63个字符。`avail`为备选网卡，预留字段，当前不支持配置，填写空数组`[]` |

使用示例：

```json
{
    "comm_resource_config.nic_topo_path": "/path/to/nic_topo.json",
    "comm_resource_config.protocol_desc": ["roce:host"]
}
```

`nic_topo.json`内容示例：

```json
{
    "npu:0": [["hrn5_0"], []],
    "npu:1": [["hrn5_1"], []]
}
```

**数据传输批次（`transfer_config.*`）**

<a id="grc_transfer_batch"></a>

- **max_transfer_count_per_batch**：单个内部传输批次最多包含的 buffer 数量。默认值为 **1920**；CANN 9.2.0 及以上版本支持该配置。
  <!-- npu="950" id73 -->
  - Ascend 950PR&950DT系列产品： Host RoCE的默认值及产品支持的最大值均为1022，配置时不可超过该上限。自定义配置后如业务报错，请根据错误日志中的具体提示排查。
  <!-- end id73 -->
  <!-- npu="960" id74 -->
  - Ascend 960DT系列产品： Host RoCE的默认值及产品支持的最大值均为1022，配置时不可超过该上限。自定义配置后如业务报错，请根据错误日志中的具体提示排查。
  <!-- end id74 -->

- **取值范围**：取值为 `[1, 32766]` 的整数；HCCS/FabricMem 链路限制为 `[1, 1920]`。
  <!-- npu="950" id75 -->
  - Ascend 950PR&950DT系列产品：Host RoCE的产品支持范围为 `[1, 1022]`。实际可用配置还受协议和硬件能力限制。
  <!-- end id75 -->
  <!-- npu="960" id76 -->
  - Ascend 960DT系列产品：Host RoCE的产品支持范围为 `[1, 1022]`。实际可用配置还受协议和硬件能力限制。
  <!-- end id76 -->

- **使用场景**：适用于传输大量 KV Cache 数据块等一次传输包含多个 buffer、需要调整内部批次大小的场景。该参数控制 buffer 数量，不是单个 buffer 大小或传输总字节数；参与分批时，超过批次上限的 buffer 按原始顺序分批。

- **配置影响**：调小该参数可能增加批次数量和处理开销；调大可能减少批次数量，并增大适用链路的 Client SQ/SCQ 深度和资源占用。性能影响需结合业务实测。

- **SQ/SCQ 深度说明**：Client 侧按 `max(64, nextPowerOfTwo(配置值 + 2))` 计算，其中 `nextPowerOfTwo` 表示向上取到最近的 2 的幂。例如，配置为 **1022** 时深度为 **1024**，配置为 **1920** 时深度为 **2048**。Server 侧 SQ/SCQ 深度固定为 **64**。上述深度计算适用于支持该配置的 RoCE/URMA 链路。

- **FabricMem 说明**：`fabric_memory.enable_aicpu_unfold=false` 时，该参数不参与分批，但仍校验取值范围。

使用示例：

```jsonc
{
    "transfer_config.max_transfer_count_per_batch": 1022 //可选，单个内部传输批次最多包含的buffer数量，默认1920
}
```

<!-- npu="960,950" id77 -->
上述示例的参数补充说明如下：
<!-- npu="950" id78 -->
- Ascend 950PR&950DT系列产品： Host RoCE默认值及产品支持的最大值为1022。
<!-- end id78 -->
<!-- npu="960" id79 -->
- Ascend 960DT系列产品： Host RoCE默认值及产品支持的最大值为1022。
<!-- end id79 -->
<!-- end id77 -->

<a id="grc_max_inflight_desc"></a>

- **max_inflight_desc**：传输任务下发时允许同时在途的描述符总数上限，取值为 128 的整数倍，同一 device 以首个生效的配置模式为准（包括默认开启、显式正值严格上限与 `-1` 关闭，后续冲突配置记录告警并保持现有模式）。未配置时默认开启约 32 MB 的可溢出缓存池（10240 个槽位，1310720 个描述符），池满时自动回退为临时运行时申请而不返回失败（若默认池初始化失败亦自动降级为临时申请）；显式配置取值为 [128, 42000000] 内 128 的整数倍时启用严格上限，按实际下发的 kernel 数预占槽位，槽位不足返回 `RESOURCE_EXHAUSTED`，链路保持连接，待在途传输完成后重试即可；`-1` 表示关闭缓存池。每个槽位最多承载 128 个描述符（约 3.2 KB），每个在途传输至少占用一个槽位，传输完成后归还；当配置较小的 `max_transfer_count_per_batch` 或跨批次边界触发内部拆批时，拆出的每个额外 kernel 会额外占用一个槽位；例如取值 819200（约 20 MB）时约支持 6400 个单批次在途传输。开启后缓存池占用的内存来源因产品而异：

<!-- npu="910b" id89 -->
- Atlas A2系列产品：占用 device 内存。
<!-- end id89 -->
<!-- npu="A3" id90 -->
- Atlas A3系列产品：占用 device 内存。
<!-- end id90 -->
<!-- npu="950" id91 -->
- Ascend 950PR&950DT系列产品：PCIe连接时占用device内存，其余情况占用host内存（仅默认缓存池在初始化时额外预分配最多约32MB device镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用host映射内存，不额外申请device镜像）。
<!-- end id91 -->
<!-- npu="960" id80 -->
- Ascend 960DT系列产品：PCIe连接时占用device内存，其余情况占用host内存（仅默认缓存池在初始化时额外预分配最多约32MB device镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用host映射内存，不额外申请device镜像）。
<!-- end id80 -->

其他机型占用 host 内存（仅默认缓存池在初始化时额外预分配最多约 32 MB device 镜像用于多描述符批次，申请失败自动回退；显式配置 `max_inflight_desc` 时仅使用 host 映射内存，不额外申请 device 镜像）。

使用示例：

```jsonc
{
    "transfer_config.max_inflight_desc": 819200 //可选，同 device 上允许同时在途的描述符总数上限，取值为 [128, 42000000] 内 128 的整数倍，未配置时默认启用约 32 MB 可溢出缓存池，-1 表示关闭
}
```

**Fabric Mem（`fabric_memory.*`）**

<a id="grc_fabric_memory"></a>

- **max_capacity**：虚拟内存池的大小，取值范围：(0, 1024]之间的整数，默认值32，单位TB，实际可用范围由底层决定。A3平台未显式配置`start_address`时默认限制在[40TB, 80TB)安全窗口内（上限40TB，超过需显式配置`start_address`并确认驱动支持VA >= 80TB）；若降级为2TB分段预留，单块连续注册/申请的内存上限为2TB。
- **start_address**：虚拟内存池起始地址，取值范围：[0, 1024]之间的整数，默认值40，单位TB。
- **task_stream_num**：单个任务使用的流数量，取值范围：[1, 8]，默认值1；enable_aicpu_unfold为true时仅支持1。
- **enable_aicpu_unfold**：是否由AI CPU展开，布尔类型，默认true。

使用示例：

```jsonc
{
    "fabric_memory.max_capacity": "128", //虚拟内存池的大小。取值范围：(0, 1024]之间的整数，默认值：32，单位TB，实际可用范围由底层决定
    "fabric_memory.start_address": "40", //虚拟内存池起始地址。取值范围：[0, 1024]之间的整数，默认值：40，单位TB
    "fabric_memory.task_stream_num": "1", //单个任务使用的流数量，取值范围：[1, 8]，默认值：1；enable_aicpu_unfold为true时仅支持1
    "fabric_memory.enable_aicpu_unfold": true //是否由AI CPU展开，布尔类型，默认true
}
```

**异步建链/断链连接池（`connect_pool.*`）**

<a id="grc_connect_pool"></a>

- **thread_num**：连接池线程数量，取值范围：[1, 64]之间的整数，默认值2。
- **task_queue_capacity**：连接池任务队列容量，取值范围：[1, 65535]之间的整数，默认值128。

使用示例：

```jsonc
{
    "connect_pool.thread_num": "2", //连接池线程数量。取值范围：[1, 64]之间的整数，默认值：2
    "connect_pool.task_queue_capacity": "256" //连接池任务队列容量。取值范围：[1, 65535]之间的整数，默认值：128
}
```

**控制面TLS（`tls_config.*`）**

<a id="grc_tls_config"></a>

同一进程中的多个HIXL实例必须使用一致的控制面TLS配置（包括TLS开关），否则初始化返回参数错误。如需更换配置，须先销毁进程内所有相关对象，再重新初始化。

- **cert_file**：控制面TCP TLS证书文件路径，字符串类型，TLS启用时必选。必须与key_pem成对配置；不成对时Initialize返回参数错误，不会降级为明文。不配置任何`tls_config.*`字段时TLS关闭。
- **key_pem**：控制面TCP TLS私钥PEM内容，字符串类型，TLS启用时必选。必须与cert_file成对配置；不成对时Initialize返回参数错误，不会降级为明文。单份PEM内容最大64KB，超过时Initialize返回参数错误。
- **ca_file**：用于校验对端证书的CA文件路径，字符串类型，TLS启用时必选。
- **ciphers**：OpenSSL加密套件，字符串类型，可选，仅对TLS 1.2生效。例如`ECDHE-RSA-AES256-GCM-SHA384`，非法取值时Initialize返回参数错误。

使用示例：

```jsonc
{
    "tls_config.cert_file": "/path/to/cert.pem", //TLS启用时必选，证书文件路径，必须与key_pem成对配置
    "tls_config.key_pem": "<PEM private key content>", //TLS启用时必选，私钥PEM内容，必须与cert_file成对配置
    "tls_config.ca_file": "/path/to/ca.pem" //TLS启用时必选，用于校验对端证书的CA文件路径
}
```

**链路池（`channel_pool.*`）**

<a id="grc_channel_pool"></a>

- **max_channel**：最大链路个数，取值范围：(0, 512]之间的整数，通信域模式下默认值512，HIXL_CS模式下不配置时不限制链路个数。
- **high_waterline**：链路回收的高水位阈值，取值范围：(0, 1)之间的小数，需要和channel_pool.low_waterline同时配置，仅通信域模式。
- **low_waterline**：链路回收的低水位阈值，即回收后保留的链路数比例，取值范围：(0, 1)之间的小数，需要小于高水位、与高水位同时配置，仅通信域模式。

HIXL_CS模式下只需配置max_channel，高低水位配置不生效。此时本端作为client最多保留max_channel条链路。已建立链路与在途建链合计达到max_channel时，建新链路前会销毁最久未使用的空闲链路（正在传输的链路不会被销毁）。如果池内链路全部在传输，或在途建链已占满名额，则本次建链返回RESOURCE_EXHAUSTED。显式Connect会重建已销毁的链路。

通信域模式下链路池工作时，当链路数达到高水位阈值，选取 (当前链路数 - 低水位阈值对应的链路数) 条链路进行销毁（其中正在传输的链路不会被销毁）。相关参数计算如下：

```sh
高水位线对应的链路数 = max(1, floor(channel_pool.max_channel × channel_pool.high_waterline))
低水位线对应的链路数 = max(1, floor(channel_pool.max_channel × channel_pool.low_waterline))
```

在以下配置示例中，高水位对应的链路数=3，低水位对应的链路数=1。每次建链前检查当前链路数是否已达到3条，若已达到，则选取 (当前链路数 - 1) 条链路进行销毁（其中正在传输的链路不会被销毁）。

通信域模式使用示例：

```jsonc
{
    "channel_pool.max_channel": "10", //最大链路个数。取值范围：(0, 512]之间的整数，默认值：512
    "channel_pool.high_waterline": "0.3", //链路回收的高水位阈值，取值范围：(0, 1)之间的小数，需要和channel_pool.low_waterline同时配置
    "channel_pool.low_waterline": "0.1" //链路回收的低水位阈值，即回收后保留的链路数比例，取值范围：(0, 1)之间的小数，且需要小于高水位、与高水位同时配置
}
```

HIXL_CS模式使用示例，本端最多与100个远端engine保持链路：

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel": "100"})";
```

- 链路池约束：
  - 启用链路池机制时，集群内所有HIXL Engine均需配置本选项。
  - 调用TransferSync或TransferAsync接口时，若不存在可用链路，链路池会自动执行建链操作。
  - 链路池机制会引入额外的传输与建链开销，可能导致性能下降。
  - 高低水位回收仅通信域模式下支持配置，HIXL_CS等其他模式下只支持max_channel。
  - HIXL_CS模式下链路池只约束本端作为client建立的链路，不约束本端作为server接受的链路。

**本地通信资源文件（与 [LocalCommRes](#option_local_comm_res) 配套）**

<a id="grc_local_comm_res_path"></a>

- **local_comm_res_path**：本地通信资源JSON文件路径，文件内容格式与 `LocalCommRes` 相同。支持绝对路径和相对路径，相对路径基于进程当前工作目录解析。目标文件必须是大小在[1字节, 1MiB]范围内的普通文件。与 `LocalCommRes` 同时配置且 `LocalCommRes` 非空时，以 `LocalCommRes` 为准。

<a id="grc_topo_file_path"></a>

- **topo_file_path**：自动生成LocalCommRes时使用的硬件拓扑JSON文件路径。不配置或配置为空串时，HIXL按mainboard_id在默认拓扑目录中查找拓扑文件；配置非空路径时使用该文件。目标文件必须是大小在[1字节, 1MiB]范围内的普通文件，文件不存在、类型非法、超出大小或解析失败则Initialize失败。已通过 `LocalCommRes` 或 `local_comm_res_path` 提供非空endpoint_list时（手动配置local_comm_res信息时），不会读取本字段，也不校验该路径。

使用示例：

```json
{
    "local_comm_res_path": "/path/to/local_comm_res.json"
}
```

```json
{
    "topo_file_path": "/path/to/topo.json"
}
```

<a id="option_local_comm_res"></a>

**LocalCommRes（OPTION_LOCAL_COMM_RES）**

- 选项键：`"LocalCommRes"`。
- 取值：JSON字符串，本地通信资源信息。
- 默认值：不配置。
- 作用：向HIXL提供本地可用的通信资源。它与 `GlobalResourceConfig` 的 `local_comm_res_path`、`topo_file_path`、`comm_resource_config.protocol_desc` 配合决定实际使用的本地通信资源，字段见下表。

本地通信资源的提供方式及优先级如下：

| 提供方式 | 配置位置 | 说明 |
| --- | --- | --- |
| 内联JSON | `options["LocalCommRes"]`（本选项） | 直接传入本地通信资源JSON。 |
| JSON文件 | `GlobalResourceConfig` 的 `local_comm_res_path` | 指定文件路径，HIXL读取文件内容，文件内容格式与本选项相同。与本选项同时配置且本选项非空时，以本选项为准。 |
| 自动生成 | 不配置以上两者 | 由HIXL自动生成，适用产品与限制见 [version](#lcr_version) 说明。 |

<a id="通信资源配置字段说明"></a>

**表LocalCommRes字段清单**

| 字段名 | 数据类型 | 必选/可选 | 简介 |
| --- | --- | --- | --- |
| version | 字符串 | 必选 | 版本号，决定建链方式，详见 [version](#lcr_version)。 |
| net_instance_id | 字符串 | 必选 | 当前超节点的唯一标识，详见 [net_instance_id](#lcr_net_instance_id)。 |
| server_id | 字符串 | 可选 | 本机服务器标识，详见 [server_id](#lcr_server_id)。 |
| local_id | 整型 | 可选 | 本机 NPU 匹配标识，详见 [local_id](#lcr_local_id)。 |
| endpoint_list | 数组 | 必选 | 可以使用的通信设备列表，详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].protocol | 字符串 | 必选 | 通信协议，详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].comm_id | 字符串 | 必选 | 通信标识，详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].placement | 字符串 | 必选 | 通信设备位置，详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].plane | 字符串 | 可选 | 通信设备平面，详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].dst_eid | 字符串 | 可选 | 对端标识。自动生成的ub_ctp fullmesh边统一为`npu:<对端号>`；用户手写标准EID仍按旧规则匹配。详见 [endpoint_list](#lcr_endpoint_list)。 |
| endpoint_list[].server_id | 字符串 | 可选 | 边级服务器标识，仅在与顶层不同时输出，详见 [endpoint_list](#lcr_endpoint_list)。 |

**详细说明与使用示例**

<a id="lcr_version"></a>

- **version**：版本号，决定建链方式。支持以下配置方式：
  <!-- npu="A3,910b" id62 -->
  - `"1.0"` 或 `"1.2"`（ranktable格式）：使用集合通信的通信域方式进行建链，建议单卡建链数量不超过512。仅需配置ranktable中当前LLM-DataDist所使用的Device信息，无需配置 `server_count` 和 `rank_id` 字段。
  <!-- end id62 -->
  - `"1.3"`（推荐）：使用HixlCS能力进行建链，默认不限制链路数，可通过channel_pool.max_channel限制本端作为client主动建出的链路数。仅配置 `version` 字段即可，其余字段自动生成。需要HDK版本大于等于25.5.0且toolkit包版本大于等于9.1.0。

自动生成的适用产品与限制：

<!-- npu="A3,910b" id52 -->
- Atlas A2系列产品、Atlas A3系列产品：不配置或配置为空串时由HIXL自动生成，使用集合通信的通信域方式进行建链。由于Device侧Stream资源有限且建链占用内存，建议单卡建链数量不超过512。
<!-- end id52 -->
<!-- npu="950" id53 -->
- Ascend 950PR&950DT系列产品：不配置或配置为空串时由HIXL自动生成。自动生成的注意事项见下方"Ascend 950PR&950DT系列产品注意事项"。
<!-- end id53 -->
<!-- npu="960" id92 -->
- Ascend 960DT系列产品：不配置或配置为空串时由HIXL自动生成。自动生成的注意事项见下方"Ascend 960DT系列产品注意事项"。
<!-- end id92 -->

<a id="lcr_net_instance_id"></a>

- **net_instance_id**：当前超节点的唯一标识，每个超节点唯一即可。

<a id="lcr_server_id"></a>

- **server_id**：本机服务器标识，用于区分不同机器/host判断H2H是否同OS。用户顶层提供非空字符串时整份使用该值；手动提供的LocalCommRes中顶层/边级为空或`"-1"`时会在加载阶段补充。未提供时：非FM16使用本机主机IP（D2D与host边共用，device-only也写）；FM16（topo文件名为`atlas_850_2.json`）的device边使用十进制`super_pod_id`，host边使用本机主机IP。边级`server_id`仅在边值与顶层不同时输出。

<a id="lcr_local_id"></a>

- **local_id**：本机NPU匹配标识（整型，可选）。生成时在JSON顶层只写一次，加载时应用到所有device边；普通机型为物理号，FM16（`atlas_850_2.json`）为`server_index`映射出的拓扑号。手动LocalCommRes缺少`local_id`且存在`npu:`占位device边时，加载阶段会按`phy_device_id`解析topo信息：FM16使用拓扑号，非FM16使用物理号；未配置topo时解析失败会报错并提示使用最新`hixl_tool`重新生成。其余情况补本机物理号。

<a id="lcr_endpoint_list"></a>

- **endpoint_list**：可以使用的通信设备列表，其元素字段如下。
  - `protocol`：通信协议，支持 `"roce"`、`"ub_ctp"`、`"uboe"`、`"ub_rtp"`。
  - `comm_id`：通信标识。protocol为ub_ctp/ub_rtp时填${eid}；protocol为roce时填ipv4/ipv6网卡地址；protocol为uboe时填device uboe网卡ip地址。
  - `placement`：通信设备位置，支持 `"host"`、`"device"`。
  - `plane`：通信设备平面（可选），protocol为ub_ctp时，设备区分平面则填写，每个平面唯一（如 `"plane-a"`/`"plane-b"`）。
  - `dst_eid`：对端标识（可选）。protocol为ub_ctp且存在fullmesh直连时，自动生成的D2D fullmesh边统一写成`npu:<对端号>`：普通topo为对端物理号，`atlas_850_2.json`为对端拓扑号（0到15）。只接受规范十进制非负整数且不允许前导0（0本身除外），由引擎按本机`local_id`参与匹配；手动填写非法`npu:`值返回`PARAM_INVALID`。用户手写标准EID时仍按本端`comm_id`等于对端`dst_eid`的旧规则匹配。
  - `server_id`：可选。边级服务器标识，仅在与顶层不同时输出（如FM16 device边为`super_pod_id`、host边为主机IP）。
  - 与 `protocol_desc` 的配合：`GlobalResourceConfig` 的 `comm_resource_config.protocol_desc` 会按协议与placement范围过滤本列表（内联配置和自动生成的均会过滤）。

<!-- npu="950" id54 -->
**Ascend 950PR&950DT系列产品注意事项**

1. 自动生成LocalCommRes要求LCNE版本不低于 `LCNE: UBM_2.0.0.B011`（可前往1213前台执行 `dis startup` 查看LCNE版本信息），HDK版本不低于 `25.1.RC1.B108`（可通过 `npu-smi info` 查看HDK版本信息）。
2. 目前仅UB场景支持自动生成 `net_instance_id` 与 `endpoint_list`。如需自行配置LocalCommRes，可使用工具辅助生成指定NPU的信息，详见 [scripts/tools/hixl_tool/readme.md](../../../../scripts/tools/hixl_tool/readme.md)。
3. UB场景下，若 `endpoint_list` 仅配置placement为device的UB endpoint，则仅支持Device地址的注册和传输；若仅配置placement为host的UB endpoint，则仅支持Host地址的注册和传输。需要同时使用Device和Host地址时，需同时配置对应placement的UB endpoint。
<!-- end id54 -->

<!-- npu="960" id93 -->
**Ascend 960DT系列产品注意事项**

1. 自动生成LocalCommRes要求LCNE版本不低于 `LCNE: UBM_2.0.0.B011`（可前往1213前台执行 `dis startup` 查看LCNE版本信息），HDK版本不低于 `25.1.RC1.B108`（可通过 `npu-smi info` 查看HDK版本信息）。
2. 目前仅UB场景支持自动生成 `net_instance_id` 与 `endpoint_list`。如需自行配置LocalCommRes，可使用工具辅助生成指定NPU的信息，详见 [scripts/tools/hixl_tool/readme.md](../../../../scripts/tools/hixl_tool/readme.md)。
3. UB场景下，若 `endpoint_list` 仅配置placement为device的UB endpoint，则仅支持Device地址的注册和传输；若仅配置placement为host的UB endpoint，则仅支持Host地址的注册和传输。需要同时使用Device和Host地址时，需同时配置对应placement的UB endpoint。
<!-- end id93 -->

**配置样例**

UB——最小配置（仅配置 `version` 字段，其他字段自动生成）：

```json
{
    "version": "1.3"
}
```

UB——完整配置：

```json
{
  "version": "1.3",
  "net_instance_id": "superpod1_1",
  "server_id": "server_0",
  "endpoint_list": [
    {
      "protocol": "ub_ctp",
      "comm_id": "00000000007f020000100000df149001",
      "placement": "host",
      "dst_eid": "00000000007f030000100000df141c01"
    }
  ]
}
```

ROCE：

```json
{
  "version": "1.3",
  "net_instance_id": "superpod1_1",
  "endpoint_list": [
    {
      "protocol": "roce",
      "comm_id": "192.168.100.100",
      "placement": "host"
    }
  ]
}
```

UBOE：

```json
{
  "version": "1.3",
  "net_instance_id": "superpod1_1",
  "endpoint_list": [
    {
      "protocol": "uboe",
      "comm_id": "192.168.100.123",
      "placement": "device"
    }
  ]
}
```

UB_RTP：

```json
{
  "version": "1.3",
  "net_instance_id": "superpod_1",
  "endpoint_list": [
    {
      "protocol": "ub_rtp",
      "comm_id": "0000000000ff0a80000000000a140200",
      "placement": "device"
    }
  ]
}
```

> **说明：** 以上配置样例中的具体值仅为格式参考示例，实际使用时必须从当前环境上查询真实的通信资源配置信息进行替换，直接拷贝样例值将导致通信失败。

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- 其他：失败

**异常处理**

无

**约束说明**

1. 需要和Finalize配对使用，初始化成功后，任何退出前都需要先调用Finalize保证资源释放，否则会出现资源释放顺序不符合预期而导致问题。
2. 初始化前需要先调用aclrtSetDevice。
3. 初始化成功后重复调用Initialize属于幂等操作，直接返回SUCCESS，不会重复创建引擎或重新监听端口，参数变化也不会生效；如需使用新参数重新初始化，需先调用Finalize。

## Finalize

**功能说明**

HIXL资源清理函数。

**函数原型**

```cpp
void Finalize()
```

**参数说明**

无

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

无

**异常处理**

无

**约束说明**

- 需要和Initialize配对使用。
- 建议在调用Finalize前，链路进行断链以及对注册的内存进行解注册。
- Server需要等所有Client完成断链后调用，如果Server提前退出，Client断链以及数据传输过程会发生报错。
- 当Client需要操作Server端地址进行远端读写，Server端需要等Client完成远端读写之后才调用该接口，否则会出现失败。
- 该接口不能和其他接口并发调用。

## RegisterMem

**功能说明**

注册内存地址。用于TransferSync调用指定本地内存地址和远端内存地址，TransferSync指定的地址可以为注册的地址子集，其中本地内存地址需在当前HIXL进行注册，远端内存地址需要在远端HIXL进行注册。对同一内存区域（相同addr和相同len）重复调用RegisterMem，将返回SUCCESS并返回与首次注册相同的mem_handle，不会创建新的底层资源。

**函数原型**

```cpp
Status RegisterMem(const MemDesc &mem, MemType type, MemHandle &mem_handle)
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| mem | 输入 | 需要注册的内存的描述信息。类型为MemDesc。 |
| type | 输入 | 需要注册的内存的类型。类型为MemType。 |
| mem_handle | 输出 | 注册成功返回的内存handle, 可用于内存解注册。类型为MemHandle。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- 其他：失败

**异常处理**

无

**约束说明**

- 在调用Connect与对端建链之前需要完成所有local内存的注册。
- 建议单个Hixl实例注册的内存个数不超过4K个。注册数量过多可能存在device OOM风险；同时注册个数越多，建链耗时越长，过多易出现建链超时问题；需用户根据业务场景自行管控内存注册数量和大小。
<!-- npu="A3,910b" id8 -->
- 最大注册50GB的Device内存。当HDK版本低于25.5时，最大注册20GB的Host内存；当HDK版本大于等于25.5时，最大注册1TB的Host内存。注册内存越大，占用的OS内存越多。该约束支持的型号如下：
  <!-- npu="910b" id9 -->
  - Atlas A2系列产品
  <!-- end id9 -->
  <!-- npu="A3" id10 -->
  - Atlas A3系列产品
  <!-- end id10 -->
<!-- end id8 -->
  <!-- npu="A3,910b" id11 -->
- 注册Host内存需使用“aclrtMallocHost”进行申请，该接口申请的内存地址自动对齐。该约束支持的型号如下：
  <!-- npu="910b" id12 -->
  - Atlas A2系列产品
  <!-- end id12 -->
  <!-- npu="A3" id13 -->
  - Atlas A3系列产品
  <!-- end id13 -->
<!-- end id11 -->
<!-- npu="A3" id35 -->
- FabricMem场景的Host内存存在以下约束：HDK 25.5不支持`aclrtMemRetainAllocationHandle`，必须使用ADXL的`AdxlEngine::MallocMem`申请，并使用`AdxlEngine::FreeMem`释放；HDK 26.0及以上版本可以直接使用ACL接口管理。该约束支持的型号如下：
  <!-- npu="A3" id36 -->
  - Atlas A3系列产品
  <!-- end id36 -->
<!-- end id35 -->
- 注册Device内存使用“aclrtMalloc”进行申请，如通过HCCS传输，则内存分配规则需配置为ACL\_MEM\_MALLOC\_HUGE\_ONLY。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
<!-- npu="950" id14 -->
- Ascend 950PR&950DT系列产品场景下，使用host RoCE网卡当前不支持注册“aclrtMallocHost”申请出来的内存，可使用malloc等方式。
<!-- end id14 -->
<!-- npu="960" id94 -->
- Ascend 960DT系列产品场景下，使用host RoCE网卡当前不支持注册“aclrtMallocHost”申请出来的内存，可使用malloc等方式。
<!-- end id94 -->

## DeregisterMem

**功能说明**

解注册内存。对同一mem_handle重复调用DeregisterMem，第一次会正确释放资源，后续调用返回SUCCESS但不执行实际操作。传入未通过RegisterMem获取的handle（非null）时返回SUCCESS但不执行实际操作；传入nullptr时返回PARAM_INVALID。

**函数原型**

```cpp
Status DeregisterMem(MemHandle mem_handle)
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| mem_handle | 输入 | 调用RegisterMem接口注册内存返回的内存handle。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- 其他：失败。

**异常处理**

无

**约束说明**

- 调用该接口前需要先调用Disconnect将所有链路进行断链，确保所有内存不再使用。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。

## Connect

**功能说明**

与远端HIXL进行建链。

**函数原型**

```cpp
Status Connect(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| timeout_in_millis | 输入 | 建链的超时时间，单位：ms，默认值：1000。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- TIMEOUT：建链超时
- ALREADY\_CONNECTED：重复建链
- 其他：失败

**异常处理**

无。

**约束说明**

- 需要在Client和Server的Initialize接口初始化完成后调用。
  <!-- npu="A3,910b" id15 -->
- 当OPTION_LOCAL_COMM_RES配置为空、version为"1.0"或"1.2"时，使用集合通信的通信域方式进行建链，允许创建的最大通信数量=512，建链数量过多存在内存OOM及KV Cache传输的性能风险。该约束支持的型号如下：
  <!-- npu="910b" id16 -->
  - Atlas A2系列产品
  <!-- end id16 -->
  <!-- npu="A3" id17 -->
  - Atlas A3系列产品
  <!-- end id17 -->
  <!-- end id15 -->
- 当OPTION_LOCAL_COMM_RES配置version为"1.3"时（推荐使用，需要HDK版本大于等于25.5.0且toolkit包版本大于等于9.1.0），使用HixlCS能力进行建链，默认不限制链路数，可通过channel_pool.max_channel限制本端作为client主动建出的链路数。
- 建议超时时间配置200ms以上。
- 对端注册的内存超过4096块时，建链失败。
- 调用该接口前需提前注册所有本地以及远端内存，否则建链后注册不支持远端访问。
  <!-- npu="A3,910b" id18 -->
- 容器场景需在容器内映射“/etc/hccn.conf”文件或者确保默认路径“/usr/local/Ascend/driver/tools”下存在hccn_tool，如果两者都不能满足，则需要用户将hccn_tool所在路径配置到PATH中。配置实例如下，hccn_tool_install_path表示hccn_tool所在路径。该约束支持的型号如下：
  <!-- npu="910b" id19 -->
  - Atlas A2系列产品
  <!-- end id19 -->
  <!-- npu="A3" id20 -->
  - Atlas A3系列产品
  <!-- end id20 -->

  ```sh
  export PATH=$PATH:{hccn_tool_install_path}
  ```
  <!-- end id18 -->

<!-- npu="A3,910b" id38 -->
- 对于使用Device RoCE场景，同一通信集群内Device RoCE地址配置需保持一致，不支持IPv6-only节点与IPv4/IPv6双栈节点混合接入。该约束支持的型号如下：
  <!-- npu="910b" id39 -->
  - Atlas A2系列产品
  <!-- end id39 -->
  <!-- npu="A3" id40 -->
  - Atlas A3系列产品
  <!-- end id40 -->
<!-- end id38 -->

<!-- npu="A3,910b" id41 -->
- 对于使用Device RoCE场景，HIXL在获取RoCE设备IP地址时遵循以下原则：
  - **IPv4优先**：同时存在IPv4和IPv6地址时，优先使用IPv4地址。
  - **IPv6兜底**：当设备无IPv4地址但存在IPv6地址时，自动使用IPv6地址。
  - **无需额外配置**：用户无需新增配置项或显式指定地址族，HIXL自动从hccn.conf或hccn_tool获取设备IP地址。
  该约束支持的型号如下：
  <!-- npu="910b" id42 -->
  - Atlas A2系列产品
  <!-- end id42 -->
  <!-- npu="A3" id43 -->
  - Atlas A3系列产品
  <!-- end id43 -->
<!-- end id41 -->

- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。

## Disconnect

**功能说明**

与远端HIXL进行断链。

**函数原型**

```cpp
Status Disconnect(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| timeout_in_millis | 输入 | 断链的超时时间，单位：ms，默认值：1000。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- NOT\_CONNECTED：没有与对端创建连接
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Initialize接口完成初始化。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。

## ConnectAsync

**功能说明**

与远端HIXL进行异步建链。

**函数原型**

```cpp
Status ConnectAsync(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名 | 输入/输出 | 描述 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| timeout_in_millis | 输入 | 建链的超时时间，单位：ms，默认值：1000。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误（timeout_in_millis <= 0）
- RESOURCE\_EXHAUSTED：任务队列已满
- 其他：失败

**异常处理**

无。

**约束说明**

- 继承Connect接口的所有约束。
- 线程池线程数量和任务队列长度通过Hixl的Initialize接口进行配置。

  ```cpp
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"})";
  ```

- ConnectAsync/DisconnectAsync接口不与Connect/Disconnect接口混用。
- 对同一remote_engine下发多个任务时，按下发顺序执行；不同remote_engine的任务允许并发执行。获取的任务状态为最新下发任务的状态。

## DisconnectAsync

**功能说明**

与远端HIXL进行异步断链。

**函数原型**

```cpp
Status DisconnectAsync(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| timeout_in_millis | 输入 | 断链的超时时间，单位：ms，默认值：1000。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误（timeout_in_millis <= 0）
- RESOURCE\_EXHAUSTED：任务队列已满
- 其他：失败

**约束说明**

- 继承Disconnect接口的所有约束。
- 线程池线程数量和任务队列长度通过Hixl的Initialize接口进行配置。

  ```cpp
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
      R"({"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"})";
  ```

- ConnectAsync/DisconnectAsync接口不与Connect/Disconnect接口混用。
- 对同一remote_engine下发多个任务时，按下发顺序执行；不同remote_engine的任务允许并发执行。获取的任务状态为最新下发任务的状态。

## GetAsyncConnectStatus（查询指定连接状态）

**功能说明**

获取指定异步连接状态。

**函数原型**

```cpp
Status GetAsyncConnectStatus(const AscendString &remote_engine, AsyncConnectStatus &status)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| status | 输出 | 异步连接状态，枚举值如下。<br><br>-  NOT_CONNECT未连接<br>-  CONNECT_PENDING建链待执行<br>-  CONNECTING建链执行中<br>-  CONNECTED建链成功<br>-  CONNECT_FAILED建链失败<br>-  DISCONNECT_PENDING断链待执行<br>-  DISCONNECTING断链执行中 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Initialize接口完成初始化。
- 接口的返回值仅表示接口调用是否成功，异步建链/断链任务状态由输出参数表示。

## GetAsyncConnectStatus（查询全部连接状态）

**功能说明**

获取全部异步连接状态。

**函数原型**

```cpp
Status GetAsyncConnectStatus(std::map<AscendString, AsyncConnectStatus> &statuses)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| statuses | 输出 | 异步连接状态，枚举值如下。<br><br>-  NOT_CONNECT未连接<br>-  CONNECT_PENDING建链待执行<br>-  CONNECTING建链执行中<br>-  CONNECTED建链成功<br>-  CONNECT_FAILED建链失败<br>-  DISCONNECT_PENDING断链待执行<br>-  DISCONNECTING断链执行中 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Initialize接口完成初始化。
- 接口的返回值仅表示接口调用是否成功，异步建链/断链任务状态由输出参数表示。

## TransferSync

**功能说明**

与远端HIXL进行内存传输。

**函数原型**

```cpp
Status TransferSync(const AscendString &remote_engine,
                    TransferOp operation,
                    const std::vector<TransferOpDesc> &op_descs,
                    int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| operation | 输入 | 将远端内存读到本地或者将本地内存写到远端。 |
| op_descs | 输入 | 批量操作的本地以及远端地址。 |
| timeout_in_millis | 输入 | 传输的超时时间，单位：ms，默认值：1000。 |

**调用示例**

请参考[样例运行](../../../../examples/cpp/README.md)。

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- NOT\_CONNECTED：没有与对端创建连接
- TIMEOUT：传输超时
- RESOURCE_EXHAUSTED：资源耗尽
- 其他：失败
- UNSUPPORTED：PCIe 通道不支持本次传输方向

**约束说明**

PCIe 通道只支持 read 传输。建链成功后通道保留。当次 `TransferOp` 为 write 时，本次传输返回 `UNSUPPORTED` 并打印错误日志，不拆除通道，随后仍可继续提交 read 任务。`TransferAsync` 使用同一规则。

  <!-- npu="A3,910b" id21 -->
- 调用该接口之前，需要先调用Connect接口完成与对端的建链或者在HIXL初始化时开启了链路池机制（通过配置options中的OPTION_GLOBAL_RESOURCE_CONFIG参数进行开启）。该约束支持的型号如下：
  <!-- npu="910b" id22 -->
  - Atlas A2系列产品
  <!-- end id22 -->
  <!-- npu="A3" id23 -->
  - Atlas A3系列产品
  <!-- end id23 -->
  <!-- end id21 -->
- 开启自动建链时，建链阶段的超时时间由 `connect_config.timeout` 配置，未配置时使用本接口的 `timeout_in_millis`；`timeout_in_millis` 同时也是传输阶段的超时时间。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
  <!-- npu="A3,910b" id24 -->
- 系统默认开启中转内存池，在开启中转内存池情况下，op\_desc中本地内存和远端内存有一个未注册就会判断为需要走中转传输模式，且没有注册过的内存判断为Host内存，用户需保证地址合法。该约束支持的型号如下：
  <!-- npu="910b" id25 -->
  - Atlas A2系列产品
  <!-- end id25 -->
  <!-- npu="A3" id26 -->
  - Atlas A3系列产品
  <!-- end id26 -->
  <!-- end id24 -->
  <!-- npu="A3,910b" id27 -->
- 在中转传输模式下，所有op\_desc的传输类型需要相同，举例：所有的op\_desc都是本地Host内存往远端Host内存写。该约束支持的型号如下：
  <!-- npu="910b" id28 -->
  - Atlas A2系列产品
  <!-- end id28 -->
  <!-- npu="A3" id29 -->
  - Atlas A3系列产品
  <!-- end id29 -->
  <!-- end id27 -->
  <!-- npu="A3" id30 -->
- 在Fabric Mem传输模式下，所有op_descs的传输类型需要相同，系统会根据第一个op_desc的内存类型判定传输方向。该约束支持的型号如下：
  - Atlas A3系列产品
  <!-- end id30 -->
  <!-- npu="A3,910b" id81 -->
- 未开启Fabric Mem模式时，通过HCCS协议直传支持的传输方向与芯片型号相关：Atlas A2系列产品仅支持D2rD、rD2D方向；Atlas A3系列产品支持D2rD、rD2D、H2rD、rD2H方向。D2rH、rH2D、H2rH、rH2H方向不支持HCCS直传，如需使用HCCS进行D2rH、rH2D传输，Atlas A3系列产品可开启Fabric Mem模式（详见[EnableUseFabricMem](#option_enable_use_fabric_mem)）。各协议不同方向的实测带宽详见[通信性能数据](../../../../benchmarks/performance.md)。该约束支持的型号如下：
  <!-- npu="910b" id82 -->
  - Atlas A2系列产品
  <!-- end id82 -->
  <!-- npu="A3" id83 -->
  - Atlas A3系列产品
  <!-- end id83 -->
<!-- end id81 -->

## TransferAsync

**功能说明**

与远端HIXL进行批量异步内存传输。

**函数原型**

```cpp
  Status TransferAsync(const AscendString &remote_engine,
                       TransferOp operation,
                       const std::vector<TransferOpDesc> &op_descs,
                       const TransferArgs &optional_args,
                       TransferReq &req)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端HIXL的唯一标识。 |
| operation | 输入 | 将远端内存读到本地或者将本地内存写到远端。 |
| op_descs | 输入 | 批量操作的本地以及远端地址。 |
| optional_args | 输入 | 可选参数。user_data会随请求登记并在批量GetTransferStatus的TransferResult.user_data中原样返回。 |
| req | 输出 | 请求的句柄，用户查询传输的请求状态。 |

**调用示例**

```cpp
  //初始化客户端和服务端engine，并完成连接
  client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
```

**返回值说明**

- SUCCESS：成功
- NOT\_CONNECTED：没有与对端创建连接
- RESOURCE_EXHAUSTED：资源耗尽
- UNSUPPORTED：PCIe 通道不支持本次传输方向
- 其他：失败

**约束说明**

PCIe 通道只支持 read 传输。建链成功后通道保留。当次 `TransferOp` 为 write 时，本次传输返回 `UNSUPPORTED` 并打印错误日志，不拆除通道，随后仍可继续提交 read 任务。规则与 `TransferSync` 相同。

- 调用该接口之前，存在如下约束：
  - 需要先调用Connect接口完成与对端的建链。
  <!-- npu="A3,910b" id31 -->
  - 或者在HIXL初始化时开启了链路池机制（通过配置options中的OPTION_GLOBAL_RESOURCE_CONFIG参数进行开启）。该约束支持的型号如下：
    <!-- npu="910b" id32 -->
    - Atlas A2系列产品
    <!-- end id32 -->
    <!-- npu="A3" id33 -->
    - Atlas A3系列产品
    <!-- end id33 -->
  <!-- end id31 -->
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
- 当前异步传输仅支持直传，暂不支持中转传输，默认直传。
  <!-- npu="A3" id34 -->
- 在Fabric Mem传输模式下，所有op_descs的传输类型需要相同，系统会根据第一个op_desc的内存类型判定传输方向。该约束支持的型号如下：
  - Atlas A3系列产品
  <!-- end id34 -->
  <!-- npu="A3,910b" id84 -->
- 未开启Fabric Mem模式时，通过HCCS协议直传支持的传输方向与芯片型号相关：Atlas A2系列产品仅支持D2rD、rD2D方向；Atlas A3系列产品支持D2rD、rD2D、H2rD、rD2H方向。D2rH、rH2D、H2rH、rH2H方向不支持HCCS直传，如需使用HCCS进行D2rH、rH2D传输，Atlas A3系列产品可开启Fabric Mem模式（详见[EnableUseFabricMem](#option_enable_use_fabric_mem)）。各协议不同方向的实测带宽详见[通信性能数据](../../../../benchmarks/performance.md)。该约束支持的型号如下：
  <!-- npu="910b" id85 -->
  - Atlas A2系列产品
  <!-- end id85 -->
  <!-- npu="A3" id86 -->
  - Atlas A3系列产品
  <!-- end id86 -->
<!-- end id84 -->

## GetTransferStatus（查询指定传输请求）

**功能说明**

获取异步内存传输的状态。

**函数原型**

```cpp
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| req | 输入 | 请求的句柄，通过调用TransferAsync产生。 |
| status | 输出 | 传输状态，枚举值如下。<br><br>-  WAITING<br>-  COMPLETED<br>-  TIMEOUT（暂不支持）<br>-  FAILED |

**调用示例**

```cpp
  //初始化客户端和服务端engine，并完成连接
  Status transfer_status = client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
  //req是TransferAsync()的输出值，使用这个请求句柄进行传输状态查询
  Status query_status = client_engine.GetTransferStatus(req, status);
  //对传输状态进行检查，判断传输是否完成
  ...
```

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误
- NOT\_CONNECTED：没有与对端创建连接
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Connect接口完成与对端的建链。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
- 在调用TransferAsync接口进行异步传输后，需要使用该接口查询对应请求状态，如果查询状态是COMPLETED或FAILED，将释放相关资源。该场景下不支持再次查询。
- 异步传输时，用户自行判断是否超时，如果用户判断任务超时，需要调用Disconnect接口销毁链路，清理相关资源。

## GetTransferStatus（查询全部传输请求）

**功能说明**

获取所有异步内存传输的状态。

**函数原型**

```cpp
  Status GetTransferStatus(const GetTransferStatusArgs &args, std::vector<TransferResult> &results)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| args | 输入 | 获取所有异步传输请求的状态参数 |
| results | 输出 | 所有异步传输请求的状态 |

**调用示例**

```cpp
  //初始化客户端和服务端engine，并完成连接
  Status transfer_status = client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
  //req是TransferAsync()的输出值，使用这个请求句柄进行传输状态查询
  GetTransferStatusArgs args = { .max_query_count = 4, .skip_waiting = true };
  std::vector<TransferResult> results;
  Status query_status = client_engine.GetTransferStatus(args, results);
  //对传输状态进行检查，判断传输是否完成
  ...
```

**返回值说明**

- SUCCESS：成功
- UNSUPPORTED: Hixl初始化的options未配置LocalCommRes的version为1.3且未配置GlobalResourceConfig的comm_resource_config.protocol_desc包含uboe:device或ub_rtp:device时，不支持通过该接口查询
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Connect接口完成与对端的建链。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
- 在调用TransferAsync接口进行异步传输后，需要使用该接口查询所有请求状态，如果某请求状态是COMPLETED或FAILED，将释放相关资源。该场景下再次查询将不再返回该请求状态。
- 异步传输时，用户自行判断是否超时，如果用户判断任务超时，建议调用Disconnect接口销毁链路，清理相关资源。

## SendNotify

**功能说明**

向远端engine发送Notify信息。

**函数原型**

```cpp
  Status SendNotify(const AscendString &remote_engine,
                    const NotifyDesc &notify,
                    int32_t timeout_in_millis = 1000)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| remote_engine | 输入 | 远端Hixl的唯一标识。 |
| notify | 输入 | 要发送的Notify内容。内容中的notify_msg和name长度上限均为1024字节，由AscendString.GetLength()按存储字节数计量；多字节编码的字符数不等于此长度。 |
| timeout_in_millis | 输入 | 发送超时时间，单位：ms，默认值：1000。 |

**调用示例**

```cpp
// client_engine已完成初始化，并已与remote_engine建链。
NotifyDesc notify;
notify.name = AscendString("cache_ready");
notify.notify_msg = AscendString("block_0");
Status ret = client_engine.SendNotify(remote_engine, notify, 1000);
if (ret != SUCCESS) {
  // 处理发送失败。
}
```

**返回值说明**

- SUCCESS：成功
- PARAM\_INVALID：参数错误（timeout_in_millis <= 0，或notify.name/notify_msg长度超过1024）
- 其他：失败

**约束说明**

- 调用该接口之前，需要先调用Connect接口完成与对端的建链。
- 该接口需要和Initialize运行在同一个线程上，如需切换线程调用该接口，需要在Initialize所在线程调用“aclrtGetCurrentContext”获取context，并在新线程调用“aclrtSetCurrentContext”设置context。
- 每条链路中最多存在4096条Notify，需要确保远端Hixl及时调用GetNotifies接口消费Notify防止触发上限导致发送失败。

## GetNotifies

**功能说明**

获取当前Hixl内所有Server收到的Notify信息，并清空已收到信息。

**函数原型**

```cpp
  Status GetNotifies(std::vector<NotifyDesc> &notifies)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| notifies | 输出 | 存放notify信息的vector。 |

**调用示例**

```cpp
std::vector<NotifyDesc> notifies;
Status ret = server_engine.GetNotifies(notifies);
if (ret != SUCCESS) {
  // 处理获取失败。
}
```

**返回值说明**

- SUCCESS：成功
- 其他：失败

**约束说明**

无

## GetCapability

**功能说明**

查询库能力特性。上层可在Initialize之前调用该接口，探测当前Hixl库是否支持特定能力（如Auto Connect、Client/Server通信），避免硬编码默认值或与旧版.so不兼容。

**函数原型**

```cpp
static Status GetCapability(FeatureType feature_type, int32_t &value)
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| feature_type | 输入 | 特性类型，取值参见FeatureType。 |
| value | 输出 | 特性支持情况。1表示支持（FEATURE_SUPPORTED），0表示不支持（FEATURE_NOT_SUPPORTED）。 |

**调用示例**

```cpp
int32_t value = FEATURE_NOT_SUPPORTED;
Status ret = Hixl::GetCapability(AUTO_CONNECT, value);
if (ret != SUCCESS) {
  // 处理查询失败。
}
bool supports_auto_connect = (value == FEATURE_SUPPORTED);
```

**返回值说明**

- SUCCESS：成功。未知或不支持的特性类型时，`value` 为 `FEATURE_NOT_SUPPORTED`
- PARAM_INVALID：参数非法（feature_type为负数）

**约束说明**

- 无需调用Initialize即可调用。
- 静态方法，不依赖Hixl实例。

## ExportLocalMD

**功能说明**

导出本端引擎的元数据，供对端通过ImportRemoteMD导入，导入后对端可以访问本端注册的内存。本端注册了新的内存、需要让对端访问时，可以只导出这些内存：handles非空时只导出这些句柄对应的内存，为空或缺省时导出全部已注册内存。导出的元数据由HIXL生成，应用原样传递给对端即可，不需要解析。

**函数原型**

```cpp
  Status ExportLocalMD(AscendString &md, const std::vector<MemHandle> &handles = {},
                       const ExportArgs &export_args = {});
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| md | 输出 | 导出的元数据字符串。 |
| handles | 输入 | 只导出指定内存时，传入这些内存的句柄；为空或缺省时导出全部已注册内存。 |
| export_args | 输入 | 预留扩展参数，当前不做校验，缺省即可。 |

**调用示例**

```cpp
  hixl::Hixl engine;
  std::map<hixl::AscendString, hixl::AscendString> options;
  options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"connect_config.listen_info":"10.0.0.12:38521"})";
  (void)engine.Initialize("node-A", options);
  hixl::AscendString md;
  Status ret = engine.ExportLocalMD(md);

  // 注册内存后只导出新注册的内存
  hixl::MemDesc mem_desc{addr, len};
  hixl::MemHandle handle = nullptr;
  ret = engine.RegisterMem(mem_desc, hixl::MemType::MEM_HOST, handle);
  const std::vector<hixl::MemHandle> handles{handle};
  ret = engine.ExportLocalMD(md, handles);
```

**返回值说明**

- SUCCESS：成功。
- UNSUPPORTED：引擎未处于监听状态。
- PARAM_INVALID：handles中有未注册的句柄、导出的内存超过4096条，或导出的元数据超过4MB。
- 其他：失败，返回相应错误码。

**约束说明**

- 需先调用Initialize；未处于监听状态（如ip:port形式的引擎仅传ip未传端口）时返回UNSUPPORTED。
- 导出的内存条目数不超过4096，元数据长度不超过4MB。
- named engine（local_engine传非ip:port格式的唯一字符串；IPv6地址形式 `[ip]` 或 `[ip]:port` 视为地址）在未配置 `connect_config.listen_info` 时，初始化自动探测IP（优先物理网卡、同优先级内IPv4优先，均不可用时才使用虚拟网卡；回环、链路本地与未指定地址不会被选中）并自动分配端口（端口0），实际端口以本接口导出的listen_info为准。
- `GlobalResourceConfig` 新增 `connect_config.listen_info` 配置（格式ip:port，端口必须为 [1,65535]，端口0返回参数错误），仅named engine生效；ip:port形式的引擎配置该字段返回PARAM_INVALID。
- named engine仅hixl_cs引擎支持。
  <!-- npu="910b" id88 -->
  - Atlas A2系列产品：需通过EnableUbMem/LocalCommRes(1.3)/protocol_desc/BufferPool=0:0选中hixl_cs。
  <!-- end id88 -->

## ImportRemoteMD

**功能说明**

导入远端引擎元数据并建立链路，使本端可以访问对端注册的内存。对端注册了新的内存后，导入对端重新导出的元数据即可访问。

**函数原型**

```cpp
  Status ImportRemoteMD(const AscendString &md, AscendString &remote_engine, const ImportArgs &import_args = {});
```

**参数说明**

| 参数名称 | 输入/输出 | 取值说明 |
| --- | --- | --- |
| md | 输入 | 远端通过ExportLocalMD导出的元数据，原样传入。 |
| remote_engine | 输出 | 解析出的远端引擎名，后续传输以其为目标。 |
| import_args | 输入 | 预留扩展参数，当前不做校验，缺省即可。 |

**调用示例**

```cpp
  // engineB 导入 engineA 的元数据 md 后直接传输
  hixl::AscendString remote_engine;
  Status ret = engineB.ImportRemoteMD(md, remote_engine);
  hixl::TransferOpDesc desc{local_addr, remote_addr, len};
  ret = engineB.TransferSync(remote_engine, hixl::WRITE, {desc}, 3000);
```

**返回值说明**

- SUCCESS：成功。
- UNSUPPORTED：当前引擎不支持元数据导入。
- PARAM_INVALID：参数错误，详见约束说明。
- FAILED：链路正被未完成的传输占用，待其完成后重新调用。
- 其他：失败，返回相应错误码。

**约束说明**

- 需先调用Initialize；调用方需自行保证本接口与Connect/Disconnect不在同一引擎上并发调用，不建议与Finalize并发调用。
- 不暴露超时参数，内部建链超时由 `connect_config.timeout` 配置，未配置时为3000ms。
- md非法、缺字段，或md的engine_name与本端引擎名相同时返回PARAM_INVALID；未知字段忽略（前向兼容），version须为 `1.0`；链路存在时，md的listen_info与该链路建立时使用的远端地址不一致（含首次导入前已按该引擎名建链的情况）返回PARAM_INVALID，需先Disconnect清理旧链路，再ImportRemoteMD新md恢复。
- md长度不超过4MB，engine_name须满足引擎名规则（ip:port地址形式，或不含 ':'、'/'、空格、制表符及控制字符的1~255字节名字）；不满足时返回PARAM_INVALID。
- 元数据与上次导入的相同，且建链后本端未注册新内存时，直接返回SUCCESS，尚未完成的传输不受影响（本接口不检测链路是否存活）。元数据有变化或本端注册了新内存时，需要重新同步；此时若链路上有尚未完成的异步传输（或正被其他操作使用），返回 `FAILED`，不中断这些传输，待其完成后重新调用。
- 导入的元数据保留至引擎Finalize；对端持续使用新引擎名（如带序号滚动重启）时保留的元数据不断累积，长跑进程需控制引擎生命周期。
- 对端注册或注销内存后，需由对端重新调用ExportLocalMD并重新分发md；否则本端无法感知变化，对其新内存的传输在提交时返回PARAM_INVALID。
- named engine名字规则：不含':'、'/'、空格、制表符及控制字符，长度1~255字节；含':'的非地址字符串会被拒绝（防止地址笔误静默变引擎名）。
- named engine仅hixl_cs引擎支持。
  <!-- npu="910b" id87 -->
  - Atlas A2系列产品：需通过EnableUbMem/LocalCommRes(1.3)/protocol_desc/BufferPool=0:0选中hixl_cs。
  <!-- end id87 -->
- 后续传输使用本接口返回的remote_engine作为目标引擎标识。
