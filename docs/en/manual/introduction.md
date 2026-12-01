# Understanding HIXL

## What HIXL Is

HIXL (Huawei Xfer Library) is a unilateral communication library for Ascend clusters, providing simple, reliable, and efficient point-to-point data transfer. It bridges different AI applications and different transport links, allowing one process to directly read and write memory registered by another process.

In one sentence: HIXL makes transfers of the kind "the local side prepares the data, and the remote side needs no cooperating code" easy.

## What Problems It Solves

In large-model inference and training, data frequently needs to move across processes, cards, and machines:

- PD disaggregation: the KV Cache computed in the Prefill stage must be delivered to the Decode stage.
- Parameter switching: scenarios such as RL post-training need to synchronize model parameters between instances.
- Cache pooling: organize the memory of multiple machines into a distributed cache and read/write it on demand.
- Distributed memory pools: an upper-layer framework only has a local address and a remote address and needs an efficient underlying transfer channel.

What these scenarios have in common: large data volumes, latency sensitivity, and the desire to overlap transfer with computation. HIXL reduces intermediate copies through unilateral zero-copy transfer and provides multiple high-speed links to adapt to different hardware.

## Three Basic Concepts

### Unilateral Communication

Traditional collective communication usually requires both sides to participate simultaneously. Unilateral communication only requires the initiator to call the interface; the peer does not execute any transport code.

Take READ as an example: once the initiator knows the remote memory address, it directly reads the remote data into local memory. The peer's business threads can continue with other work.

Note that unilateral does not mean the peer needs no preparation at all. The peer still needs to initialize HIXL, register memory, and ensure the network is reachable.

### Zero Copy

Data goes from the source memory directly to the destination memory, without extra user-space relay buffers. This eliminates one or more memory copies and reduces bandwidth consumption and latency.

HIXL does not allocate business memory. The user or framework allocates memory first and then registers it with HIXL; HIXL accesses the registered memory directly during transfers. Whether a transfer is zero-copy depends on the memory type, the link, and the upper-layer framework implementation.

### Who Owns the Memory

HIXL only accesses registered memory by address and does not provide a global memory pool. Users or frameworks are responsible for allocating, registering, and freeing memory. For cross-process pooling, the memory pool is usually managed by an upper-layer component such as Mooncake Store, while HIXL handles transfers between pooled memory.

### Two Ways to Use HIXL

| Way | Target scenario | What you care about |
| --- | --- | --- |
| Call the HIXL Engine directly | You already have a local address and a remote address and only need point-to-point transfer | Memory registration, link establishment, READ/WRITE |
| Use HIXL through an ecosystem framework | You use Mooncake, vLLM-Ascend, SGLang, or similar frameworks | How the framework enables HIXL, and whether links and memory are ready |

If you only care about addresses and lengths, call the HIXL Engine directly. If you use an upper-layer framework, focus on confirming that the framework's HIXL backend configuration, transport links, and memory registration meet the requirements.

## How Data Flows

HIXL supports two transfer operations:

| Operation | Meaning | Initiator local memory | Peer memory |
| --- | --- | --- | --- |
| READ | Read from the remote side into the local side | Destination address | Source address |
| WRITE | Write from the local side to the remote side | Source address | Destination address |

Combined with memory types, common directions include:

| Abbreviation | Meaning |
| --- | --- |
| D2D | Device to Device |
| D2H | Device to Host |
| H2D | Host to Device |
| H2H | Host to Host |

Performance tests and documentation also use direction names containing `r`, such as `D2rD`, `rD2D`, `D2rH`, and `rH2D`. Here `r` stands for remote, and direction names describe "source → destination" from the initiator's point of view.

## Supported Links

HIXL hides underlying hardware differences and exposes a unified transfer interface upward. Common links include:

| Link | Description | Typical scenario |
| --- | --- | --- |
| HCCS | High-speed interconnect between Ascend chips | Inside a SuperPoD, multiple cards in one machine |
| RoCE | RDMA over converged Ethernet | Across machines and nodes |
| UB / UB_CTP / UB_RTP / UBoE | Links related to the new-generation SuperPoD and the unified bus | Ascend 950 series, SuperPoD |

Link capabilities are chip-dependent. Before use, confirm that your chip and link combination supports the target transfer direction. For details, see [Appendix: Protocol and Product Support Matrix](appendix.md#protocol-and-product-support-matrix).

A common misconception is "HCCS works as soon as CANN is installed". In fact, HCCS on A2 supports D2D only; directions such as D2H/H2D require links such as RoCE; Ascend 950PR&950DT does not support HCCS. Always refer to the product support information in the interface documentation.

## Supported Chips

HIXL mainly targets the following Ascend products:

- Atlas A2 training series and Atlas A2 inference series
- Atlas A3 training series and Atlas A3 inference series
- Ascend 950PR / Ascend 950DT series

Different products support different transfer directions, protocols, and features. For example, the FabricMem mode supports Atlas A3 series products and Ascend 950PR&950DT series products inside a SuperPoD, and has requirements on HDK, CANN, and LingQu versions. For the full version matrix, see [Appendix](appendix.md#version-compatibility).

## Relationship with Ecosystem Frameworks

HIXL can be called by upper-layer frameworks as the underlying transport backend:

- Mooncake: uses HIXL as one of the KV Cache transfer backends, enabled through build options.
- vLLM-Ascend and SGLang: call HIXL capabilities on the KV Cache transfer path.
- DeepLink and others: can also integrate HIXL directly.

When using these frameworks, you usually do not call HIXL interfaces directly, but you still need to understand HIXL's concepts of links, memory, and connection establishment to configure them correctly and locate problems.

## Selection Suggestions

| Your situation | Suggestion |
| --- | --- |
| Just need to move a block of memory with known addresses | Use the HIXL Engine with READ/WRITE |
| Building PD disaggregation and transferring KV Cache | Use Mooncake, vLLM-Ascend, or similar frameworks, which call HIXL for transfers |
| Using Mooncake for KV Cache pooling | Enable Mooncake's HIXL backend and configure it as described in the Mooncake documentation |
| Using vLLM-Ascend / SGLang | Enable HIXL through their KV transfer configuration, and pay attention to HIXL-side link and memory requirements |
| Chasing the highest bandwidth inside a SuperPoD | Evaluate the FabricMem mode (A3) or UB links (Ascend 950PR&950DT) |
| Across machines and nodes | Evaluate RoCE, and confirm network, TLS, and MTU configuration |

## Next Steps

- Want to run a sample first: [Quick Start](../quick_start.md)
- Want to call interfaces directly: [Calling HIXL Directly](direct_usage.md)
- Want to use HIXL in frameworks: [Ecosystem Integration](ecosystem.md)
