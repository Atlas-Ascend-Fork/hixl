# HIXL CS API Reference

<!-- md-trans-meta sourceCommit=658a3130a9854ad089a8f5397541c9650c31ba88 translatedAt=2026-12-18T03:43:15.905Z pushedAt=2026-12-18T08:43:28.402Z nl=2 -->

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

## HixlStatus and Return Codes

Return code types and constants of the API.

```cpp
typedef uint32_t HixlStatus;
static const uint32_t HIXL_SUCCESS = 0U;
static const uint32_t HIXL_PARAM_INVALID = 103900U;
static const uint32_t HIXL_TIMEOUT = 103901U;
static const uint32_t HIXL_FAILED = 503900U;
static const uint32_t HIXL_RESOURCE_EXHAUSTED = 203900U;
```

The specific error codes are described as follows.

| Enum Value | Meaning | Recoverable | Solution |
| --- | --- | --- | --- |
| HIXL_SUCCESS | Success | None | Not applicable. |
| HIXL_PARAM_INVALID | Invalid parameter | Yes | Troubleshoot the cause based on logs. |
| HIXL_TIMEOUT | Processing timeout | No | Preserve the site, obtain Host/Device logs, and back them up. |
| HIXL_FAILED | General failure | No | Preserve the site, obtain Host/Device logs, and back them up. |
| HIXL_RESOURCE_EXHAUSTED | Resource exhaustion (for example, the number of transfer task slots or concurrent TLS handshakes reaches the upper limit) | Yes | First call HixlCSClientQueryCompleteStatus to confirm the status of in-flight transfer tasks and release slots, then retry. When TLS handshakes are restricted, reduce the concurrency of link establishment. |

## Handle Types

Handle type definitions.

```cpp
typedef void *HixlServerHandle;
typedef void *HixlClientHandle;
typedef void *CompleteHandle;
typedef void *MemHandle;
```

## Structure Description

The following are the structure definitions used in the CS API.

### HixlServerConfig

Server configuration.

```cpp
struct HixlServerConfig {
  const char *global_resource_config = nullptr;
  uint8_t reserved[120] = {};
};
```

Field description:

| Field | Type | Description |
|---|---|---|
| global_resource_config | const char* | Global resource configuration, a JSON string, currently used to configure the Server-side communication resource parameters. NULL or an empty string can be passed in to indicate no configuration. |
| reserved | uint8_t[120] | HixlServerConfig configuration reserved field, for future use. The total size of the structure remains 128 bytes. |

### HixlClientConfig

Client configuration.

```cpp
struct HixlClientConfig {
  const char *global_resource_config = nullptr;
  uint8_t reserved[120] = {};
};
```

Field description:

| Field | Type | Description |
|---|---|---|
| global_resource_config | const char* | Global resource configuration, a JSON string, currently used to configure the Client-side communication resource parameters. NULL or an empty string can be passed in to indicate no configuration. |
| reserved | uint8_t[120] | HixlClientConfig configuration reserved field, for future use. The total size of the structure remains 128 bytes. |

### global_resource_config Configuration Description

Multiple HIXL CS objects in the same process must use consistent control-plane TLS configuration (including the TLS switch); otherwise, creation returns a parameter error. To change the configuration, destroy all related objects in the process first, and then recreate them. When used together with HIXL, ADXL, or LLM-DataDist, the preceding requirement also applies. When no `tls_config.*` field is configured, TLS is disabled.

The configuration items currently supported by the Server-side `global_resource_config` are as follows.

