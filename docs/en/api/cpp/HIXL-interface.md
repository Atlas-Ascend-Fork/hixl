# HIXL API

<!-- md-trans-meta sourceCommit=7efcbeaee803c5b8b681c106db8d884770d78c4f translatedAt=2026-12-18T03:43:26.861Z pushedAt=2026-12-18T08:43:28.403Z nl=2 -->

## Supported Products

<!-- npu="950" id1 -->
- Ascend 950PR&950DT products: Supported
<!-- end id1 -->
<!-- npu="A3" id2 -->
- Atlas A3 products: Supported
<!-- end id2 -->
<!-- npu="910b" id3 -->
- Atlas A2 products: Supported
<!-- end id3 -->

<!-- npu="910b" id37 -->
Note: For Atlas A2 products, only the Atlas 800I A2 inference server and A200I A2 Box heterogeneous component are supported.
<!-- end id37 -->

## HIXL Constructor

**Function description**

Creates an HIXL object.

**Prototype**

```cpp
Hixl()
```

**Parameter description**

None

**Return value**

None

**Exception handling**

None

**Constraints**

None

## \~Hixl\(\)

**Function description**

HIXL object destructor.

**Prototype**

```cpp
~Hixl();
```

**Parameter description**

None

**Return value**

None

**Exception handling**

None

## Initialize

**Function description**

Initializes HIXL. This API must be called before calling other APIs.

**Prototype**

```cpp
Status Initialize(const AscendString &local_engine, const std::map<AscendString, AscendString> &options)
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| local_engine | Input | HIXL identifier, which must be unique within the scope of all participating link establishments. For IPv4, the format is host_ip:host_port or host_ip. For IPv6, the format is [host_ip]:host_port or [host_ip]. Configuring a loopback IP is not recommended because loopback IPs are prone to conflicts in scenarios where multiple HIXL instances interact.<br>When host_port is set and host_port>0, the current HIXL acts as the server and listens on the configured port. If host_port is not set or host_port<=0, the current HIXL acts as the client and does not start listening. |
| options | Input | HIXL initialization parameter dictionary (both keys and values are strings). For supported options and values, see [options option description](#options-option-description). |

<a id="options-option-description"></a>

**options option description**

`options` is a key-value string dictionary. The key is the "Option Key" in the following table, and the value is always a string. For values and constraints, see the subsequent option sections. For options supported by each product, see "Options Supported by Each Product" below.

**Table 1** options list

| Option Key | Constant | Value Format | Required/Optional | Default Value | Description |
| --- | --- | --- | --- | --- | --- |
| `"EnableUseFabricMem"` | `OPTION_ENABLE_USE_FABRIC_MEM` | `"0"`/`"1"` | Optional | Not configured (disabled) | Enables Fabric Mem mode. See [EnableUseFabricMem](#option_enable_use_fabric_mem). |
| `"BufferPool"` | `OPTION_BUFFER_POOL` | `"${BUFFER_NUM}:${BUFFER_SIZE}"`, in MB | Optional | `"4:8"` | Relay memory pool configuration. See [BufferPool](#option_buffer_pool). |
| `"RdmaTrafficClass"` | `OPTION_RDMA_TRAFFIC_CLASS` | Integer, [0,255] and a multiple of 4 | Optional | `132` | RDMA NIC traffic class. See [RDMA configuration](#option_rdma). |
| `"RdmaServiceLevel"` | `OPTION_RDMA_SERVICE_LEVEL` | Integer, [0,7] | Optional | `4` | RDMA NIC service level. See [RDMA configuration](#option_rdma). |
| `"AutoConnect"` | `OPTION_AUTO_CONNECT` | `"0"`/`"1"` | Optional | Not configured (disabled) | Automatic link establishment mode. See [AutoConnect](#option_auto_connect). |
| `"GlobalResourceConfig"` | `OPTION_GLOBAL_RESOURCE_CONFIG` | JSON string | Optional | Not configured | Global resource configuration. See [GlobalResourceConfig](#option_global_resource_config). |
| `"LocalCommRes"` | `OPTION_LOCAL_COMM_RES` | JSON string | Optional | Not configured | Local communication resource. See [LocalCommRes](#option_local_comm_res). |

**Options Supported by Each Product**

<!-- npu="910b" id56 -->
- Atlas A2 products: `BufferPool`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id56 -->
<!-- npu="A3" id57 -->
- Atlas A3 products: `EnableUseFabricMem`, `BufferPool`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id57 -->
<!-- npu="950" id58 -->
- Ascend 950PR&950DT products: `EnableUseFabricMem`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id58 -->

> Note: `RdmaTrafficClass` and `RdmaServiceLevel` apply only to RoCE scenarios. For environment variables, see [HCCL Environment Variables](https://gitcode.com/cann/hccl/blob/9.3.0/docs/en/user_guide/hccl_env/README.md). For ranktable, see [HCCL Collective Communication Library](https://gitcode.com/cann/hccl/blob/9.3.0/docs/en/user_guide/README.md).

<a id="option_enable_use_fabric_mem"></a>

**EnableUseFabricMem (OPTION_ENABLE_USE_FABRIC_MEM)**

- Option key: `"EnableUseFabricMem"`.
- Value: `"0"` disables Fabric Mem mode; `"1"` enables Fabric Mem mode.
- Default value: Not configured (disabled).
- Purpose: Enables Fabric Mem mode, which applies to scenarios that need to use HCCS for D2RH and RH2D transmission.
- Constraints:
  - In cluster scenarios, the configuration values of all nodes must be consistent.
  - When configured simultaneously with `"BufferPool"`, `"BufferPool"` only supports `"0:0"` (disables the relay memory pool).
- Example:

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_ENABLE_USE_FABRIC_MEM] = "1";
```

<a id="option_buffer_pool"></a>

**BufferPool (OPTION_BUFFER_POOL)**

- Option key: `"BufferPool"`.
- Value: `"${BUFFER_NUM}:${BUFFER_SIZE}"`, in MB. When configured as `"0:0"`, the relay memory pool is disabled.
- Default value: `"4:8"`.
- Purpose: Configures the relay memory pool and enables relay transmission mode, which applies to scenarios that need to use a relay buffer for transmission, such as when the RDMA-registered host memory size is limited, or when multiple small memory blocks (such as 128K) need to be relayed to improve performance.
- Constraints:
  - When configured simultaneously with `"EnableUseFabricMem"`, this option only supports `"0:0"` (disables the relay memory pool).
  - All locations that use this configuration must be filled with the same value.
  - In concurrency scenarios, it is recommended to increase `${BUFFER_NUM}`.
  <!-- npu="A3,910b" id51 -->
  - When configured as `"0:0"` and the hcomm/toolkit version is greater than or equal to 9.1.0, HIXL uses the HixlCS capability to establish links. The number of links is unlimited by default, and channel_pool.max_channel can be used to limit the number of links actively established by the local end acting as the client.
  - In Atlas A2 product scenarios, if this option is not configured, the server side only supports D2D when using the HCCS transmission protocol.
  <!-- end id51 -->
- Example:

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_BUFFER_POOL] = "4:8";
```

<a id="option_rdma"></a>

**RDMA Configuration (OPTION_RDMA_TRAFFIC_CLASS / OPTION_RDMA_SERVICE_LEVEL)**

- Option keys: `"RdmaTrafficClass"` and `"RdmaServiceLevel"`.
- Values:
  - `"RdmaTrafficClass"`: Integer, with a value range of [0,255], and must be a multiple of 4.
  - `"RdmaServiceLevel"`: Integer, with a value range of [0,7].
- Default value: `"RdmaTrafficClass"` defaults to `132`; `"RdmaServiceLevel"` defaults to `4`.
- Purpose: Configures the traffic class and service level of the RDMA NIC, which are functionally equivalent to the environment variables `HCCL_RDMA_TC` and `HCCL_RDMA_SL`, respectively. When both are configured simultaneously, this option takes precedence; when only one is configured, the configured one takes precedence.
- Constraints: Applies to RoCE scenarios.
- Example:

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_RDMA_TRAFFIC_CLASS] = "132";
options[hixl::OPTION_RDMA_SERVICE_LEVEL] = "4";
```

<a id="option_auto_connect"></a>

**AutoConnect (OPTION_AUTO_CONNECT)**

- Option key: `"AutoConnect"`.
- Value: `"0"` indicates that Auto Connect mode is disabled; `"1"` indicates that Auto Connect mode is enabled.
- Default value: not configured (disabled).
- Purpose: When enabled, transmission can be performed directly without connection establishment.
- Constraints: After a transmission exception occurs or the peer is destroyed, abnormal links are automatically cleaned up. Peer destruction detection relies on the heartbeat mechanism, with a default heartbeat interval of 10s.
- Example:

```cpp
std::map<hixl::AscendString, hixl::AscendString> options;
options[hixl::OPTION_AUTO_CONNECT] = "1";
```

<a id="option_global_resource_config"></a>

