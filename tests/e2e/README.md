# HIXL E2E Smoke Tests

端到端冒烟测试套件，验证 HIXL 单边通信库在不同部署模式下的传输功能和数据完整性。

## 前置条件

- **硬件**: 至少 2 张可见 NPU 卡，具体产品支持取决于所选协议和测试场景；Atlas A2/A3 场景与 Ascend 950PR/Ascend 950DT 的 VMM 场景需满足各自的运行要求
- **驱动**: Ascend NPU Driver >= 25.5.0
- **CANN**: CANN >= 9.1.0
- **Python**: Python 3.10+
- **依赖包**:

  以下命令仅用于演示Python 3.11、CANN 9.1.0环境下的依赖安装方式。请根据实际使用的Python版本、CANN版本和CPU架构，参照[TorchNPU版本配套说明](https://gitcode.com/Ascend/pytorch/blob/master/COMPATIBILITY.md)选择兼容的PyTorch和TorchNPU版本，并替换示例命令中的版本号。

  ```bash
  pip install pytest
  pip3 install torch==2.10.0 --index-url https://download.pytorch.org/whl/cpu
  pip3 install torch-npu==2.10.0.post4
  ```

## 测试场景

### 1. Real-Real 模式 (`test_real_real.py`)

模拟两个独立的 RealClient（类似 vLLM 的 Prefill 和 Decode 节点）。

**测试用例**:
- `test_normal_full_flow_d2rd_batch_read_write`: D2D 跨设备批量读写
- `test_normal_full_flow_d2rh_batch_read_write`: D2RH 跨设备批量读写

**架构**（以 `ASCEND_RT_VISIBLE_DEVICES=0,1,2,3` 为例）:
```
Client 进程 (逻辑 [0,1] / 物理 [0,1])   Server 进程 (逻辑 [2,3] / 物理 [2,3])
├─ engine[0] (物理 0) ──────────────> engine[0] (物理 2)
└─ engine[1] (物理 1) ──────────────> engine[1] (物理 3)
```

**数据流**:
1. Client 填充 `0xDD`，Server 填充 `0xCC`
2. Client WRITE `0xDD` → Server
3. Client 清零本地内存
4. Client READ ← Server（期望 `0xDD`）

### 2. Standalone 同主机模式 (`test_standalone_same_host.py`)

模拟 Store Service + App 同主机部署。

**测试用例**:
- `test_normal_full_flow_same_host_d2rh_write`: D2RH 同主机写入

**架构**（以 `ASCEND_RT_VISIBLE_DEVICES=0,1,2,3` 为例）:
```
App 进程 (逻辑 [0,1] / 物理 [0,1])      Store 进程 (逻辑 [2,3] / 物理 [2,3])
├─ engine[0] (物理 0) ──────────────> engine[0] (物理 2)
└─ engine[1] (物理 1) ──────────────> engine[1] (物理 3)
                                      └─ 共享 host memory (base_addr)
```

**数据流**:
1. App 填充 `0xFF`
2. App[i] WRITE `0xFF` → Store host memory offset `i * MEM_SIZE`
3. App 清零本地内存
4. App[i] READ ← Store host memory offset `i * MEM_SIZE`（期望 `0xFF`）

### 3. Dummy-Real 共享内存模式 (`test_dummy_real_shared_mem.py`)

模拟 Mooncake dummy-real 部署模式，验证跨进程 device memory 共享。

**测试用例**:
- `test_normal_full_flow_d2rd_d2rh_read`: D2RD + D2RH 完整流程

**架构**（以 `ASCEND_RT_VISIBLE_DEVICES=0,1,2,3` 为例）:
```
Local Dummy (逻辑 [0,1] / 物理 [0,1])   Local Real (逻辑 [0,1] / 物理 [0,1])
├─ 分配 device memory                  ├─ 导入 IPC key
├─ 填充 0xAA                           ├─ 创建 engines
└─ 导出 IPC key                        └─ 注册 device + host memory
                                                │
                                                ▼
Remote Real (逻辑 [2,3] / 物理 [2,3])   Remote Dummy (逻辑 [2,3] / 物理 [2,3])
├─ 导入 IPC key                        ├─ 分配 device memory
├─ 创建 engines                        ├─ 填充 0xBB
├─ 注册 device + host memory           └─ 导出 IPC key
└─ 验证 D2RH WRITE 结果
```

**数据流**:
1. D2RD WRITE: Local device (0xAA) → Remote device
2. D2RD READ: Remote device → Local device（期望 0xAA）
3. D2RH WRITE: Local device (0xAA) → Remote host
4. D2RH READ: Remote host → Local device（期望 0xAA）

### 4. Dummy-Real VMM 共享内存模式 (`test_dummy_real_shared_mem_vmm.py`)

保留原 IPC 用例，另外通过 VMM 接口验证同卡跨进程共享内存后的跨卡通信。
该场景需要可导入的 pyACL（`import acl`），以及支持 VMM 分配、共享句柄导出/导入、映射和访问权限设置的 CANN 与驱动。
还需确认设备支持所选通信协议；通用前置条件中的版本要求不代表所有产品都支持该场景。

**测试用例**:

- `test_normal_full_flow_d2rd_d2rh_read`: 在一个测试函数中完成 D2RD WRITE、D2RD READ、D2RH WRITE 和 D2RH READ，因此全部通过时 pytest 显示 `1 passed`。

**四个进程的职责**:

- Local Dummy：分配 VMM device memory，填充 `0xAA`，导出共享句柄，并校验两次 READ 的结果。
- Local Real：在同卡其他进程中导入并映射 Local Dummy 的分配，注册内存、建链并发起传输。
- Remote Dummy：分配 VMM device memory，填充 `0xBB`，导出共享句柄，并校验 D2RD WRITE 的结果。
- Remote Real：在同卡其他进程中导入并映射 Remote Dummy 的分配，注册 device 和 host memory，并校验 D2RH WRITE 的结果。

所有进程继承同一组可见卡，再由 `get_device_lists()` 对半拆开。以 `ASCEND_RT_VISIBLE_DEVICES=6,7` 为例，Local 只用逻辑设备 0（物理卡 6），Remote 只用逻辑设备 1（物理卡 7），连接是 Local Real 的卡 6 → Remote Real 的卡 7。两张可见卡只有一条连接。
共享句柄的导入发生在同一物理卡的不同进程间，跨卡数据由 HIXL 传输。

**数据流与校验**:

1. D2RD WRITE：Local device 的 `0xAA` 写入 Remote device，Remote Dummy 校验。
2. Local Real 同步清零本地映射并确认零值，执行 D2RD READ，Local Dummy 校验读回 `0xAA`。
3. D2RH WRITE：Local device 的 `0xAA` 写入 Remote host，Remote Real 校验。
4. Local Real 再次同步清零并确认零值，执行 D2RH READ，Local Dummy 校验读回 `0xAA`。

父进程逐阶段接收校验结果，确认成功后才允许下一阶段继续。最终还会检查四个进程的退出状态和清理结果；校验失败、VMM 释放失败或缺少结果均使测试失败。

### 5. 大规模连接与重连 (`test_scale_reconnect.py`)

测试大规模多链路传输和设备抖动重连。

**测试用例**:
- `test_normal_flow_multi_links`: 多设备 × 250 链路/设备 批量传输
- `test_flapping_dev_reconnect`: 设备抖动场景下的重连能力

**架构**（以 `ASCEND_RT_VISIBLE_DEVICES=0,1,2,3` 为例）:
```
Client 进程 (逻辑 [0,1] / 物理 [0,1])   Server 进程 (逻辑 [2,3] / 物理 [2,3])
├─ engine[0] (物理 0) ──┐              ├─ engine[0] (物理 2)
│   ├─ link 0          │              │   ├─ link 0
│   └─ link 249        │              │   └─ link 249
└─ engine[1] (物理 1) ──┘              └─ engine[1] (物理 3)
```

### 6. A5 ub_ctp 冒烟 (`a5_ub_ctp_smoke.py`)

标卡冒烟环境尚不能自动生成 LocalCommRes。这个脚本只给 A5 pre-smoke 使用，`pytest tests/e2e` 不会收集它。

脚本在两张可见卡上串行执行 `ub_ctp:device` 的 D2rD WRITE 和 rD2D READ。传输大小为 4 MiB，按 64 KiB 切块。发起端是逻辑设备 0，目标端是逻辑设备 1。D2rD 要求目标端缓冲区全部为 `0xDD`，rD2D 要求发起端缓冲区全部为 `0xCC`。两个方向的进程不会重叠。

每张卡的 LocalCommRes 写在 `tests/e2e/a5_ub_ctp_smoke.py` 里。脚本用 `ASCEND_RT_VISIBLE_DEVICES` 把逻辑设备号映射到 user id，再通过 DCMI 查询 phyid，按 `phyid % 4` 选择 0 到 3 号卡的 device 侧 ub_ctp fullmesh。4 到 7 号卡复用同一组。初始化同时传入 `protocol_desc` 为 `ub_ctp:device`。

`ASCEND_RT_VISIBLE_DEVICES` 至少要有两个不同的十进制设备号。成功时脚本向 stdout 打印 `execute e2e success`。pre-smoke 要求用例退出码为 0，并在 `run_test.log` 中检索到这串输出。

```bash
export ASCEND_RT_VISIBLE_DEVICES=0,1
source /usr/local/Ascend/cann/set_env.sh
python3 tests/e2e/a5_ub_ctp_smoke.py
```

### 7. PD 分离冒烟 (`vllm-hixl_connector/`)

不由 `pytest tests/e2e` 收集。在宿主机执行 `run_hixl_connector_smoke.py`，于已有容器中拉起 Prefill 和 Decode，并检查 KV 传输。参数和恢复行为见该目录下的中英文 README。

### 8. 双向并发建链与断链 (`test_bidirectional_connect.py`)

验证同一对端点（`A <-> B`）在跨进程场景下的双向并发建链与反向并发建链/断链 churn 行为及数据完整性。A5 预冒烟脚本 `.gitcode/scripts/pre_smoke_a5.sh` 会在基础单向冒烟后以 `--protocol ub_ctp:device --a5-fullmesh --rounds 2 --churn-rounds 10 --base-port 47000` 自动执行该脚本。

**测试用例**:

- `test_bidirectional_connect_and_churn`: 双进程先执行 `--rounds` 轮 barrier 同步双向并发建链与双向 WRITE/READ 校验，再执行 `--churn-rounds` 轮反向并发建链/断链 churn 及收敛后双向 WRITE/READ 校验

**独立 CLI 示例**:

```bash
# A5 fullmesh ub_ctp 双向并发与断链验证
ASCEND_RT_VISIBLE_DEVICES=0,1 python3 tests/e2e/test_bidirectional_connect.py \
  --protocol ub_ctp:device --a5-fullmesh --rounds 2 --churn-rounds 10 --base-port 47000

# RoCE 双向并发与断链验证
ASCEND_RT_VISIBLE_DEVICES=0,1 python3 tests/e2e/test_bidirectional_connect.py \
  --protocol roce:device --rounds 3 --churn-rounds 10 --base-port 47000
```

## 运行测试

### 基本用法

```bash
# 设置环境变量
export ASCEND_RT_VISIBLE_DEVICES=0,1,2,3
source /usr/local/Ascend/cann/set_env.sh

# 运行所有测试
python3 -m pytest tests/e2e/ -v

# 运行单个测试文件
python3 -m pytest tests/e2e/test_real_real.py -v

# 显示详细输出（包括 print）
python3 -m pytest tests/e2e/test_real_real.py -v -s
```

### 环境变量

| 变量名 | 默认值 | 说明 |
|--------|--------|------|
| `ASCEND_RT_VISIBLE_DEVICES` | `0,1,2,3` | 可见的 NPU 设备列表 |
| `ASCEND_GLOBAL_RESOURCE_CONFIG` | 未配置，使用底层默认行为 | 完整 JSON 配置字符串，非空时由公共 `create_engine` 添加全局资源配置选项并原样传入，不进行协议合并。例如 `'{"comm_resource_config.protocol_desc":["ub_ctp:device"]}'` |
| `HIXL_E2E_MIN_NPU` | `2` | 最少需要的 NPU 数量 |
| `HIXL_E2E_LINKS_PER_DEV` | `250` | 每个设备的逻辑链路数（scale-reconnect） |
| `HIXL_E2E_TRANSFER_SIZE` | `4096` | 每个链路的传输大小（scale-reconnect） |
| `HIXL_E2E_REGISTER_SIZE` | `268435456` (256MB) | 注册的内存大小（scale-reconnect） |
| `HIXL_E2E_BIDIR_PROTOCOL` | 未配置（沿用平台默认或 `ASCEND_GLOBAL_RESOURCE_CONFIG`） | 双向并发建链测试协议（可选 `roce:device` / `ub_ctp:device` / `uboe:device` / `ub_rtp:device`） |
| `HIXL_E2E_BIDIR_ROUNDS` | `3` | 双向并发建链阶段的轮次（必须 ≥ 1） |
| `HIXL_E2E_BIDIR_CHURN_ROUNDS` | `10` | 反向并发建链/断链 churn 阶段的轮次（必须 ≥ 1） |
| `HIXL_E2E_BIDIR_BASE_PORT` | `47000` | 双向并发建链测试使用的控制面基准端口（范围 `[1, 65500]`） |
| `HIXL_E2E_A5_FULLMESH` | `0` | 设为 `1` 时复用 `a5_ub_ctp_smoke.py` 内置的 A5 `ub_ctp` fullmesh `LocalCommRes` |
| `HIXL_E2E_LOCAL_COMM_RES_A` | 空字符串 | 双向并发测试 Peer A 的自定义 `LocalCommRes` JSON 字符串或文件路径 |
| `HIXL_E2E_LOCAL_COMM_RES_B` | 空字符串 | 双向并发测试 Peer B 的自定义 `LocalCommRes` JSON 字符串或文件路径 |

未设置或设置为空字符串时，E2E 公共工具函数 `create_engine` 不传全局资源配置选项，由底层按设备平台、拓扑和能力处理默认通信资源，测试工具不指定默认协议列表。因此，未指定协议时不保证使用某一条通信路径；验证 VMM + Device UB 时，应按下方示例显式配置 `ub_ctp:device`。

显式传入 `options` 的用例使用其传入配置，不使用该环境变量覆盖。

### 示例

```bash
# 使用 4 张卡运行测试
export ASCEND_RT_VISIBLE_DEVICES=0,1,2,3
python3 -m pytest tests/e2e/ -v

# 在支持 VMM 和 Device UB 的环境中使用两张卡运行完整 VMM 用例
ASCEND_RT_VISIBLE_DEVICES=6,7 \
ASCEND_GLOBAL_RESOURCE_CONFIG='{"comm_resource_config.protocol_desc":["ub_ctp:device"]}' \
python3 -m pytest tests/e2e/test_dummy_real_shared_mem_vmm.py -v -s -rs

# 自定义链路参数
export HIXL_E2E_LINKS_PER_DEV=500
export HIXL_E2E_TRANSFER_SIZE=8192
python3 -m pytest tests/e2e/test_scale_reconnect.py -v

# 跳过 NPU 数量检查（调试用）
export HIXL_E2E_MIN_NPU=0
python3 -m pytest tests/e2e/test_real_real.py -v
```

## 测试架构

### 设备分配策略

使用 `get_device_lists()` 把 `ASCEND_RT_VISIBLE_DEVICES` 对半拆开。两个进程继承同一份可见列表，`set_device` 使用从 0 开始的逻辑 ID。以 `0,1,2,3` 为例：

- **Client/App/Local**: 逻辑卡 `[0, 1]`，物理卡 `[0, 1]`
- **Server/Store/Remote**: 逻辑卡 `[2, 3]`，物理卡 `[2, 3]`

`client[i]` 连接到 `server[i]`，两侧物理卡不相交。只在同一份列表里轮转时，两边仍会占用同一批物理卡，HCCL 会在同一张卡的 16666 端口上重复监听。

### 端口分配

使用 `get_port()` 生成唯一的监听端口：
```
BASE_PORT = 39000
port = BASE_PORT + scenario_idx * 100 + role_offset + dev_id + engine_offset
```

**示例**（SCENARIO_IDX=3, dev_id=0）:
- `server` → 39300
- `client` → 39400
- `server_fabric` → 39500
- `client_fabric` → 39600

### 内存管理

- **Device Memory**: 使用 `torch.zeros(..., device="npu")` 分配
- **Host Memory**: 使用 `torch.empty(...).pin_memory()` 分配页对齐内存
- **IPC 共享**: 使用 `acl.rt.ipc_mem_get_export_key` / `ipc_mem_import_by_key` 跨进程共享
- **VMM 共享**: VMM 用例按分配粒度对齐物理内存大小，为其保留 VA、建立映射并设置访问权限，通过可共享句柄在同卡其他进程中导入；注册和传输使用的有效数据大小仍为每块 64 KiB

### 资源清理顺序

1. **Client 端**: `disconnect` → `deregister` → `finalize`
2. **Server 端**: `deregister` → `finalize`

VMM 用例先停止 Local Real，再停止 Remote Real，最后通知两个 Dummy 释放资源。
Real 在解除注册并结束引擎后释放导入的 VMM 映射，Dummy 随后释放原始分配；每个 VMM 分配按解除映射 → 释放 VA → 释放物理内存句柄的顺序清理。

## 调试技巧

### 查看详细日志

```bash
# 启用 console logging
python3 -m pytest tests/e2e/test_real_real.py -v -s
```

### 检查 HIXL 日志

```bash
# 设置日志级别
export ASCEND_GLOBAL_LOG_LEVEL=1  # 0=DEBUG, 1=INFO, 2=WARNING, 3=ERROR

# 设置日志路径
export ASCEND_PROCESS_LOG_PATH=/tmp/hixl_logs
mkdir -p /tmp/hixl_logs

# 运行测试
python3 -m pytest tests/e2e/test_real_real.py -v

# 查看日志
ls /tmp/hixl_logs/plog-*.log
```

### 常见问题

**Q: 测试跳过，提示 "Need >= 2 NPUs"**
```bash
# 检查 NPU 数量
npu-smi info -l | grep "NPU"

# 设置环境变量覆盖
export HIXL_E2E_MIN_NPU=0
```

**Q: 连接超时**
```bash
# 检查端口是否被占用
netstat -tlnp | grep 39

# 增加超时时间（修改代码中的 CONNECT_TIMEOUT_MS）
```

**Q: 数据校验失败**
```bash
# 检查日志中的 WRITE/READ 返回值
# 确认设备分配是否正确（client[i] 和 server[i] 应在不同物理设备）
```

## 文件结构

```
tests/e2e/
├── __init__.py                      # 包初始化文件
├── conftest.py                      # pytest 配置和 fixtures
├── utils.py                         # 公共工具函数
├── test_real_real.py                # Real-Real 模式测试
├── test_standalone_same_host.py     # Standalone 同主机模式测试
├── test_dummy_real_shared_mem.py    # Dummy-Real 共享内存模式测试
├── test_dummy_real_shared_mem_vmm.py # Dummy-Real VMM 共享内存模式测试
├── test_scale_reconnect.py          # 大规模连接与重连测试
├── test_bidirectional_connect.py    # 双向并发建链与断链测试（支持 pytest 与 CLI / A5 pre-smoke）
├── a5_ub_ctp_smoke.py               # A5 ub_ctp 冒烟，不由 pytest 收集
├── vllm-hixl_connector/             # PD 分离冒烟，由 run_hixl_connector_smoke.py 启动
└── README.md                        # 本文档

pytest_e2e.ini                       # pytest e2e 配置文件（仓库根目录）
```

## 贡献指南

1. 新增测试用例应遵循现有模式
2. 使用 `logger.info(...)` 输出关键步骤日志
3. 使用 `result_queue` 传递 worker 结果
4. 确保资源清理顺序正确：`disconnect` → `deregister` → `finalize`
5. 运行 `ruff check` 和 `ruff format` 检查代码风格
