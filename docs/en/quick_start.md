# Quick Start

This guide uses the quick start sample shipped in the repository to walk you from environment checks to the first successful transfer. The sample is for function verification only; for production use, follow the complete workflow in [User Manual: Calling HIXL Directly](manual/direct_usage.md).

> **Note**: `hixl_example_quickstart` is a quick-start sample intended only to verify that the feature works. On failure paths, the sample exits the process immediately and does not perform resource cleanup such as memory deregistration, disconnect, or engine finalize; the success path disconnects and releases resources. For production use, refer to other samples and implement proper error handling and resource release.

## Prerequisites

- CANN is installed and the environment variables are configured.
- Two interconnected Ascend devices are available.
- The current quick start sample supports Atlas A2 training series, Atlas A2 inference series, Atlas A3 training series, and Atlas A3 inference series.
- For version requirements, see [Appendix](manual/appendix.md#version-compatibility).

## Step 1: Load the CANN Environment

Run the following command under the default installation path:

```bash
source /usr/local/Ascend/cann/set_env.sh
```

If CANN is installed in a custom path, replace the command with the actual `set_env.sh` path.

## Step 2: Check Device Connectivity

Before running the sample, use `npu-smi info` to confirm that the devices are visible, then confirm that the two cards can communicate with each other. The following commands come from the [sample guide](../../examples/README_en.md).

Query device IPs:

```bash
# Query RDMA NIC IPs (RoCE)
for i in {0..7}; do hccn_tool -i $i -ip -g; done

# Query vnic IPs (HCCS)
for i in {0..7}; do hccn_tool -i $i -vnic -g; done
```

Check whether the two cards can reach each other:

```bash
hccn_tool -i <device_a> -ping -g address <ip_address_b>
hccn_tool -i <device_b> -ping -g address <ip_address_a>
```

If `recv time out seq` is returned, the two cards are not connected; switch to other devices or troubleshoot the network first.

Check whether the TLS configuration is consistent:

```bash
for i in {0..7}; do hccn_tool -i $i -tls -g; done | grep switch
```

A link cannot be established between a TLS-enabled device and a TLS-disabled device. To unify the configuration, disable TLS:

```bash
for i in {0..7}; do hccn_tool -i $i -tls -s enable 0; done
```

Notes:

- A3 uses a dual-die-per-card architecture: device 0 and device 1 are two dies on the same card and are not interconnected by default; routes must be configured before use. When selecting devices, avoid two dies on the same card unless you plan to configure routing.
- In heterogeneous scenarios, the MTUs of both sides must be identical.
- If `hccn_tool` cannot be found in a container, the driver tools were usually not mapped when the container was created. You can symlink `/usr/local/Ascend/driver/tools/hccn_tool` to `/usr/bin/hccn_tool`, or add its directory to `PATH`.

## Step 3: Build the Samples

Run the following command in the repository root:

```bash
bash build.sh --examples
```

After the build, the C++ sample executables are located in `build/examples/cpp`. If the build fails, first confirm that the CANN environment is loaded and dependency versions meet the requirements, then check the build logs to locate the failing module. For the full build options (offline build, Debug/ASan, coverage, and more), see [Build from Source](build.md).

## Step 4: Run the Quick Start Sample

Open two terminals: start the server first, then the client.

Terminal 1 (server):

```bash
cd build/examples/cpp
./hixl_example_quickstart --role=server
```

Terminal 2 (client):

```bash
cd build/examples/cpp
./hixl_example_quickstart --role=client
```

`--device=<id>` specifies the device ID bound to the current process; when omitted, the sample uses its default value.

When the following logs appear in the client terminal, the READ transfer and data verification succeeded:

```text
[INFO] Got remote addr: 0x...
[INFO] TransferSync READ completed
[INFO] Verify success
```

## What the Sample Does

The source code of this sample is [examples/cpp/hixl_example_quickstart.cpp](../../examples/cpp/hixl_example_quickstart.cpp). It demonstrates the core HIXL workflow over the `hccs:device` link with minimal code:

1. Start a server process and a client process.
2. Each side initializes the HIXL engine, and allocates and registers memory on the Device.
3. The server completes local memory registration first, then passes the remote address to the client through a socket, so the address received by the client is already transferable.
4. The client issues a READ to pull the server's data into local memory.
5. The client verifies the received data on the spot, validating device-side data transfer and data consistency.
6. On success, disconnect, deregister memory, and finalize the engine after the transfer; on failure, exit immediately without the above cleanup.

The sample uses the following default parameters:

| Role | Device | HIXL address |
| --- | --- | --- |
| client | 0 | `127.0.0.1:16000` |
| server | 1 | `127.0.0.1:16001` |

If the default devices are unavailable in your environment, modify `kDeviceClient` and `kDeviceServer` in the sample source code and rebuild. Note in particular that the two devices used by the client and server must be interconnected. For more parameter descriptions and HIXL sample details, see [HIXL Samples](../../examples/cpp/README_en.md#2-hixl-samples).

## Step 5: Run the Python Sample (Optional)

In a Python environment, install the dependencies and `torch_npu` first, then run the HIXL D2D multi-process sample:

```bash
pip3 install -r requirements.txt
```

The sample must be executed in two terminals (server and client). Run the following commands in the `examples/python` directory; replace `protocol` with `hccs:device` or `roce:device` according to your environment:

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

When using RoCE, you usually also need to specify the local NIC through `GLOO_SOCKET_IFNAME`. For complete parameters and configuration, see the [Python sample guide](../../examples/python/README_en.md).

## Handling Common Failures

| Symptom | Check first |
| --- | --- |
| Device not found or initialization failed | Whether the CANN environment is sourced, whether the device is occupied |
| Connection timeout | Whether the two devices are interconnected, whether the IP/port is correct, whether a firewall exists |
| Transfer failed | Whether the memory is registered, whether the address and length are valid, whether the link supports the direction |
| Verification failed | Whether the data was written before the transfer, whether the addresses and lengths on both sides match |
| `hccn_tool` command not found | Whether the container maps the driver tools, whether `PATH` contains the tool directory |

For more troubleshooting methods, see [User Manual: Troubleshooting](manual/troubleshooting.md).

## Next Steps

- Understand the interface calling order: [Calling HIXL Directly](manual/direct_usage.md)
- Use HIXL in frameworks: [Ecosystem Integration](manual/ecosystem.md)
- Full build and local verification: [Build from Source](build.md)