**GlobalResourceConfig (OPTION_GLOBAL_RESOURCE_CONFIG)**

- Option key: `"GlobalResourceConfig"`.
- Value: JSON string.
- Default value: not configured.
- Purpose: Configures HIXL global resources, including communication resources and connection establishment, data transmission batches, Fabric Mem, asynchronous link establishment/disconnection connection pools, link pools, and the local communication resource file (used together with [LocalCommRes](#option_local_comm_res)). All fields are listed in the following table.

**Table: GlobalResourceConfig Field List**

| Field | Data Type | Required/Optional | Description |
| --- | --- | --- | --- |
| comm_resource_config.protocol_desc | String or string array | Optional | Restricts the available communication protocols and communication device location range. For details, see [protocol_desc](#grc_protocol_desc). |
| comm_resource_config.link_priority | String or single-element string array | Optional | D2D link priority of UB CTP in the same instance. Strictly uppercase, defaulting to `"PEER2NET"`. For details, see [link_priority](#grc_link_priority). |
| comm_resource_config.listen_port | JSON number or pure numeric string | Optional | Listening port of the device-side NIC. For details, see [listen_port](#grc_listen_port). |
| comm_resource_config.qos | Number | Optional | Communication protocol qos. For details, see [qos](#grc_qos). |
| comm_resource_config.max_active_channels | Number | Optional | Number of simultaneously active transmission channels on the device side in CS scenarios. For details, see [max_active_channels](#grc_max_active_channels). |
| roce_config.hixl_backend | Boolean | Optional | Controls whether `roce:host` uses the HIXL native verbs path, defaulting to **false**. For details, see [hixl_backend](#grc_hixl_backend). |
| roce_config.retry_cnt | Number or decimal numeric string | Optional | Upper limit of the RDMA retransmission count, ranging from [1, 7] and defaulting to **7**. Takes precedence over the environment variable `HCCL_RDMA_RETRY_CNT`. For details, see [roce](#grc_roce). |
| roce_config.timeout | Number or decimal numeric string | Optional | RDMA retransmission timeout exponent, ranging from [5, 20] and defaulting to **20**. Takes precedence over the environment variable `HCCL_RDMA_TIMEOUT`. For details, see [roce](#grc_roce). |
| comm_resource_config.multi_channel.num_workers | Number | Optional | Number of workers for multi-channel concurrent transmission. For details, see [multi_channel](#grc_multi_channel). |
| comm_resource_config.multi_channel.split_batch_size | Number | Optional | Buffer split granularity for multi-channel concurrent transmission. For details, see [multi_channel](#grc_multi_channel). |
| comm_resource_config.nic_topo_path | String | Optional | Specifies the affinity relationship between the host RoCE NIC and the device. For details, see [nic_topo_path](#grc_nic_topo_path). |
| transfer_config.max_transfer_count_per_batch | Number or decimal numeric string | Optional | Maximum number of buffers contained in a single internal transmission batch. For details, see [max_transfer_count_per_batch](#grc_transfer_batch). |
| transfer_config.max_inflight_desc | Number or decimal numeric string | Optional | Upper limit on the total number of in-flight descriptors allowed when a transmission task is dispatched. See [max_inflight_desc](#grc_max_inflight_desc). |
| fabric_memory.max_capacity | Number or numeric string | Optional | Virtual memory pool size. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.start_address | Number or numeric string | Optional | Start address of the virtual memory pool. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.task_stream_num | Number or numeric string | Optional | Number of streams used by a single task. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.enable_aicpu_unfold | Boolean | Optional | Whether to unfold by AI CPU. For details, see [fabric_memory](#grc_fabric_memory). |
| connect_pool.thread_num | Number or numeric string | Optional | Connection pool thread count. For details, see [connect_pool](#grc_connect_pool). |
| connect_pool.task_queue_capacity | Number or numeric string | Optional | Connection pool task queue capacity. For details, see [connect_pool](#grc_connect_pool). |
| channel_pool.max_channel | Number or numeric string | Optional | Maximum number of links. For details, see [channel_pool](#grc_channel_pool). |
| channel_pool.high_waterline | Number or numeric string | Optional | High watermark threshold for link reclamation. Communicator mode only. For details, see [channel_pool](#grc_channel_pool). |
| channel_pool.low_waterline | Number or numeric string | Optional | Low watermark threshold for link reclamation. Communicator mode only. For details, see [channel_pool](#grc_channel_pool). |
| tls_config.cert_file | String | Required when TLS is enabled | Control-plane TCP TLS certificate file path. For details, see [tls_config](#grc_tls_config). |
| tls_config.key_pem | String | Required when TLS is enabled | Control-plane TCP TLS private key PEM content. A single content is up to 64KB; exceeding this returns a parameter error. For details, see [tls_config](#grc_tls_config). |
| tls_config.ca_file | String | Required when TLS is enabled | CA file path used to verify the peer certificate. For details, see [tls_config](#grc_tls_config). |
| tls_config.ciphers | String | Optional | OpenSSL cipher suite, which takes effect only for TLS 1.2. For details, see [tls_config](#grc_tls_config). |
| local_comm_res_path | String | Optional | Local communication resource JSON file path, used together with **LocalCommRes**. For details, see [local_comm_res_path](#grc_local_comm_res_path). |
| topo_file_path | String | Optional | Hardware topology JSON file path used when automatically generating **LocalCommRes**. For details, see [topo_file_path](#grc_topo_file_path). |

**Applicable Products**

<!-- npu="950" id70 -->
- `comm_resource_config.link_priority`: Only supports Ascend 950PR&950DT products.
<!-- end id70 -->
<!-- npu="950" id69 -->
- `comm_resource_config.nic_topo_path`: Only supports Ascend 950PR&950DT products.
<!-- end id69 -->
<!-- npu="950,A3" id64 -->
- `fabric_memory.*`: Only supports Atlas A3 products and Ascend 950PR&950DT products.
<!-- end id64 -->
<!-- npu="A3,910b" id65 -->
- `channel_pool.high_waterline` and `channel_pool.low_waterline`: Only supported for Atlas A2 products and Atlas A3 products in communicator mode.
<!-- end id65 -->

**Detailed Description and Examples**

**Communication Resources and Connection Establishment (`comm_resource_config.*`)**

<a id="grc_protocol_desc"></a>

- **protocol_desc**: Configures the available communication protocols and the communication device location range. In UB CTP pure URMA mode, `ub_ctp` can be used; other configurations use `${protocol}:${placement}`.
  - Supported values: `"ub_ctp"`, `"ubmem"`, `"roce:device"`, `"hccs:device"`, `"ub_ctp:device"`, `"ub_ctp:host"`, `"uboe:device"`, `"ub_rtp:device"`, `"roce:host"`.
  - Filtering behavior: After configuration, the explicitly configured `endpoint_list` and the automatically generated `endpoint_list` in `LocalCommRes` are filtered by this range. An explicitly configured `LocalCommRes` is not additionally filtered when this field is not configured.
  <!-- npu="950" id59 -->
  - Notes for Ascend 950PR&950DT products:
    - When this field is not configured or `protocol_desc` is set to empty, HIXL attempts to generate the LocalCommRes resources required by `"ub_ctp:device"`, `"uboe:device"`, and `"ub_rtp:device"`, and does not filter the generated results.
    - When only `"ub_ctp:device"` is configured, Device UB resources are automatically generated, and Host memory is mapped to Device addresses through UBMEM and then transmitted over Device UB links. When both `"ub_ctp:device"` and `"ub_ctp:host"` are configured, Device+Host UB resources are automatically generated and the pure URMA path is used. Configuring `"ub_ctp"` is equivalent to the above combination. When only `"ub_ctp:host"` is configured, only the Host UB CTP Endpoint is retained.
    - When `"roce:host"` is explicitly configured, the hixl engine generates the resources required by Host RoCE. `nic_topo_path` can be configured to specify the affinity relationship. When certain conditions are met, if `nic_topo_path` is not configured, it is automatically selected based on the DCMI API detection result. For details, see [nic_topo_path](#grc_nic_topo_path).
    - When `"ubmem"` is explicitly configured, the Device ubmem endpoint is automatically generated.
    - When `HCCL_INTRA_ROCE_ENABLE=1` is set in the environment variables, only RoCE is used for transmission. In this case, regardless of what is configured in protocol_desc, only RoCE is used for transmission.
  <!-- end id59 -->
  - When `LocalCommRes` is manually configured, `"ub_ctp"` requires both Device and Host UB CTP Endpoints to be provided.
  <!-- npu="950,A3" id63 -->
  - `ubmem` only supports intra-supernode transmission and only supports Atlas A3 products and Ascend 950PR&950DT products (currently only within a single server). For Atlas A3 products, to enable automatic selection of the roce protocol across supernodes, configure it as `["ubmem", "roce:device"]` simultaneously.
  <!-- end id63 -->

<a id="grc_link_priority"></a>

- **link_priority**: Configures the D2D link establishment priority of `ub_ctp` in the same instance. The value is strictly uppercase and only supports `"PEER2NET"` (CLOS) and `"PEER2PEER"` (fullmesh direct connection). Case conversion and whitespace removal are not performed.
  - Supports a string or a single-element string array, for example, `"PEER2NET"` or `["PEER2NET"]`. An empty string, an empty array, a multi-element array, an invalid value, or an invalid type returns `PARAM_INVALID`.
  - When not configured, defaults to `"PEER2NET"`; when both types are matchable, CLOS takes priority. Configuring `"PEER2PEER"` restores the original direct-connection-first behavior. When the priority type cannot be matched, it automatically falls back, and within the same type the existing plane selection order is retained.
  - In the scenario where device-side UB CTP resources are generated by default, when `comm_resource_config.protocol_desc` is not configured, this field also takes effect without explicitly specifying the protocol.
  - Currently, only one link is still selected per communication direction. This field only affects the D2D link selection of UB CTP within the same instance.
  - Default behavior change: when both matchable CLOS and fullmesh links exist, the default priority changes from fullmesh-first to CLOS-first.

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"comm_resource_config.protocol_desc":["ub_ctp:device"],
        "comm_resource_config.link_priority":"PEER2PEER"})";
```

Example of configuring only the link priority while retaining the default protocol selection:

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] =
    R"({"comm_resource_config.link_priority":"PEER2PEER"})";
```

<a id="grc_listen_port"></a>

- **listen_port**: Configures the listening port of the device-side NIC. Value Range: [1, 65535]. Usage is described as follows.

<!-- npu="910b" id44 -->
  - Atlas A2 products: When not configured, port `16666` is used by default.
<!-- end id44 -->
<!-- npu="A3" id45 -->
  - Atlas A3 products: When not configured, port `16666` is used by default.
<!-- end id45 -->
<!-- npu="950" id46 -->
  - Ascend 950PR&950DT products: When not configured, the underlying communication component automatically selects an available port, and HIXL automatically queries the actual listening port.
<!-- end id46 -->

<a id="grc_qos"></a>

- **qos**: Configures the QoS of the communication protocol. Value Range: [0, 7]. Defaults to 0 when not configured.

<a id="grc_max_active_channels"></a>

- **max_active_channels**: In the CS scenario, configures the number of simultaneously active transmission channels on the device side. Value range: [1, 8192]. Defaults to **128** when not configured. Each active channel consumes two stream resources. The configured value must reserve margin based on the stream resource upper limit of the current card form and the number of streams already created in the service. For the stream resource upper limits of different card forms, see **aclrtCreateStream** in the [Runtime API Reference](https://gitcode.com/cann/runtime/blob/9.3.0/docs/en/api_ref/README.md). If the value exceeds [1, 8192], **Initialize** returns a parameter error.

<a id="grc_hixl_backend"></a>

- **roce_config.hixl_backend**: Controls whether the host RoCE (`roce:host`) communication path uses the HIXL native RDMA verbs implementation.
  - Value: a boolean (`true` or `false`). Defaults to `false` when not configured. If a non-boolean type is passed, initialization returns `PARAM_INVALID`.
  - Scope: Takes effect only for the `roce:host` endpoint. When set to `false`, the original HCOMM implementation is used; when set to `true`, HIXL directly calls RDMA verbs to perform connection establishment and one-sided transmission. Other protocols (such as `roce:device`, `hccs:device`, `ub_ctp`, and `ubmem`) are not affected by this field.
  - Connection establishment constraint: This configuration must be consistent on both communication ends (server and client), and both endpoints must be `roce:host`. If the configurations are inconsistent or the peer is not `roce:host`, connection establishment or client creation returns a failure.

Example:

```json
{
    "comm_resource_config.protocol_desc": ["roce:host"],
    "roce_config.hixl_backend": true
}
```

<a id="grc_roce"></a>

- **roce_config.retry_cnt / roce_config.timeout**: RoCE RDMA retransmission configuration.
  - `retry_cnt`: Value range: [1, 7]. Default: **7**. Configures the hard retransmission count upper limit of the RDMA RC QP (corresponding to `ibv_qp_attr.retry_cnt`). When explicitly configured, it takes priority over the environment variable `HCCL_RDMA_RETRY_CNT`; when not configured, it falls back to reading `HCCL_RDMA_RETRY_CNT` (if still not set, the default value **7** is used).
  - `timeout`: Value range: [5, 20]. Default: **20**. Configures the ACK timeout exponent of the RDMA RC QP (corresponding to `ibv_qp_attr.timeout`; a single ACK timeout is approximately $4.096\ \mu\text{s} \times 2^{\text{timeout}}$). When explicitly configured, it takes priority over the environment variable `HCCL_RDMA_TIMEOUT`; when not configured, it falls back to reading `HCCL_RDMA_TIMEOUT` (if still not set, the default value **20** is used).

Example:

```json
{
    "comm_resource_config.protocol_desc": ["roce:host"],
    "roce_config.hixl_backend": true,
    "roce_config.retry_cnt": 7,
    "roce_config.timeout": 20
}
```

<a id="grc_multi_channel"></a>

- **multi_channel.num_workers / multi_channel.split_batch_size**: Multi-channel concurrent transmission configuration.
  - `num_workers`: Value Range: [1, 16]. Default: 1 (multi-channel disabled). After configuration, N independent CS clients are created during connection establishment for the UBOE, UB_RTP, Host RoCE, UB_CTP, HCCS, and Device RoCE protocols. Both synchronous transmission and asynchronous transmission support multi-channel concurrency, improving bandwidth in small-packet scenarios. A larger number of workers consumes more device resources such as threads and Streams. A value not exceeding 8 is recommended.
  - `split_batch_size`: Value Range: [1, 4294967295]. Default: 128. Multi-channel splitting is enabled when the number of buffers in a single transmission is greater than split_batch_size. The actual number of workers after splitting is determined by both num_workers and the number of buffers, and does not exceed num_workers.

Example:

```sh
{
    "comm_resource_config.protocol_desc": ["ub_ctp:device", "ub_ctp:host"], //Optional. Restricts the available communication protocols and communication device location range.
    "comm_resource_config.listen_port": "26666", //Optional. Listening port of the device-side NIC. Value Range: [1, 65535].
    "comm_resource_config.qos": 0, //Optional. QoS of the communication protocol. Value Range: [0, 7]. Default: 0.
    "comm_resource_config.max_active_channels": "128", //Optional. Number of simultaneously active transmission channels on the device side in the CS scenario. Value Range: [1, 8192]. Default: 128.
    "comm_resource_config.multi_channel.num_workers": 1, //Optional. Number of workers for multi-channel concurrent transmission. Value Range: [1, 16]. Default: 1.
    "comm_resource_config.multi_channel.split_batch_size": 128 //Optional. Buffer splitting granularity for multi-channel concurrent transmission. Value Range: [1, 4294967295]. Default: 128.
}
```

<a id="grc_nic_topo_path"></a>

- **nic_topo_path** (`comm_resource_config.nic_topo_path`): Specifies the affinity between the Host RoCE NIC and the device. The value is the path of the host NIC topology JSON file. An empty string is treated as not configured. This field takes effect only when LocalCommRes is not specified; when the local communication resource is already specified through `LocalCommRes` or `local_comm_res_path`, this field is not read and the path is not validated.
  - When a non-empty path is configured, this JSON file is used to specify the affinity. The target file must be a regular file with a size within the range [1 byte, 1 MiB]. If the file does not exist, is not a regular file, is empty, exceeds the size limit, or cannot be opened, Initialize fails. The JSON content is validated when the Host RoCE endpoint is generated; if the content is invalid, generation fails.
  - When not configured or configured as an empty string, the DCMI API is used in attempt to detect NIC affinity. Only for server and pod product forms, and only when the HDK version is not lower than `26.2.RC1.B082` and the 1825 version is not lower than `30.1.2.72`, does the HIXL engine automatically select the host RoCE NIC based on the DCMI detection result. The 1825 version can be queried through `hinicadm5 version -i hinic0`. If DCMI is not supported or no available IPv4 NIC can be selected, generation fails.
  - The JSON file is an object, and each member describes the NIC affinity corresponding to one NPU.

| Field | Meaning | Constraint |
| --- | --- | --- |
| key | `npu:<user_device_id>` | `user_device_id` is the user-visible device ID (return value of `aclrtGetDevice`, affected by `ASCEND_RT_VISIBLE_DEVICES`), which must be a decimal non-negative integer. For duplicate keys, the value of the last occurrence takes effect. |
| value | An array of length 2 `[preferred, avail]` | `preferred` is the preferred NIC, and only one can be configured. The NIC name is the ibverbs device name (for example, `hrn5_0`; the ib_dev name corresponding to the NPU can be viewed through `hiroce5 gids`). It cannot be empty and must not exceed 63 characters. `avail` is the alternative NIC, a reserved field that is not currently supported; fill in an empty array `[]`. |

Example:

```json
{
    "comm_resource_config.nic_topo_path": "/path/to/nic_topo.json",
    "comm_resource_config.protocol_desc": ["roce:host"]
}
```

Example of the `nic_topo.json` content:

```json
{
    "npu:0": [["hrn5_0"], []],
    "npu:1": [["hrn5_1"], []]
}
```

**Data Transmission Batch (`transfer_config.*`)**

<a id="grc_transfer_batch"></a>

- **max_transfer_count_per_batch**: The maximum number of buffers contained in a single internal transmission batch. When this value is exceeded, HIXL automatically splits the batch while preserving the original order. The default value is **1920**, and the host RoCE default value is **1022**, corresponding to the client SQ/SCQ default depth of 1024. The HIXL global validation range is [1, 32766], and the HCCS/FabricMem range is [1, 1920]. FabricMem performs the [1, 1920] validation in both modes: when `fabric_memory.enable_aicpu_unfold=true`, this value controls the logical batch and Notify boundary of AI CPU unfolding; when `false`, the host submits `aclrtMemcpyAsync` continuously one by one, without batching by this value or synchronizing at this value boundary. RoCE/URMA queue depth: the client SQ/SCQ depth is calculated as `max(64, nextPowerOfTwo(configured value + 2))`; the server SQ/SCQ depth is fixed at 64; RQ/RCQ is not issued by HIXL but set by Hcomm according to the protocol and platform default policy; the protocol and hardware capability validation of the queue depth is the responsibility of Hcomm. This configuration is supported in CANN 9.2.0 and later.

Example:

```sh
{
    "transfer_config.max_transfer_count_per_batch": 1920 //Optional. Maximum number of buffers contained in a single internal transmission batch. Default: 1920. Host RoCE default: 1022.
}
```

<a id="grc_max_inflight_desc"></a>

- **max_inflight_desc**: Upper limit of the total number of descriptors allowed to be in flight simultaneously when a transmission task is dispatched. For the same device, the first configuration that takes effect prevails. Disabled by default and enabled after configuration. The value must be an integer multiple of 128 within [128, 42000000]. If the value is not an integer multiple of 128, it is not rounded up and is handled as a parameter error. `-1` indicates that the feature is disabled. Every 128 descriptors occupy one slot (about 3.2 KB). Each in-flight transmission occupies at least one slot, which is returned after the transmission is complete. For example, a value of 819200 (about 20 MB) supports about 6400 single-batch in-flight transmissions. After the feature is enabled, `RESOURCE_EXHAUSTED` is returned when the number of in-flight descriptors reaches the upper limit. The link remains connected, and the transmission can be retried after the in-flight transmissions are complete. After the feature is enabled, the memory source occupied by the cache pool varies by product:

<!-- npu="910b" id89 -->
- Atlas A2 products: occupy device memory
<!-- end id89 -->
<!-- npu="A3" id90 -->
- Atlas A3 products: occupy device memory
<!-- end id90 -->
<!-- npu="950" id91 -->
- Ascend 950PR & 950DT products: occupy device memory when connected via PCIe, and host memory in other cases.
<!-- end id91 -->

Other models occupy host memory.

Example:

```text
{
    "transfer_config.max_inflight_desc": 819200 //Optional. The maximum total number of in-flight descriptors allowed simultaneously on the same device. The value is an integer multiple of 128 within [128, 42000000]; -1 means disabled. Disabled by default.
}
```

**Fabric Mem (`fabric_memory.*`)**

<a id="grc_fabric_memory"></a>

- **max_capacity**: Size of the virtual memory pool. Value range: an integer between (0, 1024], default value **32**, unit TB. The actual available range is determined by the underlying layer. On the A3 platform, when `start_address` is not explicitly configured, the default limit is within the safe window [40 TB, 80 TB) (upper limit 40 TB; exceeding it requires explicitly configuring `start_address` and confirming that the driver supports VA >= 80 TB). If degraded to 2 TB segmented reservation, the upper limit of memory that can be continuously registered/allocated in a single block is 2 TB.
- **start_address**: Start address of the virtual memory pool. Value Range: an integer between [0, 1024], default value 40, unit TB.
- **task_stream_num**: Number of streams used by a single task. Value range: [1, 8], default value 1. When **enable_aicpu_unfold** is **true**, only **1** is supported.
- **enable_aicpu_unfold**: Whether to unfold by the AI CPU. Boolean type, default **true**.

Example:

```sh
{
    "fabric_memory.max_capacity": "128", //Size of the virtual memory pool. Value range: an integer between (0, 1024], default value: 32, unit TB. The actual available range is determined by the underlying layer.
    "fabric_memory.start_address": "40", //Start address of the virtual memory pool. Value range: an integer between [0, 1024], default value: 40, unit TB.
    "fabric_memory.task_stream_num": "1", //Number of streams used by a single task. Value range: [1, 8], default value: 1. When enable_aicpu_unfold is true, only 1 is supported.
    "fabric_memory.enable_aicpu_unfold": true //Whether to unfold by the AI CPU. Boolean type, default true.
}
```

**Asynchronous Link Establishment/Disconnection Connection Pool (`connect_pool.*`)**

<a id="grc_connect_pool"></a>

- **thread_num**: Connection pool thread count. Value Range: an integer between [1, 64], default value 2.
- **task_queue_capacity**: Connection pool task queue capacity. Value Range: an integer between [1, 65535], default value 128.

Example:

```sh
{
    "connect_pool.thread_num": "2", //Connection pool thread count. Value Range: an integer between [1, 64], default value: 2.
    "connect_pool.task_queue_capacity": "256" //Connection pool task queue capacity. Value Range: an integer between [1, 65535], default value: 128.
}
```

**Control-Plane TLS (`tls_config.*`)**

<a id="grc_tls_config"></a>

Multiple HIXL instances in the same process must use a consistent control-plane TLS configuration (including the TLS switch); otherwise, initialization returns a parameter error. To change the configuration, all related objects in the process must be destroyed first, and then initialization must be performed again.

- **cert_file**: Control-plane TCP TLS certificate file path. String type, required when TLS is enabled. It must be configured in pairs with **key_pem**; if not paired, **Initialize** returns a parameter error and does not degrade to plaintext. When no `tls_config.*` field is configured, TLS is disabled.
- **key_pem**: Control-plane TCP TLS private key PEM content. String type, required when TLS is enabled. It must be configured in pairs with **cert_file**; if not paired, **Initialize** returns a parameter error and does not degrade to plaintext. A single PEM content has a maximum size of 64 KB; if exceeded, **Initialize** returns a parameter error.
- **ca_file**: CA file path used to verify the peer certificate. String type, required when TLS is enabled.
- **ciphers**: OpenSSL cipher suite. String type, optional, and takes effect only for TLS 1.2. For example, `ECDHE-RSA-AES256-GCM-SHA384`. If the value is invalid, **Initialize** returns a parameter error.

Example:

```jsonc
{
    "tls_config.cert_file": "/path/to/cert.pem", //Required when TLS is enabled. Certificate file path. Must be configured in pairs with key_pem.
    "tls_config.key_pem": "<PEM private key content>", //Required when TLS is enabled. PEM private key content. Must be configured in pairs with cert_file.
    "tls_config.ca_file": "/path/to/ca.pem" //Required when TLS is enabled. CA file path used to verify the peer certificate.
}
```

**Link pool (`channel_pool.*`)**

<a id="grc_channel_pool"></a>

- **max_channel**: Maximum number of links. Value range: integer between (0, 512]. Default value is 512 in communicator mode. In HIXL_CS mode, the number of links is unlimited when not configured.
- **high_waterline**: High watermark threshold for link reclamation. Value range: decimal between (0, 1). Needs to be used with channel_pool.low_waterline. Communicator mode only.
- **low_waterline**: Low watermark threshold for link reclamation, that is, the proportion of links retained after reclamation. Value range: decimal between (0, 1). Must be less than the high watermark and configured together with it. Communicator mode only.

In HIXL_CS mode, only max_channel needs to be configured, and the high/low watermark configuration does not take effect. In this case, the local end acting as client retains at most max_channel links. When the total of established links and in-progress link establishments reaches max_channel, the idle link that has been unused for the longest time is destroyed before establishing a new link (links being transmitted are not destroyed). If all links in the pool are being transmitted, or in-progress link establishments have occupied all slots, this link establishment returns RESOURCE_EXHAUSTED. An explicit Connect re-establishes the destroyed links.

When the link pool works in communicator mode and the number of links reaches the high watermark threshold, (current number of links - number of links corresponding to the low watermark threshold) links are selected for destruction (links being transmitted are not destroyed). The related parameters are calculated as follows:

```sh
Number of links corresponding to the high watermark = max(1, floor(channel_pool.max_channel × channel_pool.high_waterline))
Number of links corresponding to the low watermark = max(1, floor(channel_pool.max_channel × channel_pool.low_waterline))
```

In the following configuration example, the number of links corresponding to the high watermark is 3, and the number of links corresponding to the low watermark is 1. Before each link establishment, check whether the current number of links has reached 3. If so, select (current number of links - 1) links for destruction (links being transmitted are not destroyed).

Example of communicator mode:

```sh
{
    "channel_pool.max_channel": "10", //Maximum number of links. Value range: integer between (0, 512]. Default value: 512.
    "channel_pool.high_waterline": "0.3", //High watermark threshold for link reclamation. Value range: decimal between (0, 1). Needs to be used with channel_pool.low_waterline.
    "channel_pool.low_waterline": "0.1" //Low watermark threshold for link reclamation, that is, the proportion of links retained after reclamation. Value range: decimal between (0, 1). Must be less than the high watermark and configured together with it.
}
```

Example of HIXL_CS mode, where the local end maintains links with at most 100 remote engines:

```cpp
options[hixl::OPTION_GLOBAL_RESOURCE_CONFIG] = R"({"channel_pool.max_channel": "100"})";
```

- Link pool constraints:
  - When the link pool mechanism is enabled, all HIXL Engines in the cluster must configure this option.
  - When calling the **TransferSync** or **TransferAsync** API, if no available link exists, the link pool automatically performs link establishment.
  - The link pool mechanism introduces additional transmission and link establishment overhead, which may cause performance degradation.
  - High/low watermark reclamation is supported only in communicator mode. In other modes such as HIXL_CS, only max_channel is supported.
  - In HIXL_CS mode, the link pool only constrains links established by the local end acting as client, and does not constrain links accepted by the local end acting as server.

**Local communication resource file (used with [LocalCommRes](#option_local_comm_res))**

<a id="grc_local_comm_res_path"></a>

- **local_comm_res_path**: Path of the local communication resource JSON file. The file content format is the same as `LocalCommRes`. Both absolute and relative paths are supported. Relative paths are resolved based on the current working directory of the process. The target file must be a regular file with a size within [1 byte, 1 MiB]. When configured together with `LocalCommRes` and `LocalCommRes` is not empty, `LocalCommRes` takes precedence.

<a id="grc_topo_file_path"></a>

- **topo_file_path**: Path of the hardware topology JSON file used when automatically generating LocalCommRes. When not configured or set to an empty string, HIXL searches for the topology file in the default topology directory by mainboard_id. When a non-empty path is configured, this file is used. The target file must be a regular file with a size within [1 byte, 1 MiB]. If the file does not exist, has an invalid type, exceeds the size limit, or fails to parse, Initialize fails. When a non-empty endpoint_list has been provided through `LocalCommRes` or `local_comm_res_path` (when local_comm_res information is manually configured), this field is not read and the path is not validated.

Example:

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

**LocalCommRes (OPTION_LOCAL_COMM_RES)**

- Option key: `"LocalCommRes"`.
- Value: JSON string, local communication resource information.
- Default value: not configured.
- Purpose: Provides HIXL with locally available communication resources. It works with `local_comm_res_path`, `topo_file_path`, and `comm_resource_config.protocol_desc` of `GlobalResourceConfig` to determine the local communication resources actually used. See the following table for the fields.

The provision methods and priorities of local communication resources are as follows:

| Provision Method | Configuration Location | Description |
| --- | --- | --- |
| Inline JSON | `options["LocalCommRes"]` (this option) | Directly passes the local communication resource JSON. |
| JSON file | `local_comm_res_path` of `GlobalResourceConfig` | Specifies the file path. HIXL reads the file content, whose format is the same as this option. When configured together with this option and this option is not empty, this option takes precedence. |
| Automatic generation | Neither of the above is configured | Automatically generated by HIXL. See [version](#lcr_version) for applicable products and limitations. |

<a id="communication-resource-configuration-field-description"></a>

**Table LocalCommRes Field List**

| Field | Data Type | Required/Optional | Description |
| --- | --- | --- | --- |
| version | string | Required | Version number, which determines the link establishment mode. See [version](#lcr_version). |
| net_instance_id | string | Required | Unique identifier of the current supernode. See [net_instance_id](#lcr_net_instance_id). |
| server_id | string | Optional | Local server identifier. See [server_id](#lcr_server_id). |
| endpoint_list | array | Required | List of communication devices that can be used. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].protocol | string | Required | Communication protocol. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].comm_id | string | Required | Communication identifier. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].placement | string | Required | Communication device location. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].plane | string | Optional | Communication device plane. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].dst_eid | string | Optional | Peer identifier. Generally, it is the ${eid} of the peer communication device; for mesh edges automatically generated by 16-card fullmesh, it is `npu:<topo id>`. See [endpoint_list](#lcr_endpoint_list). |

**Detailed Description and Examples**

<a id="lcr_version"></a>

- **version**: Version number, which determines the connection establishment mode. The following configuration modes are supported:
  <!-- npu="A3,910b" id62 -->
  - `"1.0"` or `"1.2"` (ranktable format): Establish a connection using the communicator mode of collective communication. It is recommended that the number of links established per card does not exceed 512. Only the Device information used by the current llm datadist in the ranktable needs to be configured, and the `server_count` and `rank_id` fields do not need to be configured.
  <!-- end id62 -->
  - `"1.3"` (recommended): Establish a link using the HixlCS capability. The number of links is unlimited by default, and `channel_pool.max_channel` can be used to limit the number of actively established links when the local end acts as the client. Only the `version` field needs to be configured, and the other fields are automatically generated. The HDK version must be greater than or equal to 25.5.0 and the toolkit package version must be greater than or equal to 9.1.0.

Applicable products and limits for automatic generation:

<!-- npu="A3,910b" id52 -->
- Atlas A2 products and Atlas A3 products: When not configured or set to empty, the value is automatically generated by HIXL, and a connection is established using the communicator mode of collective communication. Because the Device-side Stream resources are limited and link establishment occupies memory, it is recommended that the number of links established per card does not exceed 512.
<!-- end id52 -->
<!-- npu="950" id53 -->
- Ascend 950PR&950DT products: When not configured or set to empty, the value is automatically generated by HIXL. For notes on automatic generation, see "Notes on Ascend 950PR&950DT products" below.
<!-- end id53 -->

<a id="lcr_net_instance_id"></a>

- **net_instance_id**: Unique identifier of the current supernode. It only needs to be unique within each supernode.

<a id="lcr_server_id"></a>

- **server_id**: Local server identifier, used to determine whether the transmission task is cross-machine. This field is used to determine whether the H2H transmission goes out of the frame, and is only used in the scenario where protocol_desc is ub_ctp:host. You can configure server_id by yourself. If this option is not configured, server_id is automatically generated when protocol_desc contains the `ub_ctp:host` option.

<a id="lcr_endpoint_list"></a>

- **endpoint_list**: List of communication devices that can be used. Its element fields are as follows.
  - `protocol`: Communication protocol. Supports `"roce"`, `"ub_ctp"`, `"uboe"`, and `"ub_rtp"`.
  - `comm_id`: Communication identifier. When protocol is ub_ctp/ub_rtp, fill in ${eid}; when protocol is roce, fill in the ipv4/ipv6 NIC address; when protocol is uboe, fill in the device uboe NIC IP address.
  - `placement`: Communication device location. Supports `"host"` and `"device"`.
  - `plane`: Communication device plane (optional). When protocol is ub_ctp, fill in this field if the device distinguishes planes. Each plane must be unique (for example, `"plane-a"`/`"plane-b"`).
  - `dst_eid`: Peer identifier (optional). When protocol is ub_ctp and a fullmesh direct connection exists, the peer ${eid} is usually filled in. When mesh edges are auto-generated for a 16-card fullmesh, do not write the peer EID; instead write `npu:<topo id>`. The topo id is the peer node number in this topology, ranging from 0 to 15. Only canonical decimal is accepted, and leading zeros are not allowed (except for 0 itself). The engine matches it against the local topo id. Manually entering an invalid value returns `PARAM_INVALID`.
  - Cooperation with `protocol_desc`: The `comm_resource_config.protocol_desc` of `GlobalResourceConfig` filters this list by protocol and placement range (both inline configuration and automatically generated ones are filtered).

<!-- npu="950" id54 -->
**Notes on Ascend 950PR&950DT products**

1. For automatic generation of LocalCommRes, the LCNE version must not be lower than `LCNE: UBM_2.0.0.B011` (you can run `dis startup` on the 1213 frontend to view the LCNE version information), and the HDK version must not be lower than `25.1.RC1.B108` (you can run `npu-smi info` to view the HDK version information).
2. Currently, automatic generation of `net_instance_id` and `endpoint_list` is only supported in the UB scenario. If you need to configure LocalCommRes by yourself, you can use a tool to help generate the information of the specified NPU. See [scripts/tools/hixl_tool/readme.md](../../../../scripts/tools/hixl_tool/readme.md).
3. In the UB scenario, if `endpoint_list` only configures UB endpoints with placement set to device, only the registration and transmission of Device addresses are supported; if only UB endpoints with placement set to host are configured, only the registration and transmission of Host addresses are supported. To use both Device and Host addresses simultaneously, configure the UB endpoints with the corresponding placement at the same time.
<!-- end id54 -->

**Configuration example**

UB — minimum configuration (only the `version` field is configured, and the other fields are automatically generated):

```json
{
    "version": "1.3"
}
```

UB — complete configuration:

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

ROCE:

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

UBOE:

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

UB_RTP:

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

> **Note:** The specific values in the preceding configuration examples are only format reference examples. In actual use, you must query the real communication resource configuration information from the current environment and replace them. Directly copying the example values will cause communication failure.

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success
- **PARAM\_INVALID**: Parameter error
- Other: Failure

**Exception handling**

None

**Constraints**

1. This API needs to be used with Finalize. After successful initialization, Finalize must be called first before any exit to ensure resource release. Otherwise, the resource release order may not meet expectations and cause problems.
2. **aclrtSetDevice** must be called first before initialization.
3. Calling **Initialize** repeatedly after successful initialization is an idempotent operation. It directly returns **SUCCESS**, does not create the engine again or listen on the port again, and parameter changes do not take effect. To reinitialize with new parameters, call **Finalize** first.

## Finalize

**Function description**

HIXL resource cleanup function.

**Prototype**

```cpp
void Finalize()
```

**Parameter description**

None

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

None

**Exception handling**

None

**Constraints**

- It needs to be used in pairs with **Initialize**.
- Before calling **Finalize**, it is recommended to tear down links and deregister the registered memory.
- The server must wait until all clients complete disconnection before this API is called. If the server exits early, errors occur during client disconnection and data transmission.
- When a client needs to operate on the server-side address for remote read/write, the server must wait until the client completes the remote read/write before calling this API; otherwise, a failure occurs.
- This API cannot be called concurrently with other APIs.

## RegisterMem

**Function description**

Registers a memory address. It is used for TransferSync to specify the local memory address and remote memory address. The address specified by TransferSync can be a subset of the registered address, where the local memory address needs to be registered in the current HIXL, and the remote memory address needs to be registered in the remote HIXL. Repeatedly calling RegisterMem for the same memory region (same addr and same len) returns SUCCESS and returns the same mem_handle as the first registration, without creating new underlying resources.

**Prototype**

```cpp
Status RegisterMem(const MemDesc &mem, MemType type, MemHandle &mem_handle)
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| mem | Input | Description of the memory to be registered. The type is MemDesc. |
| type | Input | Type of the memory to be registered. The type is MemType. |
| mem_handle | Output | Memory handle returned on successful registration, which can be used for memory deregistration. The type is MemHandle. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- Other: Failure.

**Exception handling**

None

**Constraints**

- All local memory must be registered before calling **Connect** to establish a connection with the peer.
- It is recommended that the number of registered memory regions in a single HIXL instance not exceed 4K. Registering too many regions may cause device OOM risks. In addition, the more regions are registered, the longer connection establishment takes, and too many regions may cause connection establishment timeout. You need to manage the number and size of registered memory regions by yourself based on the business scenario.
<!-- npu="A3,910b" id8 -->
- A maximum of 50 GB of device memory can be registered. When the HDK version is lower than 25.5, a maximum of 20 GB of host memory can be registered; when the HDK version is greater than or equal to 25.5, a maximum of 1 TB of host memory can be registered. The more memory is registered, the more OS memory is occupied. The models supported by this constraint are as follows:
  <!-- npu="910b" id9 -->
  - Atlas A2 products
  <!-- end id9 -->
  <!-- npu="A3" id10 -->
  - Atlas A3 products
  <!-- end id10 -->
<!-- end id8 -->
  <!-- npu="A3,910b" id11 -->
- To register Host memory, use "aclrtMallocHost" to apply for it. The memory address applied for by this API is automatically aligned. The models supported by this constraint are as follows:
  <!-- npu="910b" id12 -->
  - Atlas A2 products
  <!-- end id12 -->
  <!-- npu="A3" id13 -->
  - Atlas A3 products
  <!-- end id13 -->
<!-- end id11 -->
<!-- npu="A3" id35 -->
- Host memory in the FabricMem scenario has the following constraints: HDK 25.5 does not support `aclrtMemRetainAllocationHandle`, and you must use `AdxlEngine::MallocMem` of ADXL to apply for it and `AdxlEngine::FreeMem` to release it. HDK 26.0 and later versions can directly use ACL APIs for management. The models supported by this constraint are as follows:
  <!-- npu="A3" id36 -->
  - Atlas A3 products
  <!-- end id36 -->
<!-- end id35 -->
- To register Device memory, use "aclrtMalloc" to apply for it. If data is transmitted through HCCS, the memory allocation rule must be configured as ACL\_MEM\_MALLOC\_HUGE\_ONLY.
- This API needs to run on the same thread as Initialize. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where Initialize resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
<!-- npu="950" id14 -->
- In the Ascend 950PR&950DT products scenario, when using a host RoCE NIC, registering memory applied for by "aclrtMallocHost" is currently not supported. You can use malloc or other methods instead.
<!-- end id14 -->

## DeregisterMem

**Function description**

Deregisters memory. Repeatedly calling DeregisterMem for the same mem_handle releases resources correctly on the first call, and subsequent calls return SUCCESS without performing actual operations. When a handle (non-null) that was not obtained through RegisterMem is passed in, SUCCESS is returned without performing actual operations; when nullptr is passed in, PARAM_INVALID is returned.

**Prototype**

```cpp
Status DeregisterMem(MemHandle mem_handle)
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| mem_handle | Input | Memory handle returned by calling the **RegisterMem** API to register memory. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- Other: Failure.

**Exception handling**

None

**Constraints**

- Before calling this API, call **Disconnect** first to tear down all links, ensuring that all memory is no longer in use.
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.

## Connect

**Function description**

Establishes a link with the remote HIXL.

**Prototype**

```cpp
Status Connect(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| timeout_in_millis | Input | Timeout duration for connection establishment, in ms. Default value: 1000. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- **TIMEOUT**: Connection establishment timed out.
- **ALREADY\_CONNECTED**: Duplicate connection establishment.
- Other: Failure.

**Exception handling**

None

**Constraints**

- This API needs to be called after the **Initialize** API completes initialization on both the client and the server.
  <!-- npu="A3,910b" id15 -->
- When **OPTION_LOCAL_COMM_RES** is set to empty and version is "1.0" or "1.2", a connection is established using the communicator mode of collective communication. The maximum number of communicators allowed is 512. Creating too many connections poses risks of memory OOM and KV Cache transmission performance degradation. This constraint applies to the following models:
  <!-- npu="910b" id16 -->
  - Atlas A2 products
  <!-- end id16 -->
  <!-- npu="A3" id17 -->
  - Atlas A3 products
  <!-- end id17 -->
  <!-- end id15 -->
- When **OPTION_LOCAL_COMM_RES** is configured with version "1.3" (recommended, requiring an HDK version greater than or equal to 25.5.0 and a toolkit package version greater than or equal to 9.1.0), the HixlCS capability is used to establish a link. The number of links is unlimited by default, and **channel_pool.max_channel** can be used to restrict the number of actively established links when the local end acts as the client.
- It is recommended to configure the timeout duration to 200 ms or above.
- Before calling this API, all local and remote memory needs to be registered in advance. Otherwise, memory registered after connection establishment does not support remote access.
  <!-- npu="A3,910b" id18 -->
- In container scenarios, the "/etc/hccn.conf" file needs to be mapped inside the container, or hccn_tool needs to exist in the default path "/usr/local/Ascend/driver/tools". If neither condition is met, the user needs to configure the path where hccn_tool resides into PATH. The configuration example is as follows, where hccn_tool_install_path indicates the path where hccn_tool resides. This constraint applies to the following models:
  <!-- npu="910b" id19 -->
  - Atlas A2 products
  <!-- end id19 -->
  <!-- npu="A3" id20 -->
  - Atlas A3 products
  <!-- end id20 -->

  ```sh
  export PATH=$PATH:{hccn_tool_install_path}
  ```
  <!-- end id18 -->

<!-- npu="A3,910b" id38 -->
- For the device RoCE scenario, the device RoCE address configuration within the same communication cluster needs to be consistent. Mixing IPv6-only nodes with IPv4/IPv6 dual-stack nodes is not supported. This constraint applies to the following models:
  <!-- npu="910b" id39 -->
  - Atlas A2 products
  <!-- end id39 -->
  <!-- npu="A3" id40 -->
  - Atlas A3 products
  <!-- end id40 -->
<!-- end id38 -->

<!-- npu="A3,910b" id41 -->
- For the device RoCE scenario, HIXL follows the following principles when obtaining the RoCE device IP address:
  - **IPv4 priority**: When both IPv4 and IPv6 addresses exist, the IPv4 address is used with priority.
  - **IPv6 fallback**: When the device has no IPv4 address but has an IPv6 address, the IPv6 address is used automatically.
  - **No additional configuration required**: The user does not need to add configuration items or explicitly specify the address family. HIXL automatically obtains the device IP address from hccn.conf or hccn_tool.
  This constraint applies to the following models:
  <!-- npu="910b" id42 -->
  - Atlas A2 products
  <!-- end id42 -->
  <!-- npu="A3" id43 -->
  - Atlas A3 products
  <!-- end id43 -->
<!-- end id41 -->

- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where Initialize resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.

## Disconnect

**Function description**

Tears down the link with the remote HIXL.

**Prototype**

```cpp
Status Disconnect(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| timeout_in_millis | Input | Timeout duration for disconnection, in ms. Default value: 1000. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- **NOT\_CONNECTED**: No connection has been created with the peer.
- Other: Failure.

**Constraints**

- Before calling this API, call the **Initialize** API first to complete initialization.
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.

## ConnectAsync

**Function description**

Performs asynchronous connection establishment with the remote HIXL.

**Prototype**

```cpp
Status ConnectAsync(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| timeout_in_millis | Input | Timeout duration for connection establishment, in ms. Default value: 1000. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success
- **PARAM\_INVALID**: Parameter error (timeout_in_millis <= 0)
- **RESOURCE\_EXHAUSTED**: Task queue is full
- Other: Failure

**Exception handling**

None

**Constraints**

- Inherits all constraints of the **Connect** API.
- The thread pool thread count and task queue length are set through the **Initialize** API of HIXL.
<br>- "GlobalResourceConfig": "{"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"}"
- The **ConnectAsync**/**DisconnectAsync** APIs are not mixed with the **Connect**/**Disconnect** APIs.
- When multiple tasks are delivered for the same **remote_engine**, they are executed in the order of delivery; tasks for different **remote_engine** values are allowed to execute concurrently. The obtained task status is the status of the most recently delivered task.

## DisconnectAsync

**Function description**

Performs asynchronous disconnection with the remote HIXL.

**Prototype**

```cpp
Status DisconnectAsync(const AscendString &remote_engine, int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| timeout_in_millis | Input | Timeout duration for disconnection, in ms. Default value: 1000. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success
- **PARAM\_INVALID**: Parameter error (timeout_in_millis <= 0)
- **RESOURCE\_EXHAUSTED**: Task queue is full
- Other: Failure

**Constraints**

- Inherits all constraints of the **Disconnect** API.
- The thread pool thread count and task queue length are set through the **Initialize** API of HIXL.
<br>- "GlobalResourceConfig": "{"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"}"
- The **ConnectAsync**/**DisconnectAsync** APIs are not mixed with the **Connect**/**Disconnect** APIs.
- When multiple tasks are delivered for the same **remote_engine**, they are executed in the order of delivery; tasks for different **remote_engine** values are allowed to execute concurrently. The obtained task status is the status of the most recently delivered task.

## GetAsyncConnectStatus (Querying the Status of a Specified Connection)

**Function description**

Obtains the status of a specified asynchronous connection.

**Prototype**

```cpp
Status GetAsyncConnectStatus(const AscendString &remote_engine, AsyncConnectStatus &status)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| status | Output | Asynchronous connection status. The enumeration values are as follows.<br><br>-  **NOT_CONNECT**: Not connected<br>-  **CONNECT_PENDING**: Connection establishment pending<br>-  **CONNECTING**: Connection establishment in progress<br>-  **CONNECTED**: Connection establishment succeeded<br>-  **CONNECT_FAILED**: Connection establishment failed<br>-  **DISCONNECT_PENDING**: Disconnection pending<br>-  **DISCONNECTING**: Disconnection in progress |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success
- Other: Failure

**Constraints**

- Before calling this API, call the **Initialize** API first to complete initialization.
- The API return value only indicates whether the API call is successful. The asynchronous connection establishment/disconnection task status is indicated by an output parameter.

## GetAsyncConnectStatus (Querying All Link Status)

**Function description**

Obtains all asynchronous connection statuses.

**Prototype**

```cpp
Status GetAsyncConnectStatus(std::map<AscendString, AsyncConnectStatus> &statuses)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| statuses | Output | Asynchronous connection status. The enumerated values are as follows.<br><br>-  **NOT_CONNECT**: Not connected.<br>-  **CONNECT_PENDING**: Connection establishment pending.<br>-  **CONNECTING**: Connection establishment in progress.<br>-  **CONNECTED**: Connection established successfully.<br>-  **CONNECT_FAILED**: Connection establishment failed.<br>-  **DISCONNECT_PENDING**: Disconnection pending.<br>-  **DISCONNECTING**: Disconnection in progress. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- Other: Failure.

**Constraints**

- Before calling this API, call the **Initialize** API first to complete initialization.
- The API returns only indicate whether the API call is successful. The asynchronous link establishment/disconnection task status is indicated by an output parameter.

## TransferSync

**Function description**

Performs memory transfer with the remote HIXL.

**Prototype**

```cpp
Status TransferSync(const AscendString &remote_engine,
                    TransferOp operation,
                    const std::vector<TransferOpDesc> &op_descs,
                    int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| operation | Input | Reads remote memory to local memory or writes local memory to remote memory. |
| op_descs | Input | Local and remote addresses for batch operations. |
| timeout_in_millis | Input | Timeout duration of the transmission, in ms. Default value: 1000. |

**Examples**

See [Sample Running](../../../../examples/cpp/README.md).

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- **NOT\_CONNECTED**: No connection has been created with the peer.
- **TIMEOUT**: Transmission timeout.
- **RESOURCE_EXHAUSTED**: Resource exhausted.
- Other: Failure.

**Constraints**

  <!-- npu="A3,910b" id21 -->
- Before calling this API, call the **Connect** API first to establish a connection with the peer, or enable the link pool mechanism during HIXL initialization (enabled by configuring the **OPTION_GLOBAL_RESOURCE_CONFIG** parameter in options). The models that support this constraint are as follows:
  <!-- npu="910b" id22 -->
  - Atlas A2 products
  <!-- end id22 -->
  <!-- npu="A3" id23 -->
  - Atlas A3 products
  <!-- end id23 -->
  <!-- end id21 -->
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
  <!-- npu="A3,910b" id24 -->
- The relay memory pool is enabled by default. When the relay memory pool is enabled, if either the local memory or the remote memory in **op\_desc** is not registered, the relay transmission mode is determined to be used, and the unregistered memory is determined to be host memory. You must ensure that the address is valid. The models that support this constraint are as follows:
  <!-- npu="910b" id25 -->
  - Atlas A2 products
  <!-- end id25 -->
  <!-- npu="A3" id26 -->
  - Atlas A3 products
  <!-- end id26 -->
  <!-- end id24 -->
  <!-- npu="A3,910b" id27 -->
- In relay transmission mode, the transmission types of all **op\_desc** must be the same. For example, all **op\_desc** write from local host memory to remote host memory. The models that support this constraint are as follows:
  <!-- npu="910b" id28 -->
  - Atlas A2 products
  <!-- end id28 -->
  <!-- npu="A3" id29 -->
  - Atlas A3 products
  <!-- end id29 -->
  <!-- end id27 -->
  <!-- npu="A3" id30 -->
- In Fabric Mem transmission mode, the transmission types of all **op_descs** must be the same. The system determines the transmission direction based on the memory type of the first **op_desc**. The models that support this constraint are as follows:
  - Atlas A3 products
  <!-- end id30 -->
  <!-- npu="A3,910b" id81 -->
- When Fabric Mem mode is not enabled, the transmission direction supported by direct protocol transmission through the HCCS protocol depends on the chip model: Atlas A2 products support only the D2rD and rD2D directions; Atlas A3 products support the D2rD, rD2D, H2rD, and rD2H directions. The D2rH, rH2D, H2rH, and rH2H directions do not support HCCS direct transmission. To use HCCS for D2rH and rH2D transmission, Atlas A3 products can enable Fabric Mem mode (see [EnableUseFabricMem](#option_enable_use_fabric_mem)). For measured bandwidth of each protocol in different directions, see [Communication Performance Data](../../../../benchmarks/performance.md). The models that support this constraint are as follows:
  <!-- npu="910b" id82 -->
  - Atlas A2 products
  <!-- end id82 -->
  <!-- npu="A3" id83 -->
  - Atlas A3 products
  <!-- end id83 -->
<!-- end id81 -->

## TransferAsync

**Function description**

Performs batch asynchronous memory transfer with the remote HIXL.

**Prototype**

```cpp
  Status TransferAsync(const AscendString &remote_engine,
                       TransferOp operation,
                       const std::vector<TransferOpDesc> &op_descs,
                       const TransferArgs &optional_args,
                       TransferReq &req)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| operation | Input | Reads remote memory to the local end or writes local memory to the remote end. |
| op_descs | Input | Local and remote addresses for batch operations. |
| optional_args | Input | Optional parameter. **user_data** is registered with the request and returned as-is in **TransferResult.user_data** of the batch **GetTransferStatus**. |
| req | Output | Request handle used to query the request status of the transmission. |

**Examples**

```cpp
  // Initialize the client and server engines and complete the connection.
  client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
```

**Return value**

- **SUCCESS**: Success.
- **NOT\_CONNECTED**: No connection has been created with the peer.
- **RESOURCE_EXHAUSTED**: Resources exhausted.
- Other: Failure.

**Constraints**

- Before calling this API, the following constraints apply:
  - Need to call the **Connect** API first to complete connection establishment with the peer.
  <!-- npu="A3,910b" id31 -->
  - Or the link pool mechanism is enabled during HIXL initialization (enabled by configuring the **OPTION_GLOBAL_RESOURCE_CONFIG** parameter in options). The models supported by this constraint are as follows:
    <!-- npu="910b" id32 -->
    - Atlas A2 products
    <!-- end id32 -->
    <!-- npu="A3" id33 -->
    - Atlas A3 products
    <!-- end id33 -->
  <!-- end id31 -->
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
- Currently, asynchronous transmission supports only direct transmission, not relay transmission, and direct transmission is used by default.
  <!-- npu="A3" id34 -->
- In Fabric Mem transmission mode, all **op_descs** must have the same transmission type, and the system determines the transmission direction based on the memory type of the first **op_desc**. The models supported by this constraint are as follows:
  - Atlas A3 products
  <!-- end id34 -->
  <!-- npu="A3,910b" id84 -->
- When Fabric Mem mode is not enabled, the transmission direction supported by direct protocol transmission over the HCCS protocol depends on the chip model: Atlas A2 products support only the D2rD and rD2D directions; Atlas A3 products support the D2rD, rD2D, H2rD, and rD2H directions. The D2rH, rH2D, H2rH, and rH2H directions do not support HCCS direct transmission. To use HCCS for D2rH and rH2D transmission, Atlas A3 products can enable Fabric Mem mode (see [EnableUseFabricMem](#option_enable_use_fabric_mem)). For measured bandwidth of each protocol in different directions, see [Communication Performance Data](../../../../benchmarks/performance.md). The models supported by this constraint are as follows:
  <!-- npu="910b" id85 -->
  - Atlas A2 products
  <!-- end id85 -->
  <!-- npu="A3" id86 -->
  - Atlas A3 products
  <!-- end id86 -->
<!-- end id84 -->

## GetTransferStatus (Query a Specified Transfer Request)

**Function description**

Obtains the status of asynchronous memory transfer.

**Prototype**

```cpp
  Status GetTransferStatus(const TransferReq &req, TransferStatus &status)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| req | Input | Request handle generated by calling **TransferAsync**. |
| status | Output | Transmission status. The enumeration values are as follows.<br><br>-  WAITING<br>-  COMPLETED<br>-  TIMEOUT (not supported yet)<br>-  FAILED |

**Examples**

```cpp
  // Initialize the client and server engines and complete the connection.
  Status transfer_status = client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
  // req is the output value of TransferAsync(). Use this request handle to query the transmission status.
  Status query_status = client_engine.GetTransferStatus(req, status);
  // Check the transmission status to determine whether the transmission is complete.
  ...
```

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error.
- **NOT\_CONNECTED**: No connection has been created with the peer.
- Other: Failure.

**Constraints**

- Before calling this API, call the **Connect** API first to complete connection establishment with the peer.
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where Initialize resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
- After calling the **TransferAsync** API to perform asynchronous transmission, use this API to query the corresponding request status. If the queried status is **COMPLETED** or **FAILED**, related resources are released. In this scenario, querying again is not supported.
- During asynchronous transmission, the user determines whether a timeout has occurred. If the user determines that the task has timed out, call the **Disconnect** API to destroy the link and clean up related resources.

## GetTransferStatus (Querying All Transmission Requests)

**Function description**

Obtains the status of all asynchronous memory transfers.

**Prototype**

```cpp
  Status GetTransferStatus(const GetTransferStatusArgs &args, std::vector<TransferResult> &results)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| args | Input | Parameters for obtaining the status of all asynchronous transmission requests. |
| results | Output | Status of all asynchronous transmission requests. |

**Examples**

```cpp
  // Initialize the client and server engines and complete the connection.
  Status transfer_status = client_engine.TransferAsync(remote_engine, operation, op_descs, optional_args, req);
  // req is the output value of TransferAsync(). Use this request handle to query the transmission status.
  GetTransferStatusArgs args = { .max_query_count = 4, .skip_waiting = true };
  std::vector<TransferResult> results;
  Status query_status = client_engine.GetTransferStatus(args, results);
  // Check the transmission status to determine whether the transmission is complete.
  ...
```

**Return value**

- **SUCCESS**: Success.
- **UNSUPPORTED**: When the options used for HIXL initialization do not configure **LocalCommRes** with version 1.3 and do not configure **GlobalResourceConfig** with **comm_resource_config.protocol_desc** containing **uboe:device** or **ub_rtp:device**, querying through this API is not supported.
- Other: Failure.

**Constraints**

- Before calling this API, call the **Connect** API first to complete connection establishment with the peer.
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
- After calling the **TransferAsync** API to perform asynchronous transmission, use this API to query the status of all requests. If the status of a request is **COMPLETED** or **FAILED**, the related resources are released. In this scenario, querying again no longer returns the status of that request.
- During asynchronous transmission, the user determines whether a timeout has occurred. If the user determines that the task has timed out, it is recommended to call the **Disconnect** API to destroy the link and clean up related resources.

## SendNotify

**Function description**

Sends Notify information to the remote engine.

**Prototype**

```cpp
  Status SendNotify(const AscendString &remote_engine,
                    const NotifyDesc &notify,
                    int32_t timeout_in_millis = 1000)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| remote_engine | Input | Unique identifier of the remote HIXL. |
| notify | Input | Notify content to be sent. The upper limit of both notify_msg and name in the content is 1024 bytes, measured by AscendString.GetLength() in stored bytes. The number of characters in a multi-byte encoding is not equal to this length. |
| timeout_in_millis | Input | Transmission timeout duration, in ms. Default value: 1000. |

**Examples**

```cpp
// client_engine has completed initialization and established a connection with remote_engine.
NotifyDesc notify;
notify.name = AscendString("cache_ready");
notify.notify_msg = AscendString("block_0");
Status ret = client_engine.SendNotify(remote_engine, notify, 1000);
if (ret != SUCCESS) {
  // Handle the transmission failure.
}
```

**Return value**

- **SUCCESS**: Success.
- **PARAM\_INVALID**: Parameter error (timeout_in_millis <= 0, or the length of notify.name/notify_msg exceeds 1024).
- Other: Failure.

**Constraints**

- Before calling this API, call the **Connect** API first to complete connection establishment with the peer.
- This API needs to run on the same thread as **Initialize**. If you need to switch threads to call this API, call "aclrtGetCurrentContext" on the thread where **Initialize** resides to obtain the context, and call "aclrtSetCurrentContext" on the new thread to set the context.
- A maximum of 4096 Notify messages can exist in each link. Ensure that the remote HIXL calls the **GetNotifies** API in a timely manner to consume Notify messages, preventing the upper limit from being reached and causing transmission failure.

## GetNotifies

**Function description**

Obtains all Notify information received by all servers in the current Hixl and clears the received information.

**Prototype**

```cpp
  Status GetNotifies(std::vector<NotifyDesc> &notifies)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| notifies | Output | Vector that stores the notify information. |

**Examples**

```cpp
std::vector<NotifyDesc> notifies;
Status ret = server_engine.GetNotifies(notifies);
if (ret != SUCCESS) {
  // Process the obtain failure.
}
```

**Return value**

- **SUCCESS**: Success.
- Other: Failure.

**Constraints**

None

## GetCapability

**Function description**

Queries the library capability features. The upper layer can call this API before Initialize to detect whether the current Hixl library supports specific capabilities (such as Auto Connect and Client/Server communication), avoiding hard-coded default values or incompatibility with older .so versions.

**Prototype**

```cpp
static Status GetCapability(FeatureType feature_type, int32_t &value)
```

**Parameter description**

| Parameter | Input/Output | Value Description |
| --- | --- | --- |
| feature_type | Input | Feature type. For the value, see FeatureType. |
| value | Output | Feature support status. **1** indicates supported (**FEATURE_SUPPORTED**), and **0** indicates not supported (**FEATURE_NOT_SUPPORTED**). |

**Examples**

```cpp
int32_t value = FEATURE_NOT_SUPPORTED;
Status ret = Hixl::GetCapability(AUTO_CONNECT, value);
if (ret != SUCCESS) {
  // Handle the query failure.
}
bool supports_auto_connect = (value == FEATURE_SUPPORTED);
```

**Return value**

- **SUCCESS**: Success. For an unknown or unsupported feature type, `value` is `FEATURE_NOT_SUPPORTED`.
- **PARAM_INVALID**: Invalid parameter (feature_type is a negative number).

**Constraints**

- This API can be called without calling **Initialize**.
- Static method that does not depend on a HIXL instance.
