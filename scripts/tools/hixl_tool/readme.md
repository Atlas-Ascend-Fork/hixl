# hixl_tool 使用指南

[中文](./readme.md) | [English](./readme_en.md)

## 1. 概述

`hixl_tool` 是 HIXL 附带的命令行工具，用于辅助配置分布式 AI 场景下的网络通信资源。**本工具仅适用于 A5 机型环境**，不支持 A2/A3 等其他机型。工具提供两个子命令：

| 子命令 | 功能 | 默认产物 |
|--------|------|----------|
| `host_route`       | 导出本机 Host/CPU 与 NPU 的 EID 清单（可选离线导出；**该功能将在下个版本移除**） | `host_route.json` |
| `local_comm_res`   | 为每个 NPU 生成 LocalCommRes 配置文件 | `local_comm_res_<device_id>_<phy_id>.json` |

```
hixl_tool <subcommand> [options]
```

两个子命令均基于引擎自动生成能力，`route_data` 通过 **DSMI + urma_admin + DCMI** 自动采集，**不再依赖传统 `route.conf` 或 procfs**。

---

## 2. 编译与产物

### 2.1 环境依赖

使用 `host_route` / `local_comm_res` 前，请确认运行环境满足以下要求。**本工具仅适用于 A5 机型环境**，请勿在 A2/A3 等其他机型上使用。请使用**与当前 run 包版本一致的 HIXL 分支**进行编译，且 **hixl_tool 版本必须与 HIXL 版本匹配**（使用同一构建产物中的 `hixl_tool` 与 `libcann_hixl.so`，勿混用不同版本）。

| 依赖项 | 要求 | 查看方式 |
|--------|------|----------|
| 机型 | 仅支持 A5（Ascend 950） | 执行 `npu-smi info` 查看芯片型号（设备名含 Ascend950 即为 A5） |
| LCNE | 不低于 `LCNE: UBM_2.0.0.B011` | 前往 1213 前台执行 `dis startup` 查看 LCNE 版本信息 |
| HDK | 不低于 `25.1.RC1.B108` | 执行 `npu-smi info` 查看 HDK 版本信息 |
| HIXL | 使用与当前 run 包版本一致的 HIXL 分支进行编译 | 使用本仓库对应分支源码编译，保证工具与 `libcann_hixl.so` 来自同一版本 |

### 2.2 编译

前置条件：已安装 Ascend CANN Toolkit（>= 9.0.0）并已加载环境变量，完整构建步骤参考 [docs/zh/build.md](../../../docs/zh/build.md)。

```bash
# 加载 CANN 环境变量（未设置 ASCEND_HOME_PATH 时用默认路径）
source "${ASCEND_HOME_PATH:-/usr/local/Ascend/cann}/set_env.sh"

# 编译：--examples 会同时置位 ENABLE_HIXL_TOOL=ON，触发 hixl_tool 编译
bash build.sh --examples
```

- `hixl_tool` 源码位于 `scripts/tools/hixl_tool/`，由根目录 `CMakeLists.txt`（`ENABLE_HIXL_TOOL`，默认 OFF）与 `scripts/tools/hixl_tool/CMakeLists.txt` 构建。
- `build.sh --examples` 在编译 examples/benchmarks 的同时将 `ENABLE_HIXL_TOOL` 置为 `ON`；手工配置 CMake 时也可通过 `-D ENABLE_HIXL_TOOL=ON` 单独开启该工具编译。
- `hixl_tool` 仅生成编译产物，**不会**被打入 `cann-hixl_*.run` 安装包，请在构建目录直接使用或自行拷贝分发。

### 2.3 产物位置

| 产物 | 位置 |
|------|------|
| `hixl_tool` 可执行文件 | `build/scripts/tools/hixl_tool/hixl_tool` |
| 依赖库 `libcann_hixl.so` | `build/src/hixl/libcann_hixl.so` |

> 说明：以上均为仓库根目录下内部构建目录 `build/` 中的路径，而非安装目录 `build_out/`。

### 2.4 运行

`hixl_tool` 动态链接 `libcann_hixl.so`，运行前需确保该共享库可被加载，任选其一：

