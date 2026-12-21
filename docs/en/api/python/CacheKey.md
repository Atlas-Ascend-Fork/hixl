# CacheKey

<!-- md-trans-meta sourceCommit=97aa7b87bcc0c7eb3578001f7976ac1fcbe611b5 translatedAt=2026-12-07T10:25:29.571Z pushedAt=2026-12-18T03:40:57.982Z nl=2 -->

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

## Function Description

Constructs **CacheKey**, typically used as a parameter type in **CacheManager.allocate\_cache** and **pull\_cache**.

## Prototype

```python
__init__(*args, **kwargs)
```

## Parameters

| Parameter | Data Type | Value |
| --- | --- | --- |
| cluster_id | int | Remote cluster ID containing the cache. Required. |
| req_id | int | **req_id** associated with the cache. Required. |
| model_id | int | **model_id** associated with the cache. Default: 0. |
| prefix_id | int | Shared prefix ID associated with the cache. Default: 2^64 - 1. |

## Examples

```python
from llm_datadist import CacheKey
cache_key = CacheKey(0, 1, 0)
```

## Return Value

Returns a **CacheKey** instance on success.

Raises **TypeError** or **ValueError** for an incorrect input data type.

## Constraints

None
