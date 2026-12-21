# HIXL Connector A2 Smoke Test

[简体中文](./README_hixl_connector_smoke.md)

This case starts real Prefill and Decode services in the existing `hixl_connector_test` container, sends one request, and checks that the request succeeds and that KV data is actually transferred. The P/D startup configuration is embedded in `vllm_hixl_smoke_container.py`; `P.txt` and `D.txt` are not required at runtime. It needs Docker on the A2 host, eight idle matching NPUs, and the model and network settings named by the script. The container also needs vLLM, vLLM Ascend, HIXL, and their dependencies.

## Run

The account that uses Docker on the A2 host must be allowed to operate the container. When the command is run from the HIXL repository, the default connector source is `src/experimental/python/vllm_hixl_connector` in that repository:

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --model-path /path/to/model \
  --host-ip "<host-ip>"
```

When the shell is already inside the target container, add `--inside` and the script does not call Docker. `--host-ip` is required and is the IPv4 address Prefill and Decode bind to. To start another container from the host, pass its name with `--container`; the default is `hixl_connector_test`.

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --inside \
  --model-path /path/to/model \
  --host-ip "<host-ip>"
```

From the repository root, `--connector-src` can point at another source directory:

```bash
python3 tests/e2e/vllm-hixl_connector/run_hixl_connector_smoke.py \
  --model-path /path/to/model \
  --host-ip "<host-ip>" \
  --connector-src /path/to/hixl/src/experimental/python/vllm_hixl_connector
```

If only the two Python files in this directory are copied to the host, run the copied entry script and pass the real source path with `--connector-src`.

Make sure the source tree is the version under test. `--startup-timeout` and `--request-timeout` are in seconds and default to 1200 and 300. `--artifacts-dir` sets the result directory on the host. The case starts a container that is not running, and leaves the container running when it finishes.

Before running, confirm:

- `--model-path` is a weight directory visible inside the container. Prefill and Decode load weights from this directory on every start. `--host-ip`, NIC `enp67s0f5`, and the eight devices match the target machine, and HTTP ports 8600 and 8700 plus the side-channel ports are free. The script does not stop other services that already hold those resources.
- `/vllm-workspace/vllm` and `/vllm-workspace/vllm-ascend` in the container are the intended versions. The script prints the vLLM and connector paths it actually imports.
- The container can write `/tmp` and the parent directory of the vLLM Ascend connector. The test temporarily replaces that connector. Do not run it in parallel with another job in the same container that depends on this directory.

The test checks the transfer parameters returned by Prefill, a non-empty Decode response, and a non-zero HIXL transfer record for the same request in the Decode log. Success prints `PASS`. Failure returns a non-zero status. Logs and results are copied to the host result directory, including `P.log`, `D.log`, and `result.json` on success.

On exit the case stops its own services and restores the original connector in the container. If restoration fails, the script keeps the in-container work directory, the original connector backup, and `/tmp/hixl-connector-smoke.lock`, and prints the backup location. Inspect and restore that state before removing the lock. If the host or the container is killed, automatic restoration may not run; inspect the container before the next run.

This is a link smoke test. It does not replace multi-model, multi-version, or numerical-accuracy testing.
