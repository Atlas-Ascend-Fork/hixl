# HIXL Connector A2 冒烟测试

[English](./README_hixl_connector_smoke_en.md)

此用例在已有的 `hixl_connector_test` 容器内启动真实的 Prefill、Decode 服务，发送一次请求，并检查请求成功和实际 KV 传输。P/D 启动配置已写入 `vllm_hixl_smoke_container.py`，运行时无需 `P.txt` 和 `D.txt`。它需要 A2 宿主机上可用的 Docker、8 张空闲的对应 NPU、脚本中指定的模型和网络配置。容器内还需安装 vLLM、vLLM Ascend、HIXL 及各自依赖。

## 运行

在 A2 宿主机上使用 Docker 的账号须有权限操作该容器。从 HIXL 仓库运行时，默认使用仓库内的 `src/experimental/python/vllm_hixl_connector`：

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --model-path /path/to/model \
  --host-ip "<host-ip>"
```

已经在目标容器内时，加上 `--inside`，脚本不再调用 Docker。`--host-ip` 必须传入，作为 P/D 绑定的 IPv4 地址。从宿主机启动其他容器时用 `--container` 指定容器名，默认 `hixl_connector_test`。

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --inside \
  --model-path /path/to/model \
  --host-ip "<host-ip>"
```

在仓库根目录运行时，也可以通过 `--connector-src` 指定其他源码目录：

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --model-path /path/to/model \
  --host-ip "<host-ip>" \
  --connector-src /path/to/hixl/src/experimental/python/vllm_hixl_connector
```

若只复制本目录的两个 Python 文件到宿主机，需运行复制后的入口脚本，并通过 `--connector-src` 指定实际源码路径。

请确保源码是需要验证的版本。可使用 `--startup-timeout` 和 `--request-timeout` 调整秒数，默认分别为 1200、300 秒；`--artifacts-dir` 可指定宿主机结果目录。用例会启动未运行的容器，并在结束后保持容器运行。

运行前请确认：

- `--model-path` 指向容器内可见的权重目录。P/D 每次启动都会从这个目录加载权重。`--host-ip`、网卡 `enp67s0f5` 和 8 张卡与目标环境一致，HTTP 端口 8600、8700 及两侧通信端口可用；脚本不会停止占用资源的现有服务。
- 容器中的 `/vllm-workspace/vllm` 和 `/vllm-workspace/vllm-ascend` 是目标版本；脚本会输出实际导入的 vLLM 和 connector 路径。
- 容器内可写入 `/tmp` 和 vLLM Ascend 的 connector 父目录。测试会暂时替换其中的 connector；请勿在该容器有其他依赖此目录的任务时并行运行。

测试会检查 Prefill 返回的传输参数，Decode 返回非空文本，并在 Decode 日志中匹配同一请求的非零字节 HIXL 传输记录。成功时输出 `PASS`；失败时返回非零状态。日志及结果复制到宿主机结果目录，包括 `P.log`、`D.log` 和成功时的 `result.json`。

退出时会停止本用例的服务，并恢复容器中原有 connector。恢复失败时，脚本保留容器内工作目录、原 connector 备份和 `/tmp/hixl-connector-smoke.lock`，并输出备份位置；应先检查并恢复现场，再处理锁文件。若宿主机或容器被强制终止，自动恢复可能无法执行，也应先检查现场。

这是一次链路冒烟测试，不能代替多模型、多版本或数据精度测试。
