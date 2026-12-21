# HIXL API

<!-- md-trans-meta sourceCommit=7efcbeaee803c5b8b681c106db8d884770d78c4f translatedAt=2026-12-18T03:43:42.609Z pushedAt=2026-12-18T08:43:28.405Z nl=2 -->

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
Description: For Atlas A2 products, only Atlas 800I A2 inference server and A200I A2 Box heterogeneous component are supported.
<!-- end id37 -->

## Hixl Constructor

**Function description**

Creates a Hixl object.

**Prototype**

```python
__init__()
```

**Parameter description**

None

**Examples**

```python
import hixl
engine = hixl.Hixl()
```

**Return value**

Returns a Hixl instance in normal cases.

**Constraints**

- If finalize is not called before the Hixl object is destroyed, the destructor automatically calls finalize to clean up resources. However, it is still recommended to call finalize explicitly to ensure that resources are released as expected.

## initialize

**Function description**

Initializes HIXL. This API must be called before calling other APIs.

**Prototype**

```python
initialize(local_engine: str, options: Dict[str, str] = {}) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| local_engine | str | HIXL identifier, which must be unique within the scope of all link setup participants. For IPv4, the format is host\_ip:host\_port or host\_ip. For IPv6, the format is [host\_ip]:host\_port or [host\_ip]. Configuring a loopback IP is not recommended because loopback IPs are prone to conflicts in scenarios with multiple HIXL interactions.<br>When host\_port and host\_port>0 are set, the current HIXL acts as the server and must listen on the configured port. If host\_port or host\_port<=0 is not set, the current HIXL acts as the client and does not start listening. |
| options | Dict[str, str] | HIXL initialization parameter dictionary (both keys and values are strings). For supported options and values, see [options option description](#options-option-description). |

<a id="options-option-description"></a>

**options option description**

`options` is a key-value string dictionary. The key is the "option key" in the following table, and the value is always a string. For values and constraints, see the subsequent option sections. For options supported by each product, see "Options Supported by Each Product" below.

**Table 1** options list

| Option Key | Constant | Value Format | Required/Optional | Default Value | Description |
| --- | --- | --- | --- | --- | --- |
| `"EnableUseFabricMem"` | `OPTION_ENABLE_USE_FABRIC_MEM` | `"0"`/`"1"` | Optional | Not configured (disabled) | Enables Fabric Mem mode. See [EnableUseFabricMem](#option_enable_use_fabric_mem). |
| `"BufferPool"` | `OPTION_BUFFER_POOL` | `"${BUFFER_NUM}:${BUFFER_SIZE}"`, in MB | Optional | `"4:8"` | Relay memory pool configuration. See [BufferPool](#option_buffer_pool). |
| `"RdmaTrafficClass"` | `OPTION_RDMA_TRAFFIC_CLASS` | Integer in [0,255] that is a multiple of 4 | Optional | `132` | RDMA NIC traffic class. See [RDMA Configuration](#option_rdma). |
| `"RdmaServiceLevel"` | `OPTION_RDMA_SERVICE_LEVEL` | Integer in [0,7] | Optional | `4` | RDMA NIC service level. See [RDMA Configuration](#option_rdma). |
| `"AutoConnect"` | `OPTION_AUTO_CONNECT` | `"0"`/`"1"` | Optional | Not configured (disabled) | Automatic link setup mode. See [AutoConnect](#option_auto_connect). |
| `"GlobalResourceConfig"` | `OPTION_GLOBAL_RESOURCE_CONFIG` | JSON string | Optional | Not configured | Global resource configuration. See [GlobalResourceConfig](#option_global_resource_config). |
| `"LocalCommRes"` | `OPTION_LOCAL_COMM_RES` | JSON string | Optional | Not configured | Local communication resource. See [LocalCommRes](#option_local_comm_res). |

**Options Supported by Each Product**

<!-- npu="910b" id59 -->
- Atlas A2 products: `BufferPool`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id59 -->
<!-- npu="A3" id60 -->
- Atlas A3 products: `EnableUseFabricMem`, `BufferPool`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id60 -->
<!-- npu="950" id61 -->
- Ascend 950PR&950DT products: `EnableUseFabricMem`, `RdmaTrafficClass`, `RdmaServiceLevel`, `AutoConnect`, `GlobalResourceConfig`, and `LocalCommRes`.
<!-- end id61 -->

> Note: `RdmaTrafficClass` and `RdmaServiceLevel` apply only to RoCE scenarios. For environment variables, see [HCCL Environment Variables](https://gitcode.com/cann/hccl/blob/9.3.0/docs/en/user_guide/hccl_env/README.md). For ranktable, see [HCCL Collective Communication Library](https://gitcode.com/cann/hccl/blob/9.3.0/docs/en/user_guide/README.md).

<a id="option_enable_use_fabric_mem"></a>

**EnableUseFabricMem (OPTION_ENABLE_USE_FABRIC_MEM)**

- Option key: `"EnableUseFabricMem"`.
- Value: `"0"` disables Fabric Mem mode; `"1"` enables Fabric Mem mode.
- Default value: Not configured (disabled).
- Purpose: Enables Fabric Mem mode, which applies to scenarios that need to use HCCS for D2RH and RH2D transmission.
- Constraints:
  - In cluster scenarios, the configured value must be consistent across all nodes.
  - When configured simultaneously with `"BufferPool"`, `"BufferPool"` only supports `"0:0"` (disables the relay memory pool).
- Example:

```python
import hixl

options = {
    hixl.OPTION_ENABLE_USE_FABRIC_MEM: "1"
}
```

<a id="option_buffer_pool"></a>

**BufferPool (OPTION_BUFFER_POOL)**

- Option key: `"BufferPool"`.
- Value: `"${BUFFER_NUM}:${BUFFER_SIZE}"`, in MB. Setting it to `"0:0"` disables the relay memory pool.
- Default value: `"4:8"`.
- Purpose: Configures the relay memory pool and enables relay transfer mode, which applies to scenarios that need to use a relay buffer for transmission, for example, when the RDMA-registered host memory size is limited, or when multiple small memory blocks (such as 128K) need to be relayed to improve performance.
- Constraints:
  - When configured simultaneously with `"EnableUseFabricMem"`, this option only supports `"0:0"` (disables the relay memory pool).
  - All locations that use this configuration must specify the same value.
  - In concurrent scenarios, it is recommended to increase `${BUFFER_NUM}`.
  <!-- npu="A3,910b" id51 -->
  - When configured as `"0:0"` and the hcomm/toolkit version is greater than or equal to 9.1.0, HIXL uses the HixlCS capability to establish links. By default, there is no limit on the number of links. The number of actively established links with the local end acting as the client can be limited through channel_pool.max_channel.
  - In Atlas A2 product scenarios, if this option is not configured, the server side only supports D2D when using the HCCS transmission protocol.
  <!-- end id51 -->
- Example:

```python
import hixl

options = {
    hixl.OPTION_BUFFER_POOL: "4:8"
}
```

<a id="option_rdma"></a>

**RDMA Configuration (OPTION_RDMA_TRAFFIC_CLASS / OPTION_RDMA_SERVICE_LEVEL)**

- Option keys: `"RdmaTrafficClass"` and `"RdmaServiceLevel"`.
- Values:
  - `"RdmaTrafficClass"`: Integer in the range [0,255], and must be a multiple of 4.
  - `"RdmaServiceLevel"`: integer, value range [0,7].
- Default values: `"RdmaTrafficClass"` defaults to `132`; `"RdmaServiceLevel"` defaults to `4`.
- Function: configures the traffic class and service level of the RDMA NIC, which have the same functions as the environment variables `HCCL_RDMA_TC` and `HCCL_RDMA_SL`, respectively. When both are configured simultaneously, this option takes precedence; when only one is configured, the configured one takes precedence.
- Constraints: applicable to RoCE scenarios.
- Example:

```python
import hixl

options = {
    hixl.OPTION_RDMA_TRAFFIC_CLASS: "132",
    hixl.OPTION_RDMA_SERVICE_LEVEL: "4"
}
```

<a id="option_auto_connect"></a>

**AutoConnect (OPTION_AUTO_CONNECT)**

- Option key: `"AutoConnect"`.
- Value: `"0"` indicates that Auto Connect mode is not enabled; `"1"` indicates that Auto Connect mode is enabled.
- Default value: not configured (not enabled).
- Function: when enabled, transmission can be performed directly by skipping link setup.
- Constraints: after a transmission exception occurs or the peer end is destroyed, abnormal links are automatically cleaned up. Peer end destruction relies on heartbeat mechanism detection, with a default heartbeat interval of 10s.
- Example:

```python
import hixl