- 方式一（直接使用构建产物）：

  ```bash
  # 将 build/src/hixl 加入库搜索路径，避免运行时提示 libcann_hixl.so 找不到
  export LD_LIBRARY_PATH=${PWD}/build/src/hixl:${LD_LIBRARY_PATH}
  ./build/scripts/tools/hixl_tool/hixl_tool host_route --help
  ./build/scripts/tools/hixl_tool/hixl_tool local_comm_res --help
  ```

- 方式二（已安装匹配版本的 HIXL run 包）：`libcann_hixl.so` 随包安装在 CANN 的 lib64 目录，加载 CANN 环境变量后即可直接运行构建出的 `hixl_tool` 二进制。

查看子命令参数说明时，必须先写子命令再加 `--help`。直接执行 `./hixl_tool --help` 时，`--help` 会被当成未知子命令，无法识别：

```bash
./hixl_tool host_route --help
./hixl_tool local_comm_res --help
```

> 运行 `host_route` / `local_comm_res` 需要可访问 DAVINCI 设备；若以容器方式运行，还需保证拓扑目录可见（见 [5. 使用产物](#5-使用产物)）。

---

## 3. 工具一：host_route（EID 清单导出）

> **弃用预告**：`host_route` 子命令及其 `host_route.json` 生成功能将在下个版本移除。本版本暂保留相关实现，仅提前说明；请使用 `local_comm_res` 子命令生成通信资源配置。

### 3.1 用途

导出本机全部 NPU 的 Host/CPU 侧 EID（2 口 PG）与 NPU 侧 EID，写入 `host_route.json`，作为**可选的离线 EID 清单**。

> 说明：`local_comm_res` 已不再依赖本产物；本子命令仅作离线巡检/备案用途，并将在下个版本移除。

### 3.2 用法

```
hixl_tool host_route [--output <dir>] [--topo_file_path <path>]
```

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `--output <dir>` | 输出目录 | `/etc/` |
| `--topo_file_path <path>` | 硬件拓扑 JSON 文件路径，die 信息从该文件解析 | 按 mainboard_id 自动解析 |

### 3.3 产物格式

输出文件：`{output}/host_route.json`

```json
{
  "device_num": 8,
  "devices": [
    {
      "device_id": 0,
      "local_eid": "00000000000000000000000000mm00pg",
      "remote_eid": "00000000000000000000000000mm00np"
    }
  ]
}
```

字段说明：

- `device_num`：设备总数
- `devices[].device_id`：NPU 设备 ID
- `devices[].local_eid`：Host/CPU 侧 EID（2 口 PG）
- `devices[].remote_eid`：NPU 侧 EID

### 3.4 执行流程

1. 枚举本机全部 NPU（`aclrtGetDeviceCount` + `aclrtGetPhyDevIdByUserDevId`）
2. 取首个 NPU 的 `mainboard_id` 判断 Server/PoD 产品形态
3. 对每组 NPU 调用 `GenerateRouteDataViaDsmi` 生成 route_data
4. 序列化并写 `host_route.json`（文件权限 0600）

### 3.5 示例

```bash
# 默认输出到 /etc/host_route.json
./hixl_tool host_route

# 指定输出目录
./hixl_tool host_route --output /home/hixl
```

---

## 4. 工具二：local_comm_res（LocalCommRes 生成）

### 4.1 用途

为每个目标 NPU 生成 `LocalCommRes`（本地通信资源）JSON 文件。生成的产物可直接作为 HIXL API 的 `LocalCommRes` 选项值，或作为 Mooncake 的通信资源配置，供后续建链与传输使用。

### 4.2 用法

```
hixl_tool local_comm_res [options]
```

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `--topo_file_path <path>` | 硬件拓扑 JSON 文件路径（可选） | 缺省按 mainboard id 选默认 topo |
| `--comm_resource_config <json\|path>` | `comm_resource_config`内的字段，JSON对象字符串或JSON文件路径。例如`{"nic_topo_path":"/etc/hixl/nic_topo.json"}`。后续新增的通信资源字段也写在这个对象里 | 不配置 |
| `--device_id <id1,id2,...>` | 目标用户设备 ID，逗号分隔 | 自动识别全部设备 |
| `--protocol_desc <desc>` | 协议描述，`ub_ctp`或`protocol:placement`格式，逗号分隔 | ScaleOut 按 InterconType 自动选择 + `ub_ctp:device`，topo 有当前 NPU 的 `PCIE` 边时再生成 `pcie:device`。`HCCL_INTRA_ROCE_ENABLE=1`时只生成Host RoCE |
| `--output <dir>` | 输出目录 | `/etc/` |
| `--file_name_prefix <prefix>` | 输出文件名前缀 | `local_comm_res` |

缺省的 `--topo_file_path` 在 `/usr/local/Ascend/driver/topo/950/` 下按 mainboard id 选文件。mainboard id 为 `0x23`、`0x25`、`0x27`、`0x29`、`0x2B` 且 DCMI `super_pod_type` 为 3 时用 `atlas_850_2.json`，这五个 id 在 `super_pod_type` 不为 3 时用 `atlas_850_1.json`；其他形态按设计文档中的映射表选择。未配置 `--protocol_desc` 时按尽力而为处理：默认 topo 文件缺失或解析失败只记日志并继续生成 ScaleOut，跳过依赖 topo 的 UB CTP 和 PCIe；标卡仍输出固定模板。显式配置需要 topo 的 `--protocol_desc`（如 `ub_ctp` 或 `pcie:device`）时，默认 topo 文件不存在或解析失败则生成失败；这五个 id 上读取 `super_pod_type` 失败同样不回退到 `atlas_850_1.json`。`0x68` 对应 `atlas_350_1.json`，`0x6A` 对应 `atlas_350_2.json`，`0x6C` 对应 `atlas_350_3.json`。这三档是标卡：默认路径的 fullmesh 不从 topo 文件里取边，只有 `0x6C` 写出 3 条 device fullmesh，`0x68` 和 `0x6A` 暂不写 fullmesh。未显式请求 `pcie:device` 时，文件缺失仍可出固定 fullmesh。显式 `pcie:device` 时文件缺失则整次生成失败。用户传入 `--topo_file_path` 时不查 mainboard id 来选文件，也不套用标卡模板。

### 4.3 产物格式

每个 device 输出一个文件：`{output}/{prefix}_{device_id}_{phy_id}.json`

```json
{
  "version": "1.3",
  "net_instance_id": "superpod_1",
  "server_id": "8",
  "endpoint_list": [
    {
      "protocol": "uboe",
      "comm_id": "192.168.100.205",
      "placement": "device",
      "plane": "plane_pg_0",
      "net_instance_id": "superpod_1"
    },
    {
      "protocol": "ub_ctp",
      "comm_id": "00000000000000000000000000mm00e0",
      "placement": "device",
      "plane": "plane_pg_0",
      "net_instance_id": "superpod_1"
    },
    {
      "protocol": "ub_ctp",
      "comm_id": "00000000000000000000000000mm00e1",
      "placement": "host",
      "plane": "plane_pg_0",
      "net_instance_id": "superpod_1"
    }
  ]
}
```

字段说明：

- `version`：产物格式版本号（`1.3`）
- `net_instance_id`：网络实例 ID
- `server_id`：本机服务器标识。用户JSON顶层给了非空字符串时整份使用该值。未提供时：普通机型（包括device-only）写本机主机IP；`atlas_850_2.json` 的device边写十进制 `super_pod_id`，存在host边时host边和顶层写本机主机IP；标卡（`0x68` / `0x6A` / `0x6C`）写物理网卡IP。不再使用ACL `SUPER_POD_SERVER_ID`，也不再拼接两个host 8口PG EID。边级 `server_id` 仅在边值与顶层不同时输出（例如FM16的D2D边）。
- `endpoint_list`：端点列表
  - `protocol`：协议类型（`ub_ctp` / `uboe` / `ub_rtp` / `pcie` / `roce` / `ubmem`）
  - `comm_id`：通信标识（EID 或 IP）
  - `placement`：位置（`device` / `host`）
  - `plane`：平面（`plane_pg_0` / `plane_pg_1`）
  - `net_instance_id`：所属网络实例
  - `dst_eid`：可选。Server和PoD的D2D fullmesh统一写成 `npu:<对端号>`，不再写对端端口EID；普通topo写对端物理号，`atlas_850_2.json` 写对端拓扑号（0到15）。只接受规范十进制且不允许前导0（0本身除外）；手动填写非法值返回PARAM_INVALID。用户自己提供的标准EID文件仍按 `comm_id == 对端 dst_eid` 的旧规则匹配。
  - `server_id`：可选。仅在边级值与顶层不同时输出。
- `local_id`：可选，顶层只写一次。普通机为物理号，`atlas_850_2.json` 为拓扑号；加载时应用到该文件所有设备边，缺失才补本机物理号。边级不再输出 `device_info`。

### 4.4 `--protocol_desc` 可取值

格式为 `ub_ctp` 或 `protocol:placement`，多个用英文逗号 `,` 分隔：

| 取值 | 含义 |
|------|------|
| `ub_ctp` | 生成device和host侧ub_ctp端点，使用纯URMA流程 |
| `ub_ctp:device` | 生成 device 侧 ub_ctp 端点 |
| `ub_ctp:host` | 生成 host 侧 ub_ctp 端点 |
| `uboe:device` | 生成 UBoE ScaleOut 端点 |
| `ub_rtp:device` | 生成 UB_RTP（UBG）ScaleOut 端点 |
| `roce:host` | 生成Host RoCE端点。失败则该设备生成失败 |
| `pcie:device` | 生成 PCIe device 端点。必须写全 `pcie:device`，不支持 `pcie` 简写或 `pcie:host`。topo 中当前 NPU 没有 `PCIE` 边时不生成 |
| `ubmem` | 生成 ubmem device 端点（`comm_id` 为物理设备号），可与其他协议同时配置 |

> 生成 Host 侧 `ub_ctp` 端点使用 `ub_ctp:host`：单独配置时只保留 Host 侧；配置 `ub_ctp:device,ub_ctp:host` 或简写 `ub_ctp` 时同时生成 Device 和 Host 两侧。

约束：

- `uboe` 与 `ub_rtp` **互斥**，不能同时出现
- `uboe` / `ub_rtp` 仅支持 `device` placement
- 不传 `--protocol_desc` 且未设置 `HCCL_INTRA_ROCE_ENABLE` 时：ScaleOut 按 `InterconType` 自动选择 + 生成 `ub_ctp:device`，topo 有当前 NPU 的 `PCIE` 边时再生成 `pcie:device`
- 设置 `HCCL_INTRA_ROCE_ENABLE=1` 时：只生成 Host RoCE（`roce:host`），`--protocol_desc` 中的其它协议不生效
- `ub_ctp:device,ub_ctp:host`与`ub_ctp`等价，均生成Device+Host资源并使用纯URMA流程
- 单独配置`ub_ctp:host`时，仅保留Host侧ub_ctp端点
- 同时配置`ub_ctp`和其他ub_ctp placement时按集合处理，`ub_ctp`仍包含Device+Host资源

### 4.5示例

```bash
# 全部设备，auto 模式（ScaleOut 按 InterconType + ub_ctp:device）
./hixl_tool local_comm_res --output /home/hixl

# 仅生成 host 侧 ub_ctp 端点
./hixl_tool local_comm_res \
  --output /home/hixl \
  --device_id 0 \
  --protocol_desc ub_ctp:host

# 指定设备 + 显式协议：ub_rtp ScaleOut + device/host侧ub_ctp纯URMA（也可用ub_ctp简写）
./hixl_tool local_comm_res \
  --output /home/hixl \
  --device_id 0,1 \
  --protocol_desc ub_rtp:device,ub_ctp:device,ub_ctp:host

# 指定拓扑文件
./hixl_tool local_comm_res \
  --topo_file_path /usr/local/Ascend/driver/topo/950/atlas_950_1.json \
  --output /home/hixl \
  --protocol_desc uboe:device,ub_ctp:device

# Host RoCE+网卡拓扑
./hixl_tool local_comm_res \
  --protocol_desc roce:host \
  --comm_resource_config '{"nic_topo_path":"/etc/hixl/nic_topo.json"}' \
  --device_id 0 \
  --output /home/hixl
```

---

## 5. 使用产物

生成的 `LocalCommRes` JSON 文件可用于：

1. **HIXL API**：将 JSON 内容直接作为 `LocalCommRes` 选项值传入（`OPTION_LOCAL_COMM_RES`）
2. **Mooncake**：将生成的文件路径配置为 Mooncake 通信资源的 LocalCommRes 来源
3. **离线导出的 host_route.json**：作为 EID 清单备案参考

> 容器场景需保证拓扑目录映射：`/usr/local/Ascend/driver/topo/950/`
