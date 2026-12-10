# HIXL { .hixl-home-title }

**HIXL (Huawei Xfer Library)** is a unilateral communication library for Ascend clusters. It provides simple, reliable,
and efficient point-to-point data transfer through easy-to-use APIs, bridging multiple AI applications and transport
links. It can be used to build LLM prefill/decode (PD) disaggregation, RL post-training parameter switching, model
parameter caching, distributed memory pools, and many other scenarios.

![HIXL architecture](figures/architecture.png){ width=910 }

## Core capabilities

- **Unilateral zero-copy communication**: Once the local memory data is ready, remote registered memory is accessed
  directly through unilateral READ/WRITE operations. The peer does not need to execute any transport code, allowing
  communication and computation to overlap.
- **Hardware abstraction**: Native support for multiple high-speed interconnect protocols such as HCCS, RoCE, UBMEM, UB_CTP,
  UB_RTP, and UBoE, enabling seamless high-speed interconnection across Ascend device generations.
- **Multi-language interfaces**: C++ interfaces and Python interfaces based on pybind11.
- **Ecosystem integration**: Called by frameworks such as Mooncake, vLLM-Ascend, and SGLang as the underlying
  transport backend, serving KV Cache pooling and PD disaggregation scenarios.

## Getting started

| What do you want to do | Entry |
| --- | --- |
| Run the first sample quickly | [Quick Start](quick_start.md) |
| Build HIXL from source | [Quick Start: Build from Source](build.md) |
| Systematically learn HIXL concepts and usage | [User Manual: Understanding HIXL](manual/introduction.md) |
| Call HIXL directly in your own program | [User Manual: Calling HIXL Directly](manual/direct_usage.md) |
| Use HIXL in inference frameworks | [User Manual: Ecosystem Integration](manual/ecosystem.md) |
| Use FabricMem mode | [User Manual: FabricMem Mode](FabricMem.md) |
| Troubleshoot problems | [User Manual: Troubleshooting](manual/troubleshooting.md) |
| Analyze and tune performance | [User Manual: Performance Analysis and Tuning](manual/performance.md) |
| Query interface definitions | [API Reference: C++ API](api/cpp/README.md) / [Python API](api/python/README.md) |
| Contribute to the community | [Contribution Guide: pre-commit guide](contributions/precommit_guide.md) |

## Learn more

- [HIXL doc bookshelf](../../docs/README_en.md): technical articles, videos, and external resources
- [Sample guide](../../examples/README_en.md): C++/Python samples and third-party integration samples
- [Performance benchmarks](../../benchmarks/README_en.md): benchmark usage and performance data