options = {
    hixl.OPTION_AUTO_CONNECT: "1"
}
```

<a id="option_global_resource_config"></a>

**GlobalResourceConfig (OPTION_GLOBAL_RESOURCE_CONFIG)**

- Option key: `"GlobalResourceConfig"`.
- Value: JSON string.
- Default value: not configured.
- Function: configures HIXL global resources, including communication resources and link setup, data transfer batches, Fabric Mem, asynchronous link setup/teardown connection pool, link pool, and local communication resource files (used together with [LocalCommRes](#option_local_comm_res)). All fields are listed in the following table.

**Table GlobalResourceConfig field list**

| Field | Data Type | Required/Optional | Description |
| --- | --- | --- | --- |
| comm_resource_config.protocol_desc | String or string array | Optional | Restricts the available communication protocols and communication device location range. For details, see [protocol_desc](#grc_protocol_desc). |
| comm_resource_config.link_priority | string or single-element string array | Optional | D2D link priority of UB CTP in the same instance, strictly uppercase, default `"PEER2NET"`. For details, see [link_priority](#grc_link_priority). |
| comm_resource_config.listen_port | JSON number or pure numeric string | Optional | Listening port of the device-side NIC. For details, see [listen_port](#grc_listen_port). |
| comm_resource_config.qos | number | Optional | Communication protocol qos. For details, see [qos](#grc_qos). |
| comm_resource_config.max_active_channels | number | Optional | Number of simultaneously active transfer channels on the device side in CS scenarios. For details, see [max_active_channels](#grc_max_active_channels). |
| roce_config.hixl_backend | boolean | Optional | Controls whether `roce:host` uses the HIXL native verbs path. Defaults to **false**. For details, see [hixl_backend](#grc_hixl_backend). |
| roce_config.retry_cnt | Number or decimal numeric string | Optional | Upper limit of RDMA retransmission count, range [1, 7], default **7**, with priority higher than the environment variable `HCCL_RDMA_RETRY_CNT`. For details, see [roce](#grc_roce). |
| roce_config.timeout | Number or decimal numeric string | Optional | RDMA retransmission timeout exponent, range [5, 20], default **20**, with priority higher than the environment variable `HCCL_RDMA_TIMEOUT`. For details, see [roce](#grc_roce). |
| comm_resource_config.multi_channel.num_workers | number | Optional | Number of workers for multi-channel concurrent transfer. For details, see [multi_channel](#grc_multi_channel). |
| comm_resource_config.multi_channel.split_batch_size | number | Optional | Buffer split granularity for multi-channel concurrent transfer. For details, see [multi_channel](#grc_multi_channel). |
| comm_resource_config.nic_topo_path | string | Optional | Specifies the affinity relationship between host RoCE NICs and devices. For details, see [nic_topo_path](#grc_nic_topo_path). |
| transfer_config.max_transfer_count_per_batch | Number or decimal numeric string | Optional | Maximum number of buffers contained in a single internal transfer batch. For details, see [max_transfer_count_per_batch](#grc_transfer_batch). |
| fabric_memory.max_capacity | Number or numeric string | Optional | Virtual memory pool size. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.start_address | Number or numeric string | Optional | Virtual memory pool start address. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.task_stream_num | Number or numeric string | Optional | Number of streams used by a single task. For details, see [fabric_memory](#grc_fabric_memory). |
| fabric_memory.enable_aicpu_unfold | boolean | Optional | Whether to unfold by AI CPU. For details, see [fabric_memory](#grc_fabric_memory). |
| connect_pool.thread_num | Number or numeric string | Optional | Number of connection pool threads. For details, see [connect_pool](#grc_connect_pool). |
| connect_pool.task_queue_capacity | Number or numeric string | Optional | Connection pool task queue capacity. For details, see [connect_pool](#grc_connect_pool). |
| channel_pool.max_channel | Number or numeric string | Optional | Maximum number of links. For details, see [channel_pool](#grc_channel_pool). |
| channel_pool.high_waterline | Number or numeric string | Optional | High water level threshold for link reclamation, communicator mode only. For details, see [channel_pool](#grc_channel_pool). |
| channel_pool.low_waterline | Number or numeric string | Optional | Low water level threshold for link reclamation, communicator mode only. For details, see [channel_pool](#grc_channel_pool). |
| tls_config.cert_file | string | Required when TLS is enabled | Control plane TCP TLS certificate file path. For details, see [tls_config](#grc_tls_config). |
| tls_config.key_pem | string | Required when TLS is enabled | Control plane TCP TLS private key PEM content, with a maximum of 64 KB per entry. Exceeding this limit returns a parameter error. For details, see [tls_config](#grc_tls_config). |
| tls_config.ca_file | string | Required when TLS is enabled | CA file path used to verify the peer end certificate. For details, see [tls_config](#grc_tls_config). |
| tls_config.ciphers | string | Optional | OpenSSL cipher suite, effective only for TLS 1.2. For details, see [tls_config](#grc_tls_config). |
| local_comm_res_path | string | Optional | Local communication resource JSON file path, used together with **LocalCommRes**. For details, see [local_comm_res_path](#grc_local_comm_res_path). |
| topo_file_path | string | Optional | Hardware topology JSON file path used when automatically generating **LocalCommRes**. For details, see [topo_file_path](#grc_topo_file_path). |

**Product Support Status**

<!-- npu="950" id70 -->
- `comm_resource_config.link_priority`: only supports Ascend 950PR&950DT products.
<!-- end id70 -->
<!-- npu="950" id69 -->
- `comm_resource_config.nic_topo_path`: only supports Ascend 950PR&950DT products.
<!-- end id69 -->
<!-- npu="950,A3" id67 -->
- `fabric_memory.*`: only supports Atlas A3 products and Ascend 950PR&950DT products.
<!-- end id67 -->
<!-- npu="A3,910b" id68 -->
- `channel_pool.high_waterline` and `channel_pool.low_waterline`: only supported in communicator mode for Atlas A2 products and Atlas A3 products.
<!-- end id68 -->

**Detailed Description and Usage Examples**

**Communication Resources and Link Setup (`comm_resource_config.*`)**

<a id="grc_protocol_desc"></a>

- **protocol_desc**: configures the available communication protocols and the communication device location range. UB CTP pure URMA mode can use `ub_ctp`, and other configurations use `${protocol}:${placement}`.
  - Supported values: `"ub_ctp"`, `"ubmem"`, `"roce:device"`, `"hccs:device"`, `"ub_ctp:device"`, `"ub_ctp:host"`, `"uboe:device"`, `"ub_rtp:device"`, `"roce:host"`.
  - Filtering behavior: after configuration, the explicitly configured `endpoint_list` and the automatically generated `endpoint_list` in `LocalCommRes` are filtered according to this range. When this field is not configured, no additional filtering is performed on the explicitly configured `LocalCommRes`.
  <!-- npu="950" id62 -->
  - Ascend 950PR&950DT products description:
    - When this field is not configured or `protocol_desc` is configured as empty, HIXL attempts to generate the LocalCommRes resources required by `"ub_ctp:device"`, `"uboe:device"`, and `"ub_rtp:device"`, and does not filter the generated results.
    - When only `"ub_ctp:device"` is configured, Device UB resources are automatically generated, and Host memory is mapped to the Device address through UBMEM and then transmitted over the Device UB link. When both `"ub_ctp:device"` and `"ub_ctp:host"` are configured, Device+Host UB resources are automatically generated and the pure URMA path is used. Configuring `"ub_ctp"` is equivalent to the above combination. When only `"ub_ctp:host"` is configured, only the Host UB CTP Endpoint is retained.
    - When `"roce:host"` is explicitly configured, the hixl engine generates the resources required by Host RoCE. `nic_topo_path` can be configured to specify the affinity relationship. When certain conditions are met, if `nic_topo_path` is not configured, it is automatically selected based on the DCMI API detection result. For details, see [nic_topo_path](#grc_nic_topo_path).
    - When `"ubmem"` is explicitly configured, the Device ubmem endpoint is automatically generated.
    - When `HCCL_INTRA_ROCE_ENABLE=1` is set in the environment variable, it indicates that only RoCE is used for transmission. In this case, regardless of what is configured in protocol_desc, only RoCE is used for transmission.
  <!-- end id62 -->
  - When manually configuring `LocalCommRes`, `"ub_ctp"` requires both Device and Host UB CTP Endpoints to be provided simultaneously.
  <!-- npu="950,A3" id66 -->
  - `ubmem` only supports intra-supernode transmission and only supports Atlas A3 products and Ascend 950PR&950DT products (currently only within a single server). For Atlas A3 products, to enable automatic selection of the roce protocol across supernodes, it must be configured as `["ubmem", "roce:device"]` simultaneously.
  <!-- end id66 -->

<a id="grc_link_priority"></a>

- **link_priority**: configures the D2D link setup priority of `ub_ctp` in the same instance. The value is strictly uppercase and only supports `"PEER2NET"` (CLOS) and `"PEER2PEER"` (fullmesh direct connection). Case conversion and whitespace removal are not performed.
  - Supports a string or a single-element string array, for example, `"PEER2NET"` or `["PEER2NET"]`. An empty string, an empty array, a multi-element array, an invalid value, or an invalid type all return `PARAM_INVALID`.
  - When not configured, defaults to `"PEER2NET"`. When both types can match, CLOS is preferred. Configuring `"PEER2PEER"` restores the original direct-connection-first behavior. When the preferred type cannot match, it automatically falls back, and within the same type, the existing plane selection order is maintained.
  - In the scenario where the device-side UB CTP resource is generated by default, when `comm_resource_config.protocol_desc` is not configured, this field also takes effect, and the protocol does not need to be explicitly specified.
  - Currently, only one link is selected for each communication direction. This field only affects the D2D link selection of the UB CTP in the same instance.
  - Default behavior change: when both matchable CLOS and fullmesh links exist, the default priority changes from fullmesh-first to CLOS-first.

```python
options = {
    "GlobalResourceConfig": '{"comm_resource_config.protocol_desc":["ub_ctp:device"],'
                            '"comm_resource_config.link_priority":"PEER2PEER"}'
}
```

Example of configuring only the link priority while retaining the default protocol selection:

```python
options = {
    "GlobalResourceConfig": '{"comm_resource_config.link_priority":"PEER2PEER"}'
}
```

<a id="grc_listen_port"></a>

- **listen_port**: Configures the device-side NIC listening port. Value Range: [1, 65535]. Usage is described as follows.

<!-- npu="910b" id56 -->
  - Atlas A2 products: When not configured, port `16666` is used by default.
<!-- end id56 -->
<!-- npu="A3" id57 -->
  - Atlas A3 products: When not configured, port `16666` is used by default.
<!-- end id57 -->
<!-- npu="950" id58 -->
  - Ascend 950PR&950DT products: When not configured, the underlying communication component automatically selects an available port, and HIXL automatically queries the actual listening port.
<!-- end id58 -->

<a id="grc_qos"></a>

- **qos**: Configures the communication protocol QoS. Value Range: [0, 7]. When not configured, defaults to 0.

<a id="grc_max_active_channels"></a>

- **max_active_channels**: In the CS scenario, configures the number of simultaneously active transmission channels on the device side. Value range: [1, 8192]. When not configured, the default value is **128**. Each active channel consumes 2 stream resources. The configured value must reserve margin based on the stream resource upper limit of the current device form and the number of streams already created in the service. For the stream resource upper limit of different card forms, see **aclrtCreateStream** in [Runtime API Reference](https://gitcode.com/cann/runtime/blob/9.3.0/docs/en/api_ref/README.md). When the value exceeds [1, 8192], **initialize** returns a parameter error.

<a id="grc_hixl_backend"></a>

- **roce_config.hixl_backend**: Controls whether the host RoCE (`roce:host`) communication path uses the HIXL native RDMA verbs implementation.
  - Value: a boolean (`true` or `false`). When not configured, defaults to `false`. When a non-boolean type is passed, initialization returns `PARAM_INVALID`.
  - Effective scope: takes effect only for the `roce:host` endpoint. When set to `false`, the original HCOMM implementation is used. When set to `true`, HIXL directly calls RDMA verbs to perform link setup and one-sided transmission. Other protocols (such as `roce:device`, `hccs:device`, `ub_ctp`, and `ubmem`) are not affected by this field.
  - Link setup constraints: This configuration must be consistent on both communication ends (server and client), and both endpoints must be `roce:host`. When the configuration is inconsistent or the peer end is not `roce:host`, link setup or client creation returns a failure.

Example:

```json
{
    "comm_resource_config.protocol_desc": ["roce:host"],
    "roce_config.hixl_backend": true
}
```

<a id="grc_roce"></a>

- **roce_config.retry_cnt / roce_config.timeout**: RoCE RDMA retransmission configuration.
  - `retry_cnt`: Value range: [1, 7]. Default: **7**. Configures the upper limit of the RDMA RC QP hard retry count (corresponding to `ibv_qp_attr.retry_cnt`). When explicitly configured, its priority is higher than the environment variable `HCCL_RDMA_RETRY_CNT`. When not configured, it falls back to reading `HCCL_RDMA_RETRY_CNT` (if still not set, the default value **7** is used).
  - `timeout`: Value range: [5, 20]. Default: **20**. Configures the RDMA RC QP ACK timeout exponent (corresponding to `ibv_qp_attr.timeout`, where a single ACK timeout is approximately $4.096\ \mu\text{s} \times 2^{\text{timeout}}$). When explicitly configured, its priority is higher than the environment variable `HCCL_RDMA_TIMEOUT`. When not configured, it falls back to reading `HCCL_RDMA_TIMEOUT` (if still not set, the default value **20** is used).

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

- **multi_channel.num_workers / multi_channel.split_batch_size**: Multi-channel concurrent transfer configuration.
  - `num_workers`: Value Range: [1, 16]. Default value: 1 (multi-channel disabled). After configuration, N independent CS clients are created during link setup for the UBOE, UB_RTP, Host RoCE, UB_CTP, HCCS, and Device RoCE protocols. Both synchronous and asynchronous transmission support multi-channel concurrency, improving bandwidth in small-packet scenarios. A larger number of workers consumes more device resources such as threads and Streams. A value no greater than 8 is recommended.
  - `split_batch_size`: Value Range: [1, 4294967295]. Default value: 128. When the number of buffers in a single transmission is greater than split_batch_size, multi-channel splitting is enabled. The actual number of workers after splitting is determined by both num_workers and the number of buffers, and does not exceed num_workers.

Example:

```sh
{
    "comm_resource_config.protocol_desc": ["ub_ctp:device", "ub_ctp:host"], //Optional. Restrict the available communication protocols and communication device location range.
    "comm_resource_config.listen_port": "26666", //Optional. Device-side NIC listening port. Value Range: [1, 65535].
    "comm_resource_config.qos": 0, //Optional. Communication protocol QoS. Value Range: [0, 7]. Default: 0.
    "comm_resource_config.max_active_channels": "128", //Optional. Number of simultaneously active transmission channels on the device side in the CS scenario. Value Range: [1, 8192]. Default: 128.
    "comm_resource_config.multi_channel.num_workers": 1, //Optional. Number of workers for multi-channel concurrent transfer. Value Range: [1, 16]. Default: 1.
    "comm_resource_config.multi_channel.split_batch_size": 128 //Optional. Buffer splitting granularity for multi-channel concurrent transfer. Value Range: [1, 4294967295]. Default: 128.
}
```

<a id="grc_nic_topo_path"></a>

- **nic_topo_path** (`comm_resource_config.nic_topo_path`): Specifies the affinity relationship between the Host RoCE NIC and the device. The value is the file path of the host NIC topology JSON file. An empty string is treated as not configured. This field takes effect only when LocalCommRes is not specified. When the local communication resource is already specified through `LocalCommRes` or `local_comm_res_path`, this field is not read and the path is not validated.
  - When a non-empty path is configured, this JSON file is used to specify the affinity relationship. The target file must be a regular file within the size range of [1 byte, 1 MiB]. If the file does not exist, is not a regular file, is empty, exceeds the size limit, or cannot be opened, Initialize fails. The JSON content is validated when generating the Host RoCE endpoint. If the content is invalid, generation fails.
  - When not configured or configured as an empty string, the DCMI API is used to detect NIC affinity. Only for server and pod product forms, and only when the HDK version is not lower than `26.2.RC1.B082` and the 1825 version is not lower than `30.1.2.72`, does the HIXL engine automatically select the host RoCE NIC based on the DCMI detection result. The 1825 version can be queried through `hinicadm5 version -i hinic0`. If DCMI is not supported or no available IPv4 NIC can be selected, generation fails.
  - The JSON file is an object, where each member describes the NIC affinity relationship corresponding to one NPU.

| Field | Meaning | Constraint |
| --- | --- | --- |
| key | `npu:<user_device_id>` | `user_device_id` is the user-visible device ID (the return value of `aclrtGetDevice`, affected by `ASCEND_RT_VISIBLE_DEVICES`), which must be a decimal non-negative integer. For duplicate keys, the later value takes effect. |
| value | An array of length 2 `[preferred, avail]` | `preferred` is the preferred NIC, and only one can be configured. The NIC name is the ibverbs device name (for example, `hrn5_0`, which can be viewed through `hiroce5 gids` to obtain the ib_dev name corresponding to the NPU). It cannot be empty and must not exceed 63 characters. `avail` is the backup NIC, a reserved field that is currently not supported for configuration. Fill in an empty array `[]`. |

Example:

```json
{
    "comm_resource_config.nic_topo_path": "/path/to/nic_topo.json",
    "comm_resource_config.protocol_desc": ["roce:host"]
}
```

Example of `nic_topo.json` content:

```json
{
    "npu:0": [["hrn5_0"], []],
    "npu:1": [["hrn5_1"], []]
}
```

**Data Transfer Batch (`transfer_config.*`)**

<a id="grc_transfer_batch"></a>

- **max_transfer_count_per_batch**: The maximum number of buffers contained in a single internal transfer batch. When this value is exceeded, HIXL automatically splits into batches while maintaining the original order. The default value is **1920**, and the host RoCE default value is **1022**, corresponding to the client SQ/SCQ default depth of 1024. The HIXL global validation range is [1, 32766], and the HCCS/FabricMem range is [1, 1920]. Both FabricMem modes perform the [1, 1920] validation: when `fabric_memory.enable_aicpu_unfold=true`, this value controls the logical batch and Notify boundary of AI CPU unfolding; when `false`, the host continuously submits `aclrtMemcpyAsync` one by one, without batching by this value or synchronizing at this value boundary. RoCE/URMA queue depth: the client SQ/SCQ depth is calculated as `max(64, nextPowerOfTwo(configured value + 2))`; the server SQ/SCQ depth is fixed at 64; RQ/RCQ is not issued by HIXL but set by Hcomm according to the protocol and platform default policy; the protocol and hardware capability validation of the queue depth is the responsibility of Hcomm. CANN 9.2.0 and later versions support this configuration.

Example:

```sh
{
    "transfer_config.max_transfer_count_per_batch": 1920 //Optional. Maximum number of buffers contained in a single internal transfer batch. Default: 1920. Host RoCE default: 1022.
}
```

**Fabric Mem (`fabric_memory.*`)**

<a id="grc_fabric_memory"></a>

- **max_capacity**: The size of the virtual memory pool. Value range: an integer between (0, 1024]. Default value: 32. Unit: TB. The actual available range is determined by the underlying layer. On the A3 platform, when `start_address` is not explicitly configured, the default limit is within the safe window of [40 TB, 80 TB) (the upper limit is 40 TB; exceeding it requires explicit configuration of `start_address` and confirmation that the driver supports VA >= 80 TB). If degraded to 2 TB segmented reservation, the upper limit of memory that can be continuously registered/applied for in a single block is 2 TB.
- **start_address**: The virtual memory pool start address. Value Range: an integer between [0, 1024]. Default value: 40. Unit: TB.
- **task_stream_num**: The number of streams used by a single task. Value range: [1, 8]. Default value: 1. When **enable_aicpu_unfold** is **true**, only **1** is supported.
- **enable_aicpu_unfold**: Whether unfolding is performed by the AI CPU. Boolean type. Default: **true**.

Example:

```sh
{
    "fabric_memory.max_capacity": "128", //Size of the virtual memory pool. Value range: an integer between (0, 1024]. Default value: 32. Unit: TB. The actual available range is determined by the underlying layer.
    "fabric_memory.start_address": "40", //Virtual memory pool start address. Value range: an integer between [0, 1024]. Default value: 40. Unit: TB.
    "fabric_memory.task_stream_num": "1", //Number of streams used by a single task. Value range: [1, 8]. Default value: 1. When enable_aicpu_unfold is true, only 1 is supported.
    "fabric_memory.enable_aicpu_unfold": true //Whether unfolding is performed by the AI CPU. Boolean type. Default: true.
}
```

**Asynchronous Link Setup/Teardown Connection Pool (`connect_pool.*`)**

<a id="grc_connect_pool"></a>

- **thread_num**: The number of pool threads. Value Range: an integer between [1, 64]. Default value: 2.
- **task_queue_capacity**: The connection pool task queue capacity. Value Range: an integer between [1, 65535]. Default value: 128.

Example:

```sh
{
    "connect_pool.thread_num": "2", //Number of pool threads. Value Range: an integer between [1, 64]. Default value: 2.
    "connect_pool.task_queue_capacity": "256" //Connection pool task queue capacity. Value Range: an integer between [1, 65535]. Default value: 128.
}
```

**Control Plane TLS (`tls_config.*`)**

<a id="grc_tls_config"></a>

Multiple HIXL instances in the same process must use consistent control plane TLS configuration (including the TLS switch). Otherwise, initialization returns a parameter error. To change the configuration, all related objects in the process must be destroyed first, and then re-initialization is performed.

- **cert_file**: The control plane TCP TLS certificate file path. String type. Required when TLS is enabled. It must be configured in pairs with **key_pem**. If not paired, **initialize** returns a parameter error and does not degrade to plaintext. When no `tls_config.*` field is configured, TLS is disabled.
- **key_pem**: The control plane TCP TLS private key PEM content. String type. Required when TLS is enabled. It must be configured in pairs with **cert_file**. If not paired, **initialize** returns a parameter error and does not degrade to plaintext. A single PEM content must not exceed 64 KB. If exceeded, **initialize** returns a parameter error.
- **ca_file**: The CA file path used to verify the peer end certificate. String type. Required when TLS is enabled.
- **ciphers**: The OpenSSL cipher suite. String type. Optional. It takes effect only for TLS 1.2. For example, `ECDHE-RSA-AES256-GCM-SHA384`. If the value is invalid, initialize returns a parameter error.

Example:

```jsonc
{
    "tls_config.cert_file": "/path/to/cert.pem", //Required when TLS is enabled. Certificate file path. Must be configured together with key_pem.
    "tls_config.key_pem": "<PEM private key content>", //Required when TLS is enabled. Private key PEM content. Must be configured together with cert_file.
    "tls_config.ca_file": "/path/to/ca.pem" //Required when TLS is enabled. CA file path used to verify the peer certificate.
}
```

**Link pool (`channel_pool.*`)**

<a id="grc_channel_pool"></a>

- **max_channel**: Maximum number of links. Value Range: an integer between (0, 512]. Default value: 512 in communicator mode. In HIXL_CS mode, when not configured, the number of links is not limited.
- **high_waterline**: High water level threshold for link reclamation. Value Range: a decimal between (0, 1). Must be configured simultaneously with channel_pool.low_waterline. Communicator mode only.
- **low_waterline**: Low water level threshold for link reclamation, that is, the ratio of links retained after reclamation. Value Range: a decimal between (0, 1). Must be less than the high water level and configured simultaneously with it. Communicator mode only.

In HIXL_CS mode, only max_channel needs to be configured; the high and low water level settings do not take effect. In this case, the local end as a client retains at most max_channel links. When the total of established links and in-progress link setups reaches max_channel, the idle link that has been unused for the longest time is destroyed before a new link is set up (links being transferred will not be destroyed). If all links in the pool are being transferred, or the in-progress link setups have already occupied all slots, this link setup returns RESOURCE_EXHAUSTED. An explicit connect rebuilds the destroyed links.

When the link pool works in communicator mode and the number of links reaches the high water level threshold, (current number of links - number of links corresponding to the low water level threshold) links are selected for destruction (links being transferred will not be destroyed). The related parameters are calculated as follows:

```sh
Number of links corresponding to the high waterline = max(1, floor(channel_pool.max_channel × channel_pool.high_waterline))
Number of links corresponding to the low waterline = max(1, floor(channel_pool.max_channel × channel_pool.low_waterline))
```

In the following configuration example, the number of links corresponding to the high water level is 3, and the number of links corresponding to the low water level is 1. Before each link setup, check whether the current number of links has reached 3. If it has, (current number of links - 1) links are selected for destruction (links being transferred will not be destroyed).

Communicator mode usage example:

```sh
{
    "channel_pool.max_channel": "10", //Maximum number of links. Value Range: an integer between (0, 512]. Default value: 512.
    "channel_pool.high_waterline": "0.3", //High water level threshold for link reclamation. Value Range: a decimal between (0, 1). Must be configured simultaneously with channel_pool.low_waterline.
    "channel_pool.low_waterline": "0.1" //Low water level threshold for link reclamation, that is, the ratio of links retained after reclamation. Value Range: a decimal between (0, 1). Must be less than the high water level and configured simultaneously with it.
}
```

HIXL_CS mode usage example, where the local end maintains links with at most 100 remote engines:

```python
options = {
    hixl.OPTION_GLOBAL_RESOURCE_CONFIG: '{"channel_pool.max_channel": "100"}'
}
```

- Link pool constraints:
  - When the link pool mechanism is enabled, all HIXL Engines in the cluster must configure this option.
  - When the transfer_sync or transfer_async API is called, if no available link exists, the link pool automatically performs link setup.
  - The link pool mechanism introduces additional transmission and link setup overhead, which may degrade performance.
  - High and low water level reclamation is supported only in communicator mode. In other modes such as HIXL_CS, only max_channel is supported.
  - In HIXL_CS mode, the link pool constrains only the links established by the local end as a client, not the links accepted by the local end as a server.

**Local communication resource file (used with [LocalCommRes](#option_local_comm_res))**

<a id="grc_local_comm_res_path"></a>

- **local_comm_res_path**: Path of the local communication resource JSON file. The file content format is the same as `LocalCommRes`. Both absolute and relative paths are supported; relative paths are resolved based on the current working directory of the process. The target file must be a regular file within the size range [1 byte, 1 MiB]. When configured simultaneously with `LocalCommRes` and `LocalCommRes` is not empty, `LocalCommRes` takes precedence.

<a id="grc_topo_file_path"></a>

- **topo_file_path**: Path of the hardware topology JSON file used when automatically generating LocalCommRes. When not configured or configured as an empty string, HIXL searches for the topology file in the default topology directory by mainboard_id; when a non-empty path is configured, that file is used. The target file must be a regular file within the size range [1 byte, 1 MiB]. If the file does not exist, has an invalid type, exceeds the size limit, or fails to parse, initialize fails. When a non-empty endpoint_list has been provided through `LocalCommRes` or `local_comm_res_path` (when local_comm_res information is manually configured), this field is not read and the path is not validated.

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
- Value: JSON string containing local communication resource information.
- Default value: not configured.
- Purpose: Provides HIXL with locally available communication resources. Together with `local_comm_res_path`, `topo_file_path`, and `comm_resource_config.protocol_desc` of `GlobalResourceConfig`, it determines the local communication resources actually used. See the following table for the fields.

The methods of providing local communication resources and their priorities are as follows:

| Provision method | Configuration location | Description |
| --- | --- | --- |
| Inline JSON | `options["LocalCommRes"]` (this option) | Directly passes the local communication resource JSON. |
| JSON file | `local_comm_res_path` of `GlobalResourceConfig` | Specifies the file path. HIXL reads the file content, whose format is the same as this option. When configured simultaneously with this option and this option is not empty, this option takes precedence. |
| Automatic generation | Neither of the above is configured | Automatically generated by HIXL. See [version](#lcr_version) for applicable products and limitations. |

**Table LocalCommRes field list**

| Field | Data Type | Required/Optional | Description |
| --- | --- | --- | --- |
| version | string | Required | Version number, which determines the link setup method. See [version](#lcr_version). |
| net_instance_id | string | Required | Unique identifier of the current supernode. See [net_instance_id](#lcr_net_instance_id). |
| server_id | string | Optional | Identifier of the local server. See [server_id](#lcr_server_id). |
| endpoint_list | array | Required | List of communication devices that can be used. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].protocol | string | Required | Communication protocol. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].comm_id | string | Required | Communication identifier. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].placement | string | Required | Communication device location. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].plane | string | Optional | Communication device plane. See [endpoint_list](#lcr_endpoint_list). |
| endpoint_list[].dst_eid | string | Optional | Peer identifier. Generally, it is the ${eid} of the peer communication device; for a mesh edge automatically generated by 16-card fullmesh, it is `npu:<topo id>`. For details, see [endpoint_list](#lcr_endpoint_list). |

**Detailed description and usage example**

<a id="lcr_version"></a>

- **version**: Version number, which determines the link setup mode. The following configuration modes are supported:
  <!-- npu="A3,910b" id65 -->
  - `"1.0"` or `"1.2"` (ranktable format): Set up a link by using the communicator mode of collective communication. It is recommended that the number of links set up on a single card not exceed 512. Only the Device information used by the current llm datadist in the ranktable needs to be configured. The `server_count` and `rank_id` fields do not need to be configured.
  <!-- end id65 -->
  - `"1.3"` (recommended): Use the HixlCS capability to establish links. There is no limit on the number of links by default. The number of actively established links with the local end as the client can be limited through channel_pool.max_channel. Only the `version` field needs to be configured, and the other fields are automatically generated. The HDK version must be greater than or equal to 25.5.0 and the toolkit package version must be greater than or equal to 9.1.0.

Applicable products and limits for automatic generation:

<!-- npu="A3,910b" id52 -->
- Atlas A2 products and Atlas A3 products: When not configured or configured as an empty string, the value is automatically generated by HIXL, and a link is set up by using the communicator mode of collective communication. Because Device-side Stream resources are limited and link setup occupies memory, it is recommended that the number of links set up on a single card not exceed 512.
<!-- end id52 -->
<!-- npu="950" id53 -->
- Ascend 950PR&950DT products: When not configured or configured as an empty string, the value is automatically generated by HIXL. For notes on automatic generation, see "Notes on Ascend 950PR&950DT products" below.
<!-- end id53 -->

<a id="lcr_net_instance_id"></a>

- **net_instance_id**: Unique identifier of the current supernode. It only needs to be unique within each supernode.

<a id="lcr_server_id"></a>

- **server_id**: Identifier of the local server, used to determine whether a transmission task crosses servers. This field is used to determine whether H2H transmission goes out of the frame, and is used only in the scenario where protocol_desc is ub_ctp:host. You can configure server_id by yourself. If this option is not configured, server_id is automatically generated when protocol_desc contains the `ub_ctp:host` option.

<a id="lcr_endpoint_list"></a>

- **endpoint_list**: List of communication devices that can be used. Its element fields are as follows.
  - `protocol`: Communication protocol. `"roce"`, `"ub_ctp"`, `"uboe"`, and `"ub_rtp"` are supported.
  - `comm_id`: Communication identifier. When protocol is ub_ctp/ub_rtp, fill in ${eid}. When protocol is roce, fill in the ipv4/ipv6 NIC address. When protocol is uboe, fill in the device uboe NIC IP address.
  - `placement`: Communication device location. `"host"` and `"device"` are supported.
  - `plane`: Communication device plane (optional). When protocol is ub_ctp, fill in this field if devices are distinguished by plane. Each plane must be unique (for example, `"plane-a"`/`"plane-b"`).
  - `dst_eid`: Peer identifier (optional). When protocol is `ub_ctp` and a fullmesh direct connection exists, the peer `${eid}` is generally filled in. When fullmesh on 16 devices automatically generates mesh edges, the peer EID is not written; instead, `npu:<topo id>` is written. `topo id` is the peer node number in the topology of this form, ranging from 0 to 15, accepting only canonical decimal and not allowing leading zeros (except 0 itself), and is matched by the engine based on the local `topo id`; manually filling in an illegal value returns `PARAM_INVALID`.
  - Coordination with `protocol_desc`: The `comm_resource_config.protocol_desc` of `GlobalResourceConfig` filters this list by protocol and placement range (both inline configuration and automatically generated values are filtered).

<!-- npu="950" id54 -->
**Notes on Ascend 950PR&950DT products**

1. For automatic generation of LocalCommRes, the LCNE version must not be lower than `LCNE: UBM_2.0.0.B011` (you can run `dis startup` on the 1213 frontend to view the LCNE version information), and the HDK version must not be lower than `25.1.RC1.B108` (you can run `npu-smi info` to view the HDK version information).
2. Currently, automatic generation of `net_instance_id` and `endpoint_list` is supported only in the UB scenario. If you need to configure LocalCommRes by yourself, you can use a tool to generate the information of the specified NPU. For details, see [scripts/tools/hixl_tool/readme.md](../../../../scripts/tools/hixl_tool/readme.md).
3. In the UB scenario, if `endpoint_list` contains only UB endpoints with placement set to device, only registration and transmission of Device addresses are supported. If it contains only UB endpoints with placement set to host, only registration and transmission of Host addresses are supported. To use both Device and Host addresses simultaneously, configure the UB endpoints of the corresponding placement simultaneously.
<!-- end id54 -->

**Configuration Examples**

UB - minimum configuration (only the `version` field is configured, and the other fields are automatically generated):

```json
{
    "version": "1.3"
}
```

UB - complete configuration:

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

> **Note:** The specific values in the preceding configuration examples are only format reference examples. In actual use, you must query the real communication resource configuration information from the current environment and replace the values. Directly copying the example values will cause communication failure.

**Examples**

See [Sample Running](../../../../examples/python/hixl/hixl_d2rd_multiproc_sample.py).

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error.
- Others: Failure.

**Constraints**

- This API must be used in pair with finalize. After successful initialization, finalize must be called before any exit to ensure resource release. Otherwise, the resource release order may not meet expectations and cause problems.
- aclrtSetDevice must be called before initialization.
- Calling initialize repeatedly returns SUCCESS and ignores the duplicate call.

## finalize

**Function description**

HIXL resource cleanup function.

**Prototype**

```python
finalize() -> None
```

**Parameter description**

None

**Examples**

```python
import hixl
engine = hixl.Hixl()
engine.initialize("127.0.0.1:16000")
# ... Business logic ...
engine.finalize()
```

**Return value**

None

**Constraints**

- Must be used in pair with initialize.
- Before calling finalize, it is recommended to tear down links and deregister registered memory.
- The server must wait until all clients complete link teardown before calling this API. If the server exits early, errors occur during client link teardown and data transmission.
- When a client needs to operate on server-side addresses for remote read/write, the server must wait until the client completes the remote read/write before calling this API; otherwise, a failure occurs.
- This API cannot be called concurrently with other APIs.

## register\_mem

**Function description**

Registers a memory address. It is used by transfer\_sync to specify local and remote memory addresses. The address specified by transfer\_sync can be a subset of the registered address. The local memory address must be registered in the current HIXL, and the remote memory address must be registered in the remote HIXL. Repeatedly calling register\_mem for the same memory region (same addr and same len) returns SUCCESS and the same mem\_handle as the first registration, without creating new underlying resources.

**Prototype**

```python
register_mem(mem_desc: MemDesc, mem_type: MemType) -> Tuple[int, int]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| mem_desc | MemDesc | Description of the memory to be registered. |
| mem_type | MemType | Type of the memory to be registered. |

