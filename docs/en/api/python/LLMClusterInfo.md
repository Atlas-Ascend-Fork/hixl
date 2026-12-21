# LLMClusterInfo

<!-- md-trans-meta sourceCommit=97aa7b87bcc0c7eb3578001f7976ac1fcbe611b5 translatedAt=2026-12-07T10:31:24.376Z pushedAt=2026-12-18T03:40:57.989Z nl=2 -->

## Applicable Products

<!-- npu="950" id1 -->
- Ascend 950PR&950DT products: Supported
<!-- end id1 -->
<!-- npu="A3" id2 -->
- Atlas A3 products: Supported
<!-- end id2 -->
<!-- npu="910b" id3 -->
- Atlas A2 products: Supported
<!-- end id3 -->
<!-- npu="910b" id4 -->
Note: For Atlas A2 products, only Atlas 800I A2 inference servers and A200I A2 Box heterogeneous components are supported.
<!-- end id4 -->

## LLMClusterInfo Constructor

**Function description**

Constructs **LLMClusterInfo**, a parameter type for **link\_clusters** and **unlink\_clusters**.

**Prototype**

```python
__init__()
```

**Parameters**

None

**Example**

```python
from llm_datadist import LLMClusterInfo
llm_cluster = LLMClusterInfo()
```

**Return value**

Returns an **LLMClusterInfo** instance.

**Constraints**

None

## remote\_cluster\_id

**Function description**

Sets the peer cluster ID.

**Prototype**

```python
remote_cluster_id(remote_cluster_id)
```

**Parameters**

| Parameter | Data Type | Value |
| --- | --- | --- |
| remote_cluster_id | int | Peer cluster ID. |

**Example**

```python
from llm_datadist import LLMClusterInfo

llm_cluster = LLMClusterInfo()
llm_cluster.remote_cluster_id = 1
```

**Return value**

Returns nothing on success.

Invalid parameters may raise **TypeError** or **ValueError**.

**Constraints**

None

## append\_local\_ip\_info

**Function description**

Adds local cluster IP information.

**Prototype**

```python
append_local_ip_info(self, ip: Union[str, int], port: int)
```

**Parameters**

| Parameter | Data Type | Value |
| --- | --- | --- |
| ip | Union[str, int] | Local cluster Host NIC IP address. |
| port | int | Local cluster Host NIC port. |

**Example**

```python
from llm_datadist import LLMClusterInfo

llm_cluster = LLMClusterInfo()
llm_cluster.append_local_ip_info("1.1.1.1", 10000)
```

**Return value**

Returns nothing on success.

Invalid parameters may raise **TypeError** or **ValueError**.

**Constraints**

None

## append\_remote\_ip\_info

**Function description**

Adds remote cluster IP information.

**Prototype**

```python
append_remote_ip_info(self, ip: Union[str, int], port: int)
```

**Parameters**

| Parameter | Data Type | Value |
| --- | --- | --- |
| ip | Union[str, int] | Host IP address. |
| port | int | Host port. |

**Example**

```python
from llm_datadist import LLMClusterInfo

llm_cluster = LLMClusterInfo()
llm_cluster.append_remote_ip_info("1.1.1.1", 10000)
```

**Return value**

Returns nothing on success.

Invalid parameters may raise **TypeError** or **ValueError**.

**Constraints**

None
