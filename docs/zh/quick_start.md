# 快速开始

本章用仓库自带的快速开始样例，带你从环境检查走到第一次成功传输。样例只用于验证功能，正式业务请参考[用户手册：直接调用 HIXL](manual/direct_usage.md)中的完整流程。

> **说明**：`hixl_example_quickstart` 为快速开始用例，仅用于验证功能是否可用。样例在失败路径上会直接退出进程，未做内存解注册、断链、引擎销毁等资源清理；成功路径会断链并释放资源。正式业务请参考其他样例完善异常处理与资源释放。

## 前提条件

- 已安装 CANN，并完成环境变量配置。
- 已准备两张互相连通的昇腾设备。
- 当前快速开始样例支持 Atlas A2 训练系列产品、Atlas A2 推理系列产品、Atlas A3 训练系列产品、Atlas A3 推理系列产品。
- 版本配套要求见[附录](manual/appendix.md#版本配套支持情况)。

## 步骤 1：加载 CANN 环境

默认安装路径下执行：

```bash
source /usr/local/Ascend/cann/set_env.sh
```

如果 CANN 安装在自定义路径，请替换为实际的 `set_env.sh` 路径。

## 步骤 2：检查设备连通性

在执行样例前，先用 `npu-smi info` 确认设备可见，再确认两张卡之间可以通信。以下命令来自[样例说明](../../examples/README.md)。

查询设备 IP：

```bash
# 查询 RDMA 网卡 IP（RoCE）
for i in {0..7}; do hccn_tool -i $i -ip -g; done

# 查询 vnic IP（HCCS）
for i in {0..7}; do hccn_tool -i $i -vnic -g; done
```

检查两张卡是否互通：

```bash
hccn_tool -i <device_a> -ping -g address <ip_address_b>
hccn_tool -i <device_b> -ping -g address <ip_address_a>
```

如果返回 `recv time out seq`，说明两张卡之间不连通，请更换设备或先排查网络。

检查 TLS 配置是否一致：

```bash
for i in {0..7}; do hccn_tool -i $i -tls -g; done | grep switch
```

TLS 使能和 TLS 不使能的设备之间无法建链。需要统一时，可以关闭 TLS：

```bash
for i in {0..7}; do hccn_tool -i $i -tls -s enable 0; done
```

注意：

- A3 是一卡双 die 架构，device 0 和 device 1 属于同一张卡的两个 die，二者默认不互通；如需使用需要先配通路由。选择 device 时，如果不打算配通路由，要避开同一张卡内的两个 die。
- 异构场景下，收发双方的 MTU 需要保持一致。
- 容器环境中如果找不到 `hccn_tool`，通常是创建容器时没有映射驱动工具。可以将 `/usr/local/Ascend/driver/tools/hccn_tool` 软链到 `/usr/bin/hccn_tool`，或将其所在目录加入 `PATH`。

## 步骤 3：编译样例

在仓库根目录执行：

```bash
bash build.sh --examples
```

编译完成后，C++ 样例可执行文件位于 `build/examples/cpp`。如果编译失败，先确认 CANN 环境已加载、依赖版本满足要求，再查看构建日志定位具体模块。完整构建选项（离线编译、Debug/ASan、覆盖率等）见[源码构建](build.md)。

## 步骤 4：运行快速开始样例

打开两个终端，先启动 server，再启动 client。

终端 1（server）：

```bash
cd build/examples/cpp
./hixl_example_quickstart --role=server
```

终端 2（client）：

```bash
cd build/examples/cpp
./hixl_example_quickstart --role=client
```

`--device=<id>` 用于指定当前进程绑定的 device id，省略时使用样例默认值。

client 终端出现以下日志，表示 READ 传输和数据校验成功：

```text
[INFO] Got remote addr: 0x...
[INFO] TransferSync READ completed
[INFO] Verify success
```

## 样例做了什么

该用例对应源码为[examples/cpp/hixl_example_quickstart.cpp](../../examples/cpp/hixl_example_quickstart.cpp)，以最短代码演示了 HIXL 在 `hccs:device` 链路下的核心流程：

1. 启动 server 和 client 两个进程。
2. 双方各自初始化 HIXL 引擎，并在 Device 上申请、注册内存。
3. server 先完成本端 RegisterMem，再通过 socket 把远端地址告诉 client，保证 client 拿到的地址已可传输。
4. client 发起 READ，把 server 的数据读到本地。
5. client 在本地校验读到的数据，验证 Device 侧数据传输和数据一致性。
6. 成功时传输完成后断链、解注册内存并销毁引擎；失败时直接退出，不做上述清理。

样例默认使用以下参数：

| 角色 | Device | HIXL 地址 |
| --- | --- | --- |
| client | 0 | `127.0.0.1:16000` |
| server | 1 | `127.0.0.1:16001` |

如果默认 device 在你的环境中不可用，可以修改样例源码中的 `kDeviceClient` 和 `kDeviceServer` 后重新编译。需要特别注意的是，client 和 server 使用的两个 device 必须互通。更多参数含义和 HIXL 样例说明，可参考[examples/cpp HIXL 样例](../../examples/cpp/README.md#2-hixl样例)。

## 步骤 5：运行 Python 样例（可选）

Python 环境下先安装依赖和 `torch_npu`，再运行 HIXL 的 D2D 多进程样例：

```bash
pip3 install -r requirements.txt
```

样例需要分别在 Server 和 Client 两个终端执行。以下命令在 `examples/python` 目录运行，`protocol` 可以按环境换成 `hccs:device` 或 `roce:device`：

```bash
# Server
export HCCL_INTRA_ROCE_ENABLE=1
python hixl/hixl_d2rd_multiproc_sample.py --role server --device 2 \
  --local-engine 10.10.10.1:16101 --protocol roce:device

# Client
export HCCL_INTRA_ROCE_ENABLE=1
python hixl/hixl_d2rd_multiproc_sample.py --role client --device 0 \
  --local-engine 10.10.10.0:16100 --remote-engine 10.10.10.1:16101 --protocol roce:device
```

使用 RoCE 时通常还需要通过 `GLOO_SOCKET_IFNAME` 指定本地网卡。完整参数和配置见 [Python 样例说明](../../examples/python/README.md)。

## 常见失败怎么处理

| 现象 | 优先检查 |
| --- | --- |
| 找不到设备或初始化失败 | CANN 环境是否已 source，device 是否被占用 |
| 建链超时 | 两个 device 是否互通，IP/端口是否正确，是否有防火墙 |
| 传输失败 | 内存是否已注册，地址和长度是否合法，链路是否支持该方向 |
| 校验失败 | 数据是否在传输前写入，两端地址和长度是否一致 |
| `hccn_tool` 命令不存在 | 容器是否映射驱动工具，`PATH` 是否包含工具目录 |

更多排查方法见[用户手册：问题定位](manual/troubleshooting.md)。

## 下一步

- 理解接口调用顺序：[直接调用 HIXL](manual/direct_usage.md)
- 在框架中使用 HIXL：[生态接入](manual/ecosystem.md)
- 完整构建与本地验证：[源码构建](build.md)