**Examples**

```python
import hixl
engine = hixl.Hixl()
engine.initialize("127.0.0.1:16000")
mem_desc = hixl.MemDesc(addr=dev_addr, len=buf_size)
ret, handle = engine.register_mem(mem_desc, hixl.MemType.MEM_DEVICE)
```

**Return value**

Returns a tuple (ret, mem\_handle)):

- ret: Status code. SUCCESS indicates success, PARAM\_INVALID indicates a parameter error, and any other value indicates failure.
- mem\_handle: Memory handle (int type) returned on successful registration, which can be used for memory deregistration.

**Constraints**

- All local memory must be registered before calling connect to set up a link with the peer end.
- It is recommended that a single Hixl instance registers no more than 4K memory regions. Registering too many regions may cause device OOM. In addition, the more regions are registered, the longer link setup takes, and too many regions may cause link setup timeout. You must manage the number and size of registered memory regions based on your business scenario.
<!-- npu="A3,910b" id8 -->
- A maximum of 50GB of device memory can be registered. When the HDK version is lower than 25.5, a maximum of 20GB of host memory can be registered. When the HDK version is 25.5 or later, a maximum of 1TB of host memory can be registered. The more memory is registered, the more OS memory is consumed. The models that support this constraint are as follows:
  <!-- npu="910b" id9 -->
  - Atlas A2 products
  <!-- end id9 -->
  <!-- npu="A3" id10 -->
  - Atlas A3 products
  <!-- end id10 -->
