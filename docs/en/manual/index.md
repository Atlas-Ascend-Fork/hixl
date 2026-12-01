# About This Manual

This manual targets HIXL users and is organized in the order of "learn to use it first, then use it well, and finally learn to locate problems". It covers only the capabilities, usage methods, and basic principles that HIXL exposes to the outside; it does not cover internal implementation.

If you just want to get a sample running as fast as possible, read [Quick Start](../quick_start.md) directly instead of going through this manual.

## Who Should Read This Manual

| Your role | Suggested reading order |
| --- | --- |
| New to HIXL and want to run a sample first | [Understanding HIXL](introduction.md) → [Quick Start](../quick_start.md) |
| Want to call HIXL directly in your own program | [Calling HIXL Directly](direct_usage.md) → [Troubleshooting](troubleshooting.md) |
| Want to use HIXL in inference frameworks | [Ecosystem Integration](ecosystem.md) → [Troubleshooting](troubleshooting.md) |
| Responsible for deployment and fault handling | [Quick Start](../quick_start.md) → [Troubleshooting](troubleshooting.md) |
| Need to analyze and tune performance | [Performance Analysis and Tuning](performance.md) → [Appendix](appendix.md) |

## Manual Contents

| Chapter | Content |
| --- | --- |
| [Understanding HIXL](introduction.md) | What HIXL is, what problems it solves, core concepts, supported scope, and selection suggestions |
| [Calling HIXL Directly](direct_usage.md) | Memory allocation and registration, link establishment, point-to-point transfer, and configuration selection |
| [Ecosystem Integration](ecosystem.md) | Mooncake deployment modes, compute-storage disaggregation, and vLLM-Ascend/SGLang integration paths |
| [FabricMem Mode](../FabricMem.md) | Principles, dependencies, and enabling of the unified-addressing high-bandwidth mode inside a SuperPoD |
| [Troubleshooting](troubleshooting.md) | Layered troubleshooting of environment, link, connection, memory, and transfer problems |
| [Performance Analysis and Tuning](performance.md) | Memory types and bandwidth, performance analysis workflow, baselines, bottlenecks, and tuning |
| [Appendix](appendix.md) | Glossary, environment variables, support matrices, default values, and sample index |

## HIXL in One Example

Suppose machine A holds a block of data in its device memory, and machine B wants to read that data directly into its own device memory. With HIXL, both sides register their own memory and establish a link, and then B issues a READ operation. The whole transfer requires no involvement from A's CPU or business code, and the data goes directly from A's device memory to B's device memory. This is the unilateral zero-copy transfer capability HIXL provides.

```text
Machine A (data holder)                    Machine B (initiator)
  Device memory  <========= READ =========  Device memory
  Register memory, wait for the link        Register memory, establish the link, initiate the transfer
```

## Reading Conventions

- Unless otherwise stated, commands are executed in the HIXL repository root; cases that require switching directories are noted in the corresponding chapters.
- Code snippets are based on `examples/` in the repository; the complete executable versions in the sample files prevail.
- Chip models, protocol capabilities, and interface constraints are governed by the [interface documentation](../api/cpp/HIXL-interface.md); this manual only summarizes them at the usage level.
- IPs, ports, and device IDs in examples are placeholders; replace them with your actual environment information.
- For version compatibility, see [Appendix](appendix.md#version-compatibility).

## Scope

This manual is organized based on the public interfaces and samples of the current repository, and applies to HIXL itself and the Mooncake integration samples shipped in the repository. It does not cover upper-layer components built on HIXL; refer to the documentation of those components. Chip, protocol, and version capabilities change with product evolution; in actual use, the [interface documentation](../api/cpp/HIXL-interface.md) and the release notes of the corresponding version prevail.

## Related Resources

- [Build guide](../build.md)
- [Quick start](../quick_start.md)
- [C++ interfaces](../api/cpp/README.md)
- [Python interfaces](../api/python/README.md)
- [Sample guide](../../../examples/README_en.md)
- [Performance benchmarks](../../../benchmarks/README_en.md)
- [HIXL doc bookshelf](../../../docs/README_en.md)
