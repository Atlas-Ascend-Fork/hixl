# 手册说明

本手册面向 HIXL 的使用者，按"先会用、再用好、最后会定位问题"的顺序组织。内容只介绍 HIXL 对外提供的能力、使用方法和基础原理，不涉及内部实现。

如果只想最快跑通一个样例，直接阅读[快速开始](../quick_start.md)，无需通读本手册。

## 适合谁阅读

| 你的角色 | 建议阅读顺序 |
| --- | --- |
| 第一次接触 HIXL，想先跑通一个例子 | [认识 HIXL](introduction.md) → [快速开始](../quick_start.md) |
| 要在自己的程序里直接调用 HIXL | [直接调用 HIXL](direct_usage.md) → [问题定位](troubleshooting.md) |
| 要在推理框架中使用 HIXL | [生态接入](ecosystem.md) → [问题定位](troubleshooting.md) |
| 负责部署上线和故障处理 | [快速开始](../quick_start.md) → [问题定位](troubleshooting.md) |
| 要分析性能、做调优 | [性能分析与调优](performance.md) → [附录](appendix.md) |

## 手册目录

| 章节 | 内容 |
| --- | --- |
| [认识 HIXL](introduction.md) | HIXL 是什么、解决什么问题、核心概念、支持范围与选型 |
| [直接调用 HIXL](direct_usage.md) | 内存申请与注册、建链、点对点传输和配置选择 |
| [生态接入](ecosystem.md) | Mooncake 部署模式、存算分离、vLLM-Ascend/SGLang 接入路线 |
| [FabricMem 模式](../FabricMem.md) | 超节点内统一编址高带宽模式的原理、依赖与启用 |
| [问题定位](troubleshooting.md) | 按层次排查环境、链路、建链、内存和传输问题 |
| [性能分析与调优](performance.md) | 内存类型与带宽、性能分析实战、基线、瓶颈和调优 |
| [附录](appendix.md) | 术语、环境变量、支持矩阵、默认值和样例索引 |

## 一个例子看懂 HIXL

假设机器 A 的显存里有一份数据，机器 B 想直接把这份数据读到自己的显存。使用 HIXL 时，双方先注册各自的内存并建立链路，然后由 B 发起一次 READ 操作。整个传输过程不需要 A 的 CPU 或业务代码参与，数据直接从 A 的显存到达 B 的显存，这就是 HIXL 提供的单边零拷贝传输能力。

```text
机器 A（数据所在端）                     机器 B（发起端）
  Device 内存  <======== READ ==========  Device 内存
  注册内存、等待建链                       注册内存、发起建链和传输
```

## 阅读约定

- 未特别说明时，命令在 HIXL 仓库根目录执行；章节内会注明需要切换目录的特殊情况。
- 代码片段参考仓库内 `examples/`，完整可执行版本以样例文件为准。
- 芯片型号、协议能力和接口约束以[接口文档](../api/cpp/HIXL-interface.md)为准，本手册只做使用层面的归纳。
- 示例中的 IP、端口、设备号均为占位值，实际使用时请替换为你的环境信息。
- 版本配套支持情况见[附录](appendix.md#版本配套支持情况)。

## 适用范围

本手册基于当前仓库的公开接口和样例整理，适用于 HIXL 本身以及仓库内提供的 Mooncake 对接样例。本手册不展开基于 HIXL 构建的上层组件，相关内容请阅读对应组件的文档。芯片、协议和版本能力会随产品变化，实际使用时以[接口文档](../api/cpp/HIXL-interface.md)和对应版本的发布说明为准。

## 相关资料

- [构建指导](../build.md)
- [快速开始](../quick_start.md)
- [C++ 接口](../api/cpp/README.md)
- [Python 接口](../api/python/README.md)
- [样例说明](../../../examples/README.md)
- [性能基准](../../../benchmarks/README.md)
- [HIXL 资料书架](../../../docs/README.md)