<!-- end id8 -->
  <!-- npu="A3,910b" id11 -->
- To register host memory, use "aclrtMallocHost" to apply for it. The memory address applied for by this API is automatically aligned. The models that support this constraint are as follows:
  <!-- npu="910b" id12 -->
  - Atlas A2 products
  <!-- end id12 -->
  <!-- npu="A3" id13 -->
  - Atlas A3 products
  <!-- end id13 -->
<!-- end id11 -->
<!-- npu="A3" id35 -->
- Host memory in the FabricMem scenario has the following constraints: HDK 25.5 does not support `aclrtMemRetainAllocationHandle`. You must use `AdxlEngine::MallocMem` of ADXL to apply for memory and `AdxlEngine::FreeMem` to release it. HDK 26.0 and later can directly use ACL APIs for management. The models that support this constraint are as follows:
  <!-- npu="A3" id36 -->
  - Atlas A3 products
  <!-- end id36 -->
<!-- end id35 -->
- To register device memory, use "aclrtMalloc" to apply for it. If data is transmitted over HCCS, the memory allocation rule must be configured as ACL\_MEM\_MALLOC\_HUGE\_ONLY.
<!-- npu="950" id14 -->
- In the Ascend 950PR&950DT products scenario, when a host RoCE NIC is used, registering memory applied for by "aclrtMallocHost" is currently not supported. You can use malloc or other methods instead.
<!-- end id14 -->