| Configuration Item | Type | Required | Description |
|---|---|---|---|
| comm_resource_config.listen_port | Integer | Optional | Configures the server-side communication resource listening port during CS link establishment. The value range is [1, 65535]. After the server configures this field, it returns this port in the response during the client link establishment endpoint matching phase. When not configured, the server keeps the original automatic query listening port logic. If the value is out of range, server creation fails and a parameter error is returned. |
| comm_resource_config.max_active_channels | Integer | Optional | Configures the number of simultaneously active transfer channels on the device side of the server. The value range is [1, 8192]. When not configured, the default value is **128**. Each active channel consumes 2 stream resources. The configured value must reserve margin based on the stream resource upper limit of the current card form and the number of streams already created in the service. For the stream resource upper limit of different card forms, see the CANN Runtime API [aclrtCreateStream](https://www.hiascend.com/document/detail/en/canncommercial/latest/API/runtimeapi/aclcppdevg_03_0066.html) documentation. If the value is less than 1, greater than 8192, or not a number, server creation fails and a parameter error is returned. |
| transfer_config.max_inflight_desc | Number or decimal numeric string | Optional | When the server is created, the kernel parameter shared cache pool is registered in advance based on this value. The value must be an integer multiple of 128 within [128, 42000000]. If it is not an integer multiple, Server creation fails and returns a parameter error. `-1` indicates disabled, and it is disabled by default. For the same device, the first effective configuration prevails. If a subsequent configuration is inconsistent with the effective value, the effective value is retained. |
| roce_config.hixl_backend | Boolean | Optional | Controls whether `roce:host` uses the HIXL native RDMA verbs implementation. The default value is **false** (HCOMM is used). If the value is not a boolean, a parameter error is returned during initialization. Both communication ends must be consistent and both be `roce:host`; otherwise, link establishment fails. |
| fabric_memory.max_capacity | Integer | Optional | UB_MEM virtual memory pool size, in TB. The value range is (0, 1024], and the default value is **32**. It takes effect only when the endpoint protocol created this time is UB_MEM. It must be configured before the first UB_MEM server or client is created in this process. If the value is out of range, creation fails and a parameter error is returned. On the A3 platform, when `fabric_memory.start_address` is not explicitly configured, the default is restricted to the safe window of [40 TB, 80 TB). If the capacity exceeds 40 TB, a parameter error is returned during initialization (when it is confirmed that the driver supports VA >= 80 TB, `fabric_memory.start_address` can be explicitly configured). If the default whole-block reservation fails and degrades to 2 TB segmented reservation, the upper limit of memory that can be continuously registered/applied for in a single block is 2 TB. |
| fabric_memory.start_address | Integer | Optional | UB_MEM virtual memory pool start address, in TB. The value range is [0, 1024], and the default value is **40**. It takes effect only when the endpoint protocol created this time is UB_MEM. It must be configured before the first UB_MEM server or client is created in this process. If the value is out of range, creation fails and a parameter error is returned. |
| fabric_memory.task_stream_num | Integer | Optional | Number of streams used by a single task. The value range is [1, 8]. CS parses and saves this field. If the value is out of range, creation fails and a parameter error is returned. When submitted through HIXL Engine, only 1 is supported when `fabric_memory.enable_aicpu_unfold` is **true**. |
| fabric_memory.enable_aicpu_unfold | Boolean | Optional | Whether the AI CPU unfolds UB_MEM. The default value is **true**. **true** indicates that the device-side AI CPU unfolds SDMA. **false** indicates that the host submits `aclrtMemcpyAsync` one by one on the device stream. If the value is not a boolean, creation fails and a parameter error is returned. |
| tls_config.cert_file | String | Required when TLS is enabled | Control-plane TCP TLS certificate file path. It must be configured in pairs with `tls_config.key_pem`. If not paired, creation fails and a parameter error is returned, and it will not degrade to plaintext. |
| tls_config.key_pem | String | Required when TLS is enabled | Control-plane TCP TLS private key PEM content. The maximum size of a single entry is 64 KB. It must be configured in pairs with `tls_config.cert_file`. If not paired or exceeding 64 KB, creation fails and a parameter error is returned, and it will not degrade to plaintext. |
| tls_config.ca_file | String | Required when TLS is enabled | CA file path used to verify the peer certificate. Required when TLS is enabled. |
| tls_config.ciphers | String | Optional | OpenSSL cipher suite, effective only for TLS 1.2. For example, `ECDHE-RSA-AES256-GCM-SHA384`. When the value is invalid, a parameter error is returned during creation. |

The configuration items currently supported by the Client-side `global_resource_config` are as follows.

| Configuration Item | Type | Required | Description |
|---|---|---|---|
| comm_resource_config.qos | Number | Optional | Configures the communication protocol qos. Currently only [0-7] is supported. |
| comm_resource_config.max_active_channels | Integer | Optional | Configures the number of simultaneously active transfer channels on the device side of the client. The value range is [1, 8192]. When not configured, the default value is **128**. Each active channel consumes 2 stream resources. The configured value must reserve margin based on the stream resource upper limit of the current card form and the number of streams already created in the business. For the stream resource upper limit of different card forms, see the CANN Runtime API [aclrtCreateStream](https://www.hiascend.com/document/detail/en/canncommercial/latest/API/runtimeapi/aclcppdevg_03_0066.html) documentation. If the value is less than 1, greater than 8192, or not a number, client creation fails and a parameter error is returned. |
| roce_config.hixl_backend | Boolean | Optional | Controls whether `roce:host` uses the HIXL native RDMA verbs implementation. The default value is **false** (HCOMM is used). If the value is not a boolean, a parameter error is returned during initialization. Both communication ends must be consistent and both be `roce:host`; otherwise, link establishment fails. |
| roce_config.retry_cnt | Number or decimal number string | Optional | RDMA retransmission count upper limit. The value range is [1, 7], and the default value is **7**. It has a higher priority than the environment variable `HCCL_RDMA_RETRY_CNT`. If the value is out of range or not an integer, a parameter error is returned during creation. |
| roce_config.timeout | Number or decimal number string | Optional | RDMA retransmission timeout exponent. The value range is [5, 20], and the default value is **20**. It has a higher priority than the environment variable `HCCL_RDMA_TIMEOUT`. If the value is out of range or not an integer, a parameter error is returned during creation. |
| transfer_config.max_transfer_count_per_batch | Number or decimal number string | Optional | Maximum number of buffers contained in a single internal transfer batch. When exceeded, automatic batching is performed in the original order. The default value is **1920**, and the default value for Host RoCE is **1022**, corresponding to the client SQ/SCQ default depth of 1024. The global value range is [1, 32766], and the range for HCCS and UB_MEM links is [1, 1920]. CANN 9.2.0 and later versions support this configuration. |
| transfer_config.max_inflight_desc | Number or decimal numeric string | Optional | Upper limit of the total number of descriptors allowed to be in flight simultaneously when transfer tasks are delivered. For the same device, the first effective configuration prevails. Disabled by default and enabled after configuration. The value must be an integer multiple of 128 within [128, 42000000]. If it is not an integer multiple, it is not rounded up and is processed as a parameter error. `-1` indicates disabled. Each 128 descriptors occupy one slot (about 3.2 KB), and each in-flight transfer occupies at least one slot, which is returned after the transfer is complete. For example, a value of 819200 (about 20 MB) supports about 6400 single-batch in-flight transfers. After it is enabled, `HIXL_RESOURCE_EXHAUSTED` is returned when the number of in-flight descriptors reaches the upper limit. The link remains connected, and retry can be performed after the in-flight transfers are complete. After it is enabled, the memory source occupied by the cache pool varies by product, as described below. |
| fabric_memory.max_capacity | Integer | Optional | UB_MEM virtual memory pool size, in TB. The value range is (0, 1024], and the default value is 32. It takes effect only when the endpoint protocol created this time is UB_MEM. It must be configured before the first UB_MEM server or client is created in this process. If the value is out of range, creation fails and a parameter error is returned. On the A3 platform, when `fabric_memory.start_address` is not explicitly configured, the default is restricted to the safe window of [40 TB, 80 TB). If the capacity exceeds 40 TB, initialization a parameter error is returned (when it is confirmed that the driver supports VA >= 80 TB, `fabric_memory.start_address` can be explicitly configured). If the default whole-block reservation fails and degrades to 2 TB segmented reservation, the upper limit of memory that can be continuously registered/allocated in a single block is 2 TB. |
| fabric_memory.start_address | Integer | Optional | UB_MEM virtual memory pool start address, in TB. The value range is [0, 1024], and the default value is **40**. It takes effect only when the endpoint protocol created this time is UB_MEM. It must be configured before the first UB_MEM server or client is created in this process. If the value is out of range, creation fails and a parameter error is returned. |
| fabric_memory.task_stream_num | Integer | Optional | Number of streams used by a single task. The value range is [1, 8]. CS parses and saves this field. If the value is out of range, creation fails and a parameter error is returned. When submitted through HIXL Engine, only 1 is supported when `fabric_memory.enable_aicpu_unfold` is **true**. |
| fabric_memory.enable_aicpu_unfold | Boolean | Optional | Whether the AI CPU unfolds UB_MEM. The default value is **true**. **true** indicates that the device-side AI CPU unfolds SDMA. **false** indicates that the host submits `aclrtMemcpyAsync` one by one on the device stream. If the value is not a boolean, creation fails and a parameter error is returned. |
| tls_config.cert_file | String | Required when TLS is enabled | Control-plane TCP TLS certificate file path. It must be configured in pairs with `tls_config.key_pem`. If not paired, creation fails and a parameter error is returned, and it will not degrade to plaintext. |
| tls_config.key_pem | String | Required when TLS is enabled | Control-plane TCP TLS private key PEM content. The maximum size of a single entry is 64 KB. It must be configured in pairs with `tls_config.cert_file`. If not paired or exceeding 64 KB, creation fails and a parameter error is returned, and it will not degrade to plaintext. |
| tls_config.ca_file | String | Required when TLS is enabled | CA file path used to verify the peer certificate. Required when TLS is enabled. |
| tls_config.ciphers | String | Optional | OpenSSL cipher suite, effective only for TLS 1.2. For example, `ECDHE-RSA-AES256-GCM-SHA384`. When the value is invalid, a parameter error is returned during creation. |

After `transfer_config.max_inflight_desc` is enabled, the source of the memory occupied by the cache pool varies by product:

<!-- npu="910b" id4 -->
- Atlas A2 products: occupy device memory
<!-- end id4 -->
<!-- npu="A3" id5 -->
- Atlas A3 products: occupy device memory
<!-- end id5 -->
<!-- npu="950" id6 -->
- Ascend 950PR & 950DT products: occupy device memory over a PCIe connection, and host memory in other cases
<!-- end id6 -->

Other models occupy host memory.

The asynchronous submission of native host RoCE submits all data WRs of this transfer before returning. When waiting for send queue space, the submitting thread is responsible for reclaiming CQEs (the upper limit of waiting for send queue space in a single asynchronous submission is consistent with the HCOMM host path, which is 20 minutes, and TIMEOUT is returned on timeout). When the completion status query is called, the query thread continues to advance the CQ, the default loopback flush for the local HBM target (each NIC and the target device share a pair of loopback QPs, and an 8-byte local flush is appended per target device before reading the completion flag), and the completion flag. Synchronous submission is advanced by the calling thread to completion or timeout.

Server configuration example:

```json
{
  "comm_resource_config.listen_port": 26666
}
```

Client configuration example:

```json
{
  "comm_resource_config.qos": 7,
  "transfer_config.max_transfer_count_per_batch": 1920
}
```

UB_MEM configuration example (available for both Server and Client, only supports Atlas A3 products and Ascend 950PR&950DT products):

```json
{
  "fabric_memory.max_capacity": 32,
  "fabric_memory.start_address": 40,
  "fabric_memory.task_stream_num": 1,
  "fabric_memory.enable_aicpu_unfold": true
}
```

### HixlClientDesc

Client description information.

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

Field description:

| Field | Type | Description |
|---|---|---|
| local_endpoint | const EndpointDesc* | Local endpoint description (for the definition, see <https://gitcode.com/cann/hcomm/blob/9.3.0/include/hcomm_res_defs.h>). |
| remote_endpoint | const EndpointDesc* | Remote endpoint description (for the definition, see <https://gitcode.com/cann/hcomm/blob/9.3.0/include/hcomm_res_defs.h>). |
| server_ip | const char* | Target server host IP. |
| server_port | uint32_t | Target server host port. The value range is [1, 65535]. |
| tc | uint8_t | Traffic class of the RDMA NIC. |
| sl | uint8_t | Service level of the RDMA NIC. |
| reserved | uint8_t[98] | HixlClientDesc configuration reserved field, for future use. The total size of the structure remains 128 bytes. |

### HixlServerDesc

Server description information.

```cpp
struct HixlServerDesc {
  const EndpointDesc *endpoint_list;
  const char *server_ip;
  uint32_t server_port;
  uint32_t endpoint_list_num;
  uint8_t reserved[104] = {};
};
```

Field description:

| Field | Type | Description |
|---|---|---|
| server_ip | const char* | Listening IP. |
| server_port | uint32_t | Listening port. The value range is [0, 65535], where **0** indicates that listening is not started. |
| endpoint_list | const EndpointDesc* | Endpoint description array pointer. For the endpoint description definition, see <https://gitcode.com/cann/hcomm/blob/9.3.0/include/hcomm_res_defs.h> |
| endpoint_list_num | uint32_t | Number of endpoints. |
| reserved | uint8_t[104] | HixlServerDesc configuration reserved field, for future use. The total size of the structure remains 128 bytes. |

### HixlOneSideOpDesc

One-sided operation description (used for batch put/get).

```cpp
struct HixlOneSideOpDesc {
  void *remote_buf;
  void *local_buf;
  uint64_t len;
};
```

Field description:

| Field | Type | Description |
|---|---|---|
| remote_buf | void* | Remote (server) data address. |
| local_buf | void* | Local (client) data address. |
| len | uint64_t | Transfer length (in bytes). |

Semantics of Put and Get for `HixlOneSideOpDesc`:

- **BatchPut (synchronous/asynchronous)**: Data is copied from `local_buf` to `remote_buf`, with a length of `len`.
- **BatchGet (synchronous/asynchronous)**: Data is copied from `remote_buf` to `local_buf`, with a length of `len`.

## Enum

Asynchronous task completion status definition:

```cpp
enum HixlCompleteStatus {
  HIXL_COMPLETE_STATUS_WAITING,
  HIXL_COMPLETE_STATUS_COMPLETED,
  HIXL_COMPLETE_STATUS_TIMEOUT,
  HIXL_COMPLETE_STATUS_FAILED
};

```

Description:
HIXL_COMPLETE_STATUS_TIMEOUT is currently a reserved field. HIXL_COMPLETE_STATUS_FAILED is returned when the transfer task fails. When this status is queried, the related resources will be automatically released, and querying again with the same complete_handle is not supported.

## API Description

Each API contains: function description, function prototype, parameter description, return value description, call example, and constraint description.

### HixlCSServerCreate

**Function description**

Creates and initializes a Server instance.

**Prototype**

```cpp
HixlStatus HixlCSServerCreate(const HixlServerDesc *server_desc,
                              const HixlServerConfig *config,
                              HixlServerHandle *server_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| server_desc | Input | Server description information, including the listening IP/port and the endpoint list. |
| config | Input | Server configuration. Passing in NULL is not supported. If you need to configure the communication resource listening port, fill in `HixlServerConfig.global_resource_config`. |
| server_handle | Output | Returns the created HixlServerHandle. |

**Return value**

- **HIXL_SUCCESS**: Success
- **HIXL_PARAM_INVALID**: Invalid parameter
- Other: Failure or error code (see constants).

**Constraints**

- If the endpoint of the local device is used, call "aclrtSetDevice" before calling this API.
- When the call fails, **server_handle** is not guaranteed to be valid.

### HixlCSServerRegMem

**Function description**

Registers shared memory on the server for access by the client.

**Prototype**

```cpp
HixlStatus HixlCSServerRegMem(HixlServerHandle server_handle,
                              const char *mem_tag,
                              const CommMem *mem,
                              MemHandle *mem_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| server_handle | Input | Server instance handle. |
| mem_tag | Input | Memory tag string used to identify this memory. Optional. Can be passed in as NULL. |
| mem | Input | Points to CommMem, which describes the memory location and size (for the definition, see <https://gitcode.com/cann/hcomm/blob/9.3.0/include/hcomm_res_defs.h>). |
| mem_handle | Output | Returned memory handle, used for subsequent unregistration. |

**Return value**

- **HIXL_SUCCESS**: Registration succeeded.
- **HIXL_PARAM_INVALID**: Parameter error.
- Other: Failure.

**Constraints**

- Before the client calls **HixlCSClientConnect** to establish a link with the local end, registration of all local memory must be completed.
- When using a host RoCE NIC, registering memory allocated by "aclrtMallocHost" is currently not supported. Use **malloc** or other methods instead.
- Use "aclrtMalloc" to allocate device memory to be registered.

### HixlCSServerListen

**Function description**

Starts Server listening to accept connections from the Client.

**Prototype**

```cpp
HixlStatus HixlCSServerListen(HixlServerHandle server_handle, uint32_t backlog);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| server_handle | Input | Server instance handle. |
| backlog | Input | Maximum length of the connection queue. |

**Return value**

- **HIXL_SUCCESS**: Success.
- **HIXL_PARAM_INVALID**: Parameter error.
- Other: Failure.

**Constraints**

Listening must be completed before the client calls **HixlCSClientConnect** to establish a link with the local end.
Calling this API again while the same server is already listening returns a failure, and the existing listening remains available.

### HixlCSServerUnregMem

**Function description**

Unregisters previously registered memory.

**Prototype**

```cpp
HixlStatus HixlCSServerUnregMem(HixlServerHandle server_handle, MemHandle mem_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| server_handle | Input | Server instance handle. |
| mem_handle | Input | Memory handle to unregister (returned by **HixlCSServerRegMem**). |

**Return value**

- **HIXL_SUCCESS**: Success.
- **HIXL_PARAM_INVALID**: Parameter error.
- Other: Failure.

**Constraints**

Unregister only after ensuring that the remote end no longer accesses this memory and that all clients linked with the current server have disconnected.

### HixlCSServerDestroy

**Function description**

Destroys the Server instance and releases related resources.

**Prototype**

```cpp
HixlStatus HixlCSServerDestroy(HixlServerHandle server_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| server_handle | Input | Server instance handle. |

**Return value**

- **HIXL_SUCCESS**: Success.
- **HIXL_PARAM_INVALID**: Parameter error.
- Other: Failure.

**Constraints**

- It must be used in pair with **HixlCSServerCreate**.
- It is recommended to disconnect the link and unregister the registered memory before calling **HixlCSServerDestroy**.
- The Server must wait until all clients complete disconnection before calling this API. If the Server exits early, errors occur during Client disconnection and data transfer.
- When a client needs to operate on Server-side addresses for remote read/write, the Server must wait until the Client completes the remote read/write before calling this API; otherwise, a failure occurs.
- This API cannot be called concurrently with other APIs.

### HixlCSClientCreate

**Function description**

Creates a client instance and initializes local resources.

**Prototype**

```cpp
HixlStatus HixlCSClientCreate(const HixlClientDesc *client_desc,
                              const HixlClientConfig *config,
                              HixlClientHandle *client_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_desc | Input | Client description, containing the server IP/port and endpoint. |
| config | Input | Client configuration. Passing in NULL is not supported. To configure communication resource parameters, fill in `HixlClientConfig.global_resource_config`. |
| client_handle | Output | Returns the created client handle. |

**Return value**

- **HIXL_SUCCESS**: success
- **HIXL_PARAM_INVALID**: parameter error
- Other: failure

**Constraints**

- If the endpoint of a local device is used, call "aclrtSetDevice" before calling this API.
- When the call fails, `client_handle` is not guaranteed to be valid.

### HixlCSClientConnect

**Function description**

Initiates synchronous link establishment with the Server (blocking until success or timeout).

**Prototype**

```cpp
HixlStatus HixlCSClientConnect(HixlClientHandle client_handle, uint32_t timeout_ms);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| timeout_ms | Input | Connection timeout duration (milliseconds). |

**Return value**

- **HIXL_SUCCESS**: connection success
- **HIXL_PARAM_INVALID**: parameter error
- **HIXL_TIMEOUT**: connection timeout
- Other: failure

**Constraints**

- Before calling this API to establish a link with the server, complete registration of all local memory.
- Before calling this API to establish a link with the server, ensure that the server is in listening state.
- When calling this API to establish a link, remote memory description information is automatically prefetched internally. If you need to re-obtain or refresh remote memory information, call the **HixlCSClientGetRemoteMem** API.

### HixlCSClientGetRemoteMem

**Function description**

Obtains the memory information registered by the server.

**Prototype**

```cpp
HixlStatus HixlCSClientGetRemoteMem(HixlClientHandle client_handle,
                                    CommMem **remote_mem_list,
                                    char ***mem_tag_list,
                                    uint32_t *list_num,
                                    uint32_t timeout_ms);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| remote_mem_list | Output | Pointer to the returned `CommMem` array. The memory lifecycle is managed internally by the API. Calling the API repeatedly will release the memory allocated last time. Copy to local memory as needed (for the definition, see <https://gitcode.com/cann/hcomm/blob/9.3.0/include/hcomm_res_defs.h>). |
| mem_tag_list | Output | String array, corresponding to the tag of each `CommMem`. The memory lifecycle is managed internally by the API. Calling the API repeatedly will release the memory allocated last time. Copy to local memory as needed. |
| list_num | Output | Length of the returned list. The memory lifecycle is managed internally by the API. Calling the API repeatedly will release the memory allocated last time. Copy to local memory as needed. |
| timeout_ms | Input | Request timeout duration (milliseconds). |

**Return value**

- **HIXL_SUCCESS**: success
- **HIXL_PARAM_INVALID**: parameter error
- Other: failure or timeout

**Constraints**

- The memory lifecycle of output parameters is managed internally by the API. Calling the API repeatedly will release the memory allocated last time. Copy to local memory as needed.
- When calling the **HixlCSClientConnect** API, remote memory description information is automatically prefetched. If you need to re-obtain or refresh remote memory information, call this API.

### HixlCSClientRegMem

**Function description**

Registers local memory on the client.

**Prototype**

```cpp
HixlStatus HixlCSClientRegMem(HixlClientHandle client_handle,
                              const char *mem_tag,
                              const CommMem *mem,
                              MemHandle *mem_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| mem_tag | Input | Memory tag string. |
| mem | Input | `CommMem` description. |
| mem_handle | Output | Returned memory handle. |

**Return value**

- **HIXL_SUCCESS**: success
- **HIXL_PARAM_INVALID**: parameter error
- Other: failure

**Constraints**

- Before calling **HixlCSClientConnect** to establish a link with the server, complete registration of all local memory.
- When using a host RoCE NIC, registering memory allocated by "aclrtMallocHost" is currently not supported. Use **malloc** or other methods instead.
- Use "aclrtMalloc" to allocate device memory for registration.

### HixlCSClientUnregMem

**Function description**

Unregisters the memory registered by the client.

**Prototype**

```cpp
HixlStatus HixlCSClientUnregMem(HixlClientHandle client_handle, MemHandle mem_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| mem_handle | Input | Memory handle to unregister. |

**Return value**

- **HIXL_SUCCESS**: Success
- **HIXL_PARAM_INVALID**: Parameter error
- Other: Failure

**Constraints**

Ensure that the local side no longer accesses the memory and that all links with the server are disconnected before unregistering.

### HixlCSClientBatchPutAsync

**Function description**

Asynchronously writes multiple groups of data to the server in a batch.

**Prototype**

```cpp
HixlStatus HixlCSClientBatchPutAsync(HixlClientHandle client_handle,
                                     uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list,
                                     CompleteHandle *complete_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| list_num | Input | Number of subtasks, which must be greater than 0. If it is 0, `HIXL_PARAM_INVALID` is returned. |
| desc_list | Input | Pointer to a `HixlOneSideOpDesc` array with a length of `list_num`. It must not be NULL when `list_num > 0`. Each entry is **local_buf → remote_buf**, and `len` is the number of bytes. |
| complete_handle | Output | Returned completion handle, used for asynchronous task status query. After a successful query, related resources will be automatically released. It must not be NULL. |

**Return value**

- **HIXL_SUCCESS**: Task submitted successfully (does not mean completion)
- **HIXL_PARAM_INVALID**: Parameter error
- **HIXL_RESOURCE_EXHAUSTED**: Concurrent task resource exhaustion. Call **HixlCSClientQueryCompleteStatus** to release completed tasks and retry.
- Other: Submission failed

**Constraints**

- A maximum of 4K concurrent transfer tasks not yet queried are supported (not the **list_num** upper limit of a single submission). Call the **HixlCSClientQueryCompleteStatus** API promptly after submitting the task to query task status and release resources.
- If any batch transfer returns `HIXL_FAILED` or `HIXL_TIMEOUT`, the current client will enter the failed state, and subsequent batch transfer APIs will directly return `HIXL_FAILED`. If you need to continue using it, please recreate the client.

### HixlCSClientBatchGetAsync

**Function description**

Asynchronously reads multiple groups of data from the server to the local side in a batch.

**Prototype**

```cpp
HixlStatus HixlCSClientBatchGetAsync(HixlClientHandle client_handle,
                                     uint32_t list_num,
                                     const HixlOneSideOpDesc *desc_list,
                                     CompleteHandle *complete_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| list_num | Input | Number of subtasks, which must be greater than 0. If it is 0, `HIXL_PARAM_INVALID` is returned. |
| desc_list | Input | Pointer to a `HixlOneSideOpDesc` array with a length of `list_num`. It must not be NULL when `list_num > 0`. Each entry is **remote_buf → local_buf**, and `len` is the number of bytes. |
| complete_handle | Output | Returned completion handle, used for asynchronous task status query. After a successful query, related resources will be automatically released. It must not be NULL. |

**Return value**

- **HIXL_SUCCESS**: Task submitted successfully (does not mean completion)
- **HIXL_PARAM_INVALID**: Parameter error
- **HIXL_RESOURCE_EXHAUSTED**: Concurrent task resource exhaustion. Call **HixlCSClientQueryCompleteStatus** to release completed tasks and retry.
- Other: Submission failed

**Constraints**

- A maximum of 4K concurrent transfer tasks not yet queried are supported (not the **list_num** upper limit of a single submission). Call the **HixlCSClientQueryCompleteStatus** API promptly after submitting the task to query task status and release resources.
- If any batch transfer returns `HIXL_FAILED` or `HIXL_TIMEOUT`, the current client will enter the failed state, and subsequent batch transfer APIs will directly return `HIXL_FAILED`. If you need to continue using it, please recreate the client.

### HixlCSClientBatchPutSync

**Function description**

Synchronously writes multiple groups of data to the server in a batch: blocks the current thread until the entire batch transfer completes, times out, or fails, and does not return `CompleteHandle`.

**Prototype**

```cpp
HixlStatus HixlCSClientBatchPutSync(HixlClientHandle client_handle,
                                    uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list,
                                    uint32_t timeout_ms);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle, which must not be NULL. |
| list_num | Input | Number of subtasks, which must be greater than 0. If it is 0, `HIXL_PARAM_INVALID` is returned. |
| desc_list | Input | `HixlOneSideOpDesc` array with a length of `list_num`. It must not be NULL when `list_num > 0`. The data direction is **local_buf (source) → remote_buf (target)**, and `len` is the number of bytes per transfer. |
| timeout_ms | Input | Total wait timeout for the entire batch of tasks (in milliseconds). `HIXL_TIMEOUT` is returned on timeout. The host end implements polling to wait for completion; the device end is the stream synchronization timeout budget. |

**Return value**

- **HIXL_SUCCESS**: The entire batch transfer has completed
- **HIXL_PARAM_INVALID**: Parameter error (for example, `list_num == 0`, invalid `desc_list`, or `client_handle` is NULL)
- **HIXL_TIMEOUT**: Not completed within `timeout_ms`
- Other: Transfer or internal error (see the log and the `HixlStatus` code)

**Constraints**

- Before calling, the link with the server must have been established (for example, through `HixlCSClientConnect`), and the addresses in `desc_list` must be valid one-sided access addresses that are registered or obtained through `HixlCSClientGetRemoteMem` or other means.
- Same as the asynchronous API, it is recommended to pay attention to limits such as the maximum concurrent subtask scale (see the asynchronous batch API description).

### HixlCSClientBatchGetSync

**Function description**

Synchronously reads multiple groups of data from the Server to the local side in batch: blocks the current thread until the entire batch transfer completes, times out, or fails, and does not return `CompleteHandle`.

**Prototype**

```cpp
HixlStatus HixlCSClientBatchGetSync(HixlClientHandle client_handle,
                                    uint32_t list_num,
                                    const HixlOneSideOpDesc *desc_list,
                                    uint32_t timeout_ms);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle, which must not be NULL. |
| list_num | Input | Number of subtasks, which must be greater than 0. If it is 0, `HIXL_PARAM_INVALID` is returned. |
| desc_list | Input | Array of `HixlOneSideOpDesc` with a length of `list_num`. It must not be NULL when `list_num > 0`. The data direction is **remote_buf (source) → local_buf (target)**, and `len` is the number of bytes per transfer. |
| timeout_ms | Input | Total wait timeout for the entire batch of tasks (in milliseconds). `HIXL_TIMEOUT` is returned on timeout. The host end implements polling to wait for completion; the device end is the stream synchronization timeout budget. |

**Return value**

- **HIXL_SUCCESS**: The entire batch transfer has completed.
- **HIXL_PARAM_INVALID**: Parameter error (for example, `list_num == 0`, invalid `desc_list`, or `client_handle` is NULL).
- **HIXL_TIMEOUT**: Not completed within `timeout_ms`.
- Other: Transfer or internal error (see the log and the `HixlStatus` code).

**Constraints**

- Before calling this API, the link with the server must have been established (for example, through `HixlCSClientConnect`), and the addresses in `desc_list` must be valid one-sided access addresses that have been registered or obtained through `HixlCSClientGetRemoteMem` or other means.
- Same as the asynchronous API, it is recommended to pay attention to limits such as the maximum concurrent subtask scale (see the asynchronous batch API description).

### HixlCSClientQueryCompleteStatus

**Function description**

Queries the completion status of an asynchronous batch task.

**Prototype**

```cpp
HixlStatus HixlCSClientQueryCompleteStatus(HixlClientHandle client_handle,
                                           CompleteHandle complete_handle,
                                           HixlCompleteStatus *complete_status);
```

**Parameter description**

| Parameter | Input/Output | Description |
| --- | --- | --- |
| client_handle | Input | Client handle. |
| complete_handle | Input | Handle of the task to be queried. |
| complete_status | Output | Returns the task status enumeration (see `HixlCompleteStatus`). |

**Return value**

- **HIXL_SUCCESS**: Query successful. The transfer status must be determined based on complete_status.
- **HIXL_PARAM_INVALID**: Parameter error.
- Other: Failure.

**Constraints**

- A maximum of 4K concurrent transfer tasks not yet queried are supported (not the **list_num** upper limit submitted in a single operation). Call the **HixlCSClientQueryCompleteStatus** API promptly after submitting the task to query the task status and release resources.
- After the transfer task status is queried as **HIXL_COMPLETE_STATUS_COMPLETED** or **HIXL_COMPLETE_STATUS_FAILED**, the related resources will be automatically released, and the same **complete_handle** cannot be used to query again.
- If the transfer task status is queried as **HIXL_COMPLETE_STATUS_WAITING**, the user must determine whether the current transfer task has timed out. If it has timed out, the transfer link can be re-established for retry, and the current abnormal link must be destroyed.

### HixlCSClientDestroy

**Function description**

Destroys the Client instance and releases resources.

**Prototype**

```cpp
HixlStatus HixlCSClientDestroy(HixlClientHandle client_handle);
```

**Parameter description**

| Parameter | Input/Output | Description |
|---|---:|---|
| client_handle | Input | Client handle. |

**Return value**

- **HIXL_SUCCESS**: success
- **HIXL_PARAM_INVALID**: parameter error
- Other: fail

**Constraints**

- This API must be used in pair with **HixlCSClientCreate**.
- It is recommended to disconnect the link and unregister the registered memory before calling **HixlCSClientDestroy**.
- This API cannot be called concurrently with other APIs.

## Usage Recommendations

1. Environment preparation: call `aclrtSetDevice(device_id)`.
2. Prepare the endpoint description (`EndpointDesc`).
3. Server process:

   - Construct `HixlServerDesc` and `HixlServerConfig`. If needed, specify the communication resource listening port or the number of simultaneously active transfer channels on the device side by configuring `comm_resource_config.listen_port` or `comm_resource_config.max_active_channels` in `HixlServerConfig.global_resource_config`.
   - Call `HixlCSServerCreate` to create `HixlServerHandle`.
   - Allocate and prepare `CommMem` (Host/Device memory) for the memory to be accessed by the remote end, call `HixlCSServerRegMem` to register it, and save the returned `MemHandle`.
   - Call `HixlCSServerListen` to start listening for connections.
   - Wait for the client to establish the link and initiate data transfer.
   - After the transfer is complete, call `HixlCSServerUnregMem` to unregister the memory and `HixlCSServerDestroy` to destroy the service.

4. Client process:

   - Construct `HixlClientDesc` and `HixlClientConfig`. If needed, specify QoS or the number of simultaneously active transfer channels on the device side by configuring `comm_resource_config.qos` or `comm_resource_config.max_active_channels` in `HixlClientConfig.global_resource_config`.
   - Call `HixlCSClientCreate` to create `HixlClientHandle`.
   - Prepare the local `CommMem` and register it through `HixlCSClientRegMem` (save the `MemHandle`).
   - Call `HixlCSClientConnect` to establish the link (blocking or waiting for timeout), ensuring that the server is in listening state.
   - Call `HixlCSClientGetRemoteMem` to obtain the memory registered by the server, thereby retrieving the remote address for subsequent operations.
   - Construct a set of `HixlOneSideOpDesc` (local/remote address, length), and choose one of the following:
     - Call `HixlCSClientBatchPutAsync` / `HixlCSClientBatchGetAsync` to submit asynchronous batch operations, and poll `HixlCSClientQueryCompleteStatus` until the status is `HIXL_COMPLETE_STATUS_COMPLETED`;
     - Or call `HixlCSClientBatchPutSync` / `HixlCSClientBatchGetSync` to synchronously complete the entire batch transfer (pass in the entire batch timeout duration `timeout_ms`).
   - After completion, read/verify the memory content on demand, and finally call `HixlCSClientUnregMem` to unregister the local memory and `HixlCSClientDestroy`.

## Example

The following provides a simplified code snippet of the process, showing the key steps and their order in the benchmark program (omitting detailed error handling and platform initialization code):

```c
// --- Server (pseudocode) ---
HixlServerHandle server = NULL;
HixlServerDesc sdesc = {};
HixlServerConfig sconfig = {};
sconfig.global_resource_config = "{\"comm_resource_config.listen_port\":26666}";
sdesc.endpoint_list = &endpoint;
sdesc.server_ip = "0.0.0.0";
sdesc.server_port = 12345;
sdesc.endpoint_list_num = 1;
HixlCSServerCreate(&sdesc, &sconfig, &server);

// Allocate and initialize the server memory (host or device).
CommMem server_mem = { .addr = server_buf, .size = size, .type = COMM_MEM_TYPE_DEVICE };
MemHandle server_mem_h = NULL;
HixlCSServerRegMem(server, "server_mem", &server_mem, &server_mem_h);

HixlCSServerListen(server, 1024);

// Wait for the client to initiate and complete the transfer (TCP signaling can be used for synchronization).

// Unregister and destroy.
HixlCSServerUnregMem(server, server_mem_h);
HixlCSServerDestroy(server);

// --- Client (pseudocode) ---
HixlClientHandle client = NULL;
HixlClientDesc cdesc = {};
cdesc.local_endpoint = &local_ep;
cdesc.remote_endpoint = &remote_ep;
cdesc.server_ip = "server.ip";
cdesc.server_port = 12345;
HixlClientConfig cconfig = {};
cconfig.global_resource_config = "{\"comm_resource_config.qos\":7}";
HixlCSClientCreate(&cdesc, &cconfig, &client);

// Allocate and register the local memory.
CommMem client_mem = { .addr = client_buf, .size = size, .type = COMM_MEM_TYPE_DEVICE };
MemHandle client_mem_h = NULL;
HixlCSClientRegMem(client, "client_mem", &client_mem, &client_mem_h);

// Establish the link.
HixlCSClientConnect(client, 5000);

// Obtain the remote memory address (through mem_tag).
CommMem *remote_list = NULL; char **tags = NULL; uint32_t num = 0;
HixlCSClientGetRemoteMem(client, &remote_list, &tags, &num, 2000);

// Construct the batch operation description, for example: loop over blocks with varying block size.
std::vector<HixlOneSideOpDesc> ops = ...; // Fill in local/remote addr and len.

// Method 1: asynchronous + polling for completion.
CompleteHandle ch;
HixlCSClientBatchPutAsync(client, ops.size(), ops.data(), &ch);
HixlCompleteStatus st;
do {
  HixlCSClientQueryCompleteStatus(client, ch, &st);
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
} while (st == HIXL_COMPLETE_STATUS_WAITING);

// Method 2: synchronous (returns HIXL_SUCCESS if the entire batch completes within the timeout).
// HixlCSClientBatchPutSync(client, ops.size(), ops.data(), 5000);

// Clean up.
HixlCSClientUnregMem(client, client_mem_h);
HixlCSClientDestroy(client);
```
