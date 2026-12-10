# HIXL { .hixl-home-title }

**HIXL（Huawei Xfer Library）** 是面向昇腾集群的单边通信库，提供简单、可靠、高效的点对点数据传输能力，
并通过简易 API 开放给用户，在多 AI 应用和多传输链路之间建立了桥梁。可用于构建大模型 PD 分离、
RL 后训练参数切换、模型参数缓存、分布式内存池等多种业务场景。

![HIXL 架构](figures/architecture.png){ width=684 }

## 核心能力

- **单边零拷贝通信**：本地内存数据准备就绪后，通过单边 READ/WRITE 直接访问远端注册内存，
  对端无需执行任何传输代码，支持通信与计算重叠。
- **屏蔽硬件差异**：原生支持 HCCS、RoCE、UBMEM、UB_CTP、UB_RTP、UBoE 等多种高速互联协议，
  实现跨代际昇腾设备的无缝高速互联。
- **多语言接口**：提供 C++ 接口和基于 pybind11 的 Python 接口。
- **生态融合**：作为底层传输后端被 Mooncake、vLLM-Ascend、SGLang 等框架调用，
  服务 KV Cache 池化与 PD 分离场景。

## 从这里开始

| 你想做什么 | 入口 |
| --- | --- |
| 快速跑通第一个样例 | [快速开始](quick_start.md) |
| 从源码构建 HIXL | [快速开始：源码构建](build.md) |
| 系统性了解 HIXL 的概念与用法 | [用户手册：认识 HIXL](manual/introduction.md) |
| 在自己的程序中直接调用 HIXL | [用户手册：直接调用 HIXL](manual/direct_usage.md) |
| 在推理框架中使用 HIXL | [用户手册：生态接入](manual/ecosystem.md) |
| 使用 FabricMem 模式 | [用户手册：FabricMem 模式](FabricMem.md) |
| 排查问题 | [用户手册：问题定位](manual/troubleshooting.md) |
| 性能分析与调优 | [用户手册：性能分析与调优](manual/performance.md) |
| 查询接口定义 | [API 参考：C++ 接口](api/cpp/README.md) / [Python 接口](api/python/README.md) |
| 参与社区贡献 | [贡献指南：pre-commit 使用指导](contributions/precommit_guide.md) |

## 了解更多

- [HIXL 资料书架](../../docs/README.md)：技术文章、视频和外部资料
- [样例说明](../../examples/README.md)：C++/Python 样例与三方对接样例
- [性能基准](../../benchmarks/README.md)：Benchmark 使用方法与性能数据