## deregister\_mem

**Function description**

Deregisters memory. When deregister\_mem is called repeatedly for the same mem\_handle, the first call correctly releases resources, and subsequent calls return SUCCESS without performing any actual operation. When a handle (non-zero) that was not obtained through register\_mem is passed in, SUCCESS is returned without performing any actual operation. When 0 is passed in, PARAM\_INVALID is returned.

**Prototype**

```python
deregister_mem(mem_handle: int) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| mem_handle | int | Memory handle returned by calling the register\_mem API to register memory. |

**Examples**

```python
ret = engine.deregister_mem(handle)
```

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error.
- Other: Failure.

**Constraints**

- Before calling this API, call disconnect to tear down all links and ensure that all memory is no longer in use.

## connect

**Function description**

Sets up a link with the remote HIXL.

**Prototype**

```python
connect(remote_engine: str, timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| timeout_in_millis | int | Timeout duration for link setup, in ms. Default value: 1000. |

**Examples**

```python
ret = engine.connect("127.0.0.1:16001", timeout_in_millis=5000)
```

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error.
- TIMEOUT: Link setup timeout.
- ALREADY\_CONNECTED: Duplicate link setup.
- Others: Failure.

**Constraints**

- This API must be called after the initialize API of both the Client and the Server completes initialization.
  <!-- npu="A3,910b" id15 -->
- When OPTION\_LOCAL\_COMM\_RES is configured as empty and version is "1.0" or "1.2", a link is set up by using the communicator mode of collective communication. The maximum number of communicators allowed is 512. An excessive number of links may cause memory OOM and performance risks in KV Cache transmission. The products that support this constraint are as follows:
  <!-- npu="910b" id16 -->
  - Atlas A2 products
  <!-- end id16 -->
  <!-- npu="A3" id17 -->
  - Atlas A3 products
  <!-- end id17 -->
  <!-- end id15 -->
- When OPTION\_LOCAL\_COMM\_RES is configured with version "1.3" (recommended, requiring an HDK version greater than or equal to 25.5.0 and a toolkit package version greater than or equal to 9.1.0), the HixlCS capability is used to establish links. By default, there is no limit on the number of links. The number of actively established links with the local end as the client can be limited through channel_pool.max_channel.
- It is recommended to configure the timeout duration to 200 ms or more.
- Before calling this API, all local and remote memory must be registered in advance. Otherwise, remote access is not supported for the registered memory after link setup.
  <!-- npu="A3,910b" id18 -->
- In container scenarios, the "/etc/hccn.conf" file must be mapped into the container, or hccn\_tool must exist in the default path "/usr/local/Ascend/driver/tools". If neither condition is met, the path where hccn\_tool resides must be configured in PATH. The following is a configuration example, where hccn\_tool\_install\_path indicates the path where hccn\_tool resides. The products that support this constraint are as follows:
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

<!-- npu="A3,910b" id42 -->
- For the Device RoCE scenario, the Device RoCE address configuration must be consistent within the same communication cluster. Mixed access of IPv6-only nodes and IPv4/IPv6 dual-stack nodes is not supported. The products that support this constraint are as follows:
  <!-- npu="910b" id43 -->
  - Atlas A2 products
  <!-- end id43 -->
  <!-- npu="A3" id44 -->
  - Atlas A3 products
  <!-- end id44 -->
<!-- end id42 -->

## disconnect

**Function description**

Performs link teardown with the remote HIXL.

**Prototype**

```python
disconnect(remote_engine: str, timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| timeout_in_millis | int | Timeout duration for link teardown, in ms. Default value: 1000. |

**Examples**

```python
ret = engine.disconnect("127.0.0.1:16001", timeout_in_millis=5000)
```

**Return value**

- SUCCESS: Success.
- **PARAM\_INVALID**: Parameter error.
- **NOT\_CONNECTED**: No connection is created with the peer end.
- Others: Failure.

**Constraints**

- Before calling this API, the initialize API must be called to complete initialization.

## connect\_async

**Function description**

Performs asynchronous link setup with the remote HIXL.

**Prototype**

```python
connect_async(remote_engine: str, timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| timeout_in_millis | int | Timeout duration for link setup, in ms. Default value: 1000. |

**Examples**

```python
ret = engine.connect_async("127.0.0.1:16001", timeout_in_millis=5000)
```

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error (timeout\_in\_millis <= 0).
- RESOURCE\_EXHAUSTED: Task queue is full.
- Others: Failure.

**Constraints**

- Inherits all constraints of the connect API.
- The number of thread pool threads and the task queue length are configured through the initialize API of Hixl.
<br>- "GlobalResourceConfig": "{"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"}"
- The connect\_async/disconnect\_async API must not be mixed with the connect/disconnect APIs.
- When multiple tasks are issued for the same remote\_engine, they are executed in the order of issuance. Tasks for different remote\_engine are allowed to be executed concurrently. The obtained task status is the status of the latest issued task.

## disconnect\_async

**Function description**

Performs asynchronous link teardown with the remote HIXL.

**Prototype**

```python
disconnect_async(remote_engine: str, timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| timeout_in_millis | int | Timeout duration for link teardown, in ms. Default value: 1000. |

**Examples**

```python
ret = engine.disconnect_async("127.0.0.1:16001", timeout_in_millis=5000)
```

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error (timeout\_in\_millis <= 0).
- RESOURCE\_EXHAUSTED: Task queue is full.
- Any other value: Failure.

**Constraints**

- Inherits all constraints of the disconnect API.
- The number of thread pool threads and task queue length are determined by the initialize API of Hixl.
<br>- "GlobalResourceConfig": "{"connect_pool.thread_num":"2","connect_pool.task_queue_capacity":"256"}"
- The connect\_async/disconnect\_async API must not be mixed with the connect/disconnect APIs.
- When multiple tasks are issued for the same remote\_engine, they are executed in the order of issuance. Tasks of different remote\_engine can be executed concurrently. The obtained task status is the status of the latest issued task.

## get\_async\_connect\_status

**Function description**

Obtains the specified asynchronous connection status.

**Prototype**

```python
get_async_connect_status(remote_engine: str) -> Tuple[int, AsyncConnectStatus]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |

**Examples**

```python
ret, status = engine.get_async_connect_status("127.0.0.1:16001")
if status == hixl.AsyncConnectStatus.CONNECTED:
    print("Connected")
```

**Return value**

Returns a tuple (ret, status):

- ret: Status code. SUCCESS indicates success; any other value indicates failure.
- status: Asynchronous connection status. For the enumeration values, see [AsyncConnectStatus](HIXL-data-structure.md#asyncconnectstatus).

**Constraints**

- Before calling this API, you need to call the initialize API to complete initialization.
- The returns of the API only indicate whether the API call is successful. The asynchronous link setup/link teardown task status is represented by the output parameter.

## get\_all\_async\_connect\_status

**Function description**

Obtains all asynchronous connection statuses.

**Prototype**

```python
get_all_async_connect_status() -> Tuple[int, Dict[str, AsyncConnectStatus]]
```

**Parameter description**

None

**Examples**

```python
ret, statuses = engine.get_all_async_connect_status()
for remote, status in statuses.items():
    print(f"{remote}: {status}")
```

**Return value**

Returns a tuple (ret, statuses):

- ret: Status code. SUCCESS indicates success; any other value indicates failure.
- statuses: Dictionary whose key is the remote HIXL identifier (str) and whose value is the asynchronous connection status (AsyncConnectStatus).

**Constraints**

- Before calling this API, you need to call the initialize API to complete initialization.
- The returns of the API only indicate whether the API call is successful. The asynchronous link setup/link teardown task status is represented by the output parameter.

## transfer\_sync

**Function description**

Performs memory transfer with the remote HIXL.

**Prototype**

```python
transfer_sync(remote_engine: str, op: TransferOp, op_descs: List[TransferOpDesc], timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| op | TransferOp | Reads remote memory to local memory or writes local memory to remote memory. |
| op_descs | List[TransferOpDesc] | Local and remote addresses for batch operations. |
| timeout_in_millis | int | Timeout duration of the transfer, in ms. Default value: 1000. |

**Examples**

```python
op_descs = [hixl.TransferOpDesc(local_addr=local, remote_addr=remote, len=size)]
ret = engine.transfer_sync("127.0.0.1:16001", hixl.TransferOp.READ, op_descs, timeout_in_millis=30000)
```

**Return value**

- SUCCESS: Success.
- **PARAM\_INVALID**: Parameter error.
- **NOT\_CONNECTED**: No connection is created with the peer end.
- TIMEOUT: Transfer timeout.
- RESOURCE\_EXHAUSTED: Resource exhausted.
- Others: Failure.

**Constraints**

  <!-- npu="A3,910b" id21 -->
- Before calling this API, you need to call the connect API to complete link setup with the peer end, or enable the link pool mechanism during HIXL initialization (by configuring the OPTION\_GLOBAL\_RESOURCE\_CONFIG parameter in options). The products that support this constraint are as follows:
  <!-- npu="910b" id22 -->
  - Atlas A2 products
  <!-- end id22 -->
  <!-- npu="A3" id23 -->
  - Atlas A3 products
  <!-- end id23 -->
  <!-- end id21 -->
  <!-- npu="A3,910b" id24 -->
- The relay memory pool is enabled by default. When the relay memory pool is enabled, if either the local memory or the remote memory in op\_desc is not registered, the system determines that relay transfer mode is required, and unregistered memory is determined as Host memory. You must ensure that the address is valid. The products that support this constraint are as follows:
  <!-- npu="910b" id25 -->
  - Atlas A2 products
  <!-- end id25 -->
  <!-- npu="A3" id26 -->
  - Atlas A3 products
  <!-- end id26 -->
  <!-- end id24 -->
  <!-- npu="A3,910b" id27 -->
- In relay transfer mode, all transfer types in op\_desc must be the same. For example, all op\_desc entries write from local Host memory to remote Host memory. The products that support this constraint are as follows:
  <!-- npu="910b" id28 -->
  - Atlas A2 products
  <!-- end id28 -->
  <!-- npu="A3" id29 -->
  - Atlas A3 products
  <!-- end id29 -->
  <!-- end id27 -->
  <!-- npu="A3" id30 -->
- In Fabric Mem transfer mode, all transfer types in op\_descs must be the same. The system determines the transfer direction based on the memory type of the first op\_desc. The products that support this constraint are as follows:
  - Atlas A3 products
  <!-- end id30 -->

## transfer\_async

**Function description**

Performs batch asynchronous memory transfer with the remote HIXL.

**Prototype**

```python
transfer_async(remote_engine: str, op: TransferOp, op_descs: List[TransferOpDesc], args: TransferArgs = TransferArgs()) -> Tuple[int, int]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote HIXL. |
| op | TransferOp | Reads remote memory to local memory or writes local memory to remote memory. |
| op_descs | List[TransferOpDesc] | Local and remote addresses for batch operations. |
| args | TransferArgs | Optional parameter. user_data is registered with the request and returned as-is in TransferResult.user_data of the batch GetTransferStatus. |

**Examples**

```python
op_descs = [hixl.TransferOpDesc(local_addr=local, remote_addr=remote, len=size)]
ret, req_id = engine.transfer_async("127.0.0.1:16001", hixl.TransferOp.WRITE, op_descs)
```

**Return value**

Returns a tuple (ret, req\_id)):

- **ret**: Status code. **SUCCESS** indicates success, **NOT\_CONNECTED** indicates that no connection is established with the peer end, **RESOURCE\_EXHAUSTED** indicates resource exhaustion, and any other value indicates failure.
- req\_id: Handle of the request (int type), used to query the request status of the transfer.

**Constraints**

- Before calling this API, the following constraints apply:
  - You need to call the connect API to complete link setup with the peer end.
  <!-- npu="A3,910b" id31 -->
  - Or enable the link pool mechanism during HIXL initialization (by configuring the OPTION\_GLOBAL\_RESOURCE\_CONFIG parameter in options). The products that support this constraint are as follows:
    <!-- npu="910b" id32 -->
    - Atlas A2 products
    <!-- end id32 -->
    <!-- npu="A3" id33 -->
    - Atlas A3 products
    <!-- end id33 -->
  <!-- end id31 -->
- Asynchronous transfer currently only supports direct transfer. Relay transfer is not supported, and direct transfer is used by default.
  <!-- npu="A3" id34 -->
- In Fabric Mem transfer mode, all transfer types in op\_descs must be the same. The system determines the transfer direction based on the memory type of the first op\_desc. The products that support this constraint are as follows:
  - Atlas A3 products
  <!-- end id34 -->

## get\_transfer\_status

**Function description**

Obtains the status of asynchronous memory transfer.

**Prototype**

```python
get_transfer_status(req_id: int) -> Tuple[int, TransferStatus]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| req_id | int | Handle of the request, generated by calling transfer\_async. |

**Examples**

```python
ret, status = engine.get_transfer_status(req_id)
if status == hixl.TransferStatus.COMPLETED:
    print("Transfer completed")
```

**Return value**

Returns a tuple (ret, status):

- **ret**: Status code. **SUCCESS** indicates success, **PARAM\_INVALID** indicates parameter error, **NOT\_CONNECTED** indicates that no connection is established with the peer end, and any other value indicates failure.
- status: Transfer status. For the enumeration values, see [TransferStatus](HIXL-data-structure.md#transferstatus).

**Constraints**

- Before calling this API, you need to call the connect API to complete link setup with the peer end.
- After calling the transfer\_async API to perform asynchronous transfer, you need to use this API to query the corresponding request status. If the queried status is COMPLETED or FAILED, the related resources are released. In this scenario, querying again is not supported.
- During asynchronous transfer, the user determines whether a timeout occurs. If the user determines that the task has timed out, the disconnect API must be called to destroy the link and clean up related resources.

## get\_all\_transfer\_status

**Function description**

Obtains the status of all asynchronous memory transfers.

**Prototype**

```python
get_all_transfer_status(args: GetTransferStatusArgs = GetTransferStatusArgs()) -> Tuple[int, List[TransferResult]]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| args | GetTransferStatusArgs | Parameters for obtaining the status of all asynchronous transfer requests. |

**Examples**

```python
args = hixl.GetTransferStatusArgs(max_query_count=4, skip_waiting=True)
ret, results = engine.get_all_transfer_status(args)
for result in results:
    print(f"req={result.req}, status={result.status}")
```

**Return value**

Returns a tuple (ret, results):

- ret: Status code. SUCCESS indicates success. UNSUPPORTED indicates that this API is not supported for the query when the options used to initialize Hixl do not configure the version of LocalCommRes as 1.3 and the comm\_resource\_config.protocol\_desc of GlobalResourceConfig does not contain uboe:device or ub\_rtp:device. Any other value indicates failure.
- results: List of TransferResult. Each element contains the status information of a transfer request.

**Constraints**

- Before calling this API, you need to call the connect API to complete link setup with the peer end.
- After the transfer\_async API performs asynchronous transfer, you need to use this API to query the status of all requests. If the status of a request is COMPLETED or FAILED, the related resources are released. In this case, querying again no longer returns the status of that request.
- During asynchronous transfer, the user determines whether a timeout occurs. If the user determines that the task has timed out, it is recommended to call the disconnect API to destroy the link and clean up related resources.

## send\_notify

**Function description**

Sends Notify information to the remote engine.

**Prototype**

```python
send_notify(remote_engine: str, notify: NotifyDesc, timeout_in_millis: int = 1000) -> int
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| remote_engine | str | Unique identifier of the remote Hixl. |
| notify | NotifyDesc | Notify content to be sent. The upper limit of the length of notify\_msg and name in the content after UTF-8 encoding is 1024 bytes each, measured by `len(value.encode("utf-8"))` rather than the number of characters in the Python string. |
| timeout_in_millis | int | Timeout duration for sending, in ms. Default value: 1000. |

**Examples**

```python
notify = hixl.NotifyDesc(name="cache_ready", notify_msg="block_0")
ret = engine.send_notify("127.0.0.1:16001", notify, timeout_in_millis=1000)
```

**Return value**

- SUCCESS: Success.
- PARAM\_INVALID: Parameter error (timeout\_in\_millis <= 0, or the length of notify.name/notify\_msg exceeds 1024).
- Other: Failure.

**Constraints**

- Before calling this API, you need to call the connect API to complete link setup with the peer end.
- At most 4096 Notify messages can exist in each link. Ensure that the remote Hixl calls the get\_notifies API in a timely manner to consume Notify messages, preventing the upper limit from being reached and causing send failure.

## get\_notifies

**Function description**

Obtains the Notify information received by all Servers in the current Hixl and clears the received information.

**Prototype**

```python
get_notifies() -> Tuple[int, List[NotifyDesc]]
```

**Parameter description**

None

**Examples**

```python
ret, notifies = engine.get_notifies()
for n in notifies:
    print(f"name={n.name}, msg={n.notify_msg}")
```

**Return value**

Returns a tuple (ret, notifies):

- ret: Status code. SUCCESS indicates success. Any other value indicates failure.
- notifies: List of NotifyDesc.

**Constraints**

None

## get\_capability

**Function description**

Queries library capability features. The upper layer can call this API before initialize to detect whether the current Hixl library supports specific capabilities (such as Auto Connect and Client/Server communication), avoiding hardcoded default values or incompatibility with older .so versions.

**Prototype**

```python
hixl.get_capability(feature_type: FeatureType) -> Tuple[int, int]
```

**Parameter description**

| Parameter | Data Type | Value Description |
| --- | --- | --- |
| feature_type | FeatureType | Feature type. For values, see [FeatureType](HIXL-data-structure.md#featuretype). |

**Examples**

```python
ret, value = hixl.get_capability(hixl.FeatureType.AUTO_CONNECT)
supports_auto_connect = (value == hixl.FEATURE_SUPPORTED)
```

**Return value**

Returns a tuple (ret, value):

- ret: Status code. SUCCESS indicates success. For an unknown or unsupported feature type, value is FEATURE\_NOT\_SUPPORTED. PARAM\_INVALID indicates an invalid parameter (feature\_type is negative).
- value: Feature support status. 1 indicates supported (FEATURE\_SUPPORTED), and 0 indicates not supported (FEATURE\_NOT\_SUPPORTED).

**Constraints**

- Module-level function that does not depend on a Hixl instance.
