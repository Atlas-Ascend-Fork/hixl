/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

/**
 * @file local_comm_res_generator_v1.h
 * @brief LocalCommRes generator header
 *
 * Generates local communication resource info during HIXL initialization.
 * Supports Mesh and CLOS layer EID/port collection.
 *
 * DCMI APIs are loaded from libdcmi.so via dlopen to avoid a direct dependency on hal.h.
 */

#ifndef CANN_HIXL_SRC_HIXL_ENGINE_HIXL_LOCAL_COMM_RES_TOOL_H
#define CANN_HIXL_SRC_HIXL_ENGINE_HIXL_LOCAL_COMM_RES_TOOL_H

#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <set>

// Data structures from rootinfo_builder
#include "rootinfo_builder_generator_v1.h"
// EndpointConfig definition
#include "common/hixl_inner_types.h"

namespace hixl {

enum class LocalCommResGenerateMode {
  kDeviceOnly,
  kDeviceAndHost,
};

// ============ Endpoint config ============
// EndpointConfig is provided by hixl_inner_types.h

/**
 * @brief LocalCommRes structure (replaces JSON output)
 */
struct LocalCommRes {
  std::string version;                        // Version string, default "1.3"
  std::string net_instance_id;                // Network instance ID
  std::string server_id;                      // Server ID used for UB matching
  int32_t local_id = -1;                      // Local NPU id for all device edges; -1 means unset
  std::vector<EndpointConfig> endpoint_list;  // Endpoint list
  // True when endpoint_list came from the standard-card template. Those edges are not filtered.
  bool std_card_template = false;
};

// ============ Topology data ============

/**
 * @brief Topology link
 */
struct TopoLink {
  int32_t net_layer = 0;                   // Optional; mesh/CLOS use topo_type, CLOS picks the min net_layer group
  std::string link_type;                   // Link type: PEER2PEER, PEER2NET
  std::string topo_type;                   // Topology type: 1DMESH (mesh), CLOS
  int32_t local_a = 0;                     // Local node A
  int32_t local_b = 0;                     // Local node B
  int32_t remote_a = -1;                   // Remote node A
  int32_t remote_b = -1;                   // Remote node B
  std::vector<std::string> local_a_ports;  // Local A ports (serial-port ids such as "die_id/port")
  std::vector<std::string> local_b_ports;  // Local B ports
  std::vector<std::string> protocols;      // Edge protocols, for example UB_CTP or PCIE
  bool local_a_present = false;            // local_a was present in the topo edge
  bool local_b_present = false;            // local_b was present in the topo edge
};

struct TopoData {
  std::vector<TopoLink> links;
  std::string path;            // Canonical path of the file that produced links. Empty means not parsed.
  uint32_t mainboard_id = 0U;  // Filled by AutoGen after a successful parse. ParseTopoFile does not set it.
  bool is_fm16 = false;        // True only when the topo file name is atlas_850_2.json.
};

// One SPOD_INFO read supplies super_pod_type, server_index, and super_pod_id for a generation.
struct Fm16SpodSnapshot {
  bool loaded = false;
  uint32_t logic_id = 0;
  uint32_t super_pod_type = 0;
  uint32_t server_index = 0;
  uint32_t super_pod_id = 0;
};

// ============ Route data ============

/**
 * @brief Route entry
 */
struct RouteEntry {
  int32_t device_id = 0;   // Device ID
  std::string local_eid;   // Local EID
  std::string remote_eid;  // Remote EID
};

struct RouteData {
  std::vector<RouteEntry> entries;
};

/**
 * @brief Result of route data generation
 * Holds route_data and the host_pg_eid produced in the same pass (8-port PG EID for H2U).
 */
struct RouteGenResult {
  RouteData route_data;
  std::set<int32_t> related_npu_ids;
  std::string host_pg_eid;                               // 8-port PG EID for H2U
  std::map<std::string, std::string> cpu_die_to_pg_eid;  // Host 8-port PG map (cpu_die_key -> PG EID)
};

// ============ Core APIs ============

/**
 * @brief Generate route_data and host_pg_eid via DSMI + urma_admin + DCMI
 *
 * Parses the topo file internally. Mesh die of each NPU is taken from fullmesh ports;
 * NPU set is the ACL-visible phy ids; is_server only selects the host EID search strategy.
 * When topo_path is empty, the default topo path is resolved from phy_dev_id first.
 *
 * @param [in] phy_dev_id Physical device ID
 * @param [in] topo_path Topology JSON path; empty string means use the default topo
 * @param [in] is_server Whether the product form is Server (host EID search strategy)
 * @param [out] result route_data + related_npu_ids + host_pg_eid
 * @return SUCCESS on success, other error codes on failure
 * @deprecated Only used by hixl_tool host_route; this API will be removed in the next release.
 */
Status GenerateRouteDataViaDsmi(int32_t phy_dev_id, const std::string &topo_path, bool is_server,
                                RouteGenResult &result);

/**
 * @brief Generate LocalCommRes (production API, default paths)
 * @param [in] phy_dev_id Physical device ID from aclrtGetPhyDevIdByUserDevId
 * @param [in] mode Device-only or device+host generation
 * @param [out] local_comm_res Output LocalCommRes
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateLocalCommRes(int32_t phy_dev_id, LocalCommResGenerateMode mode, LocalCommRes &local_comm_res);

/**
 * @brief Generate LocalCommRes (test overload that injects a topo path)
 * @param [in] phy_dev_id Physical device ID
 * @param [in] topo_path Topology file path
 * @param [in] mode Device-only or device+host generation
 * @param [out] local_comm_res Output LocalCommRes
 * @return SUCCESS on success, other error codes on failure
 *
 * route_data is generated via DSMI + urma_admin + DCMI when mode is kDeviceAndHost.
 */
Status GenerateLocalCommRes(int32_t phy_dev_id, const std::string &topo_path, LocalCommResGenerateMode mode,
                            LocalCommRes &local_comm_res);

Status GenerateLocalCommRes(int32_t phy_dev_id, LocalCommResGenerateMode mode, const std::string &user_local_comm_res,
                            LocalCommRes &local_comm_res);

/**
 * @brief Generate LocalCommRes and honor a user-provided top-level server_id when present
 * @param [in] user_local_comm_res User OPTION_LOCAL_COMM_RES JSON; empty means not provided
 */
Status GenerateLocalCommRes(int32_t phy_dev_id, const std::string &topo_path, LocalCommResGenerateMode mode,
                            const std::string &user_local_comm_res, LocalCommRes &local_comm_res);

/**
 * @brief Input for generating LocalCommRes from an already parsed topo.
 */
struct LocalCommResTopoInput {
  int32_t phy_dev_id;
  const TopoData &topo_data;
  LocalCommResGenerateMode mode;
  const std::string &user_local_comm_res;
  Fm16SpodSnapshot snapshot;
};

/**
 * @brief Generate LocalCommRes from a topo already parsed by the caller.
 *        Does not open the topo file again. Uses topo_data.mainboard_id for the standard-card template.
 *        A zero id means the caller supplied the topo file and did not select that template.
 *        kDeviceAndHost then queries GetMainboardId only to set is_server.
 *        Only 0x6c writes the fixed fullmesh. 0x68 and 0x6a write no fullmesh yet.
 */
Status GenerateLocalCommResFromTopo(const LocalCommResTopoInput &input, LocalCommRes &local_comm_res);

constexpr uint32_t kMainboardIdCardNoMesh = 0x68U;
constexpr uint32_t kMainboardIdCard2pMesh = 0x6aU;
constexpr uint32_t kMainboardIdCard4pMesh = 0x6cU;

/** @brief True for standard-card mainboard ids 0x68, 0x6a and 0x6c. */
bool IsStdCardMainboard(uint32_t mainboard_id);

/** @brief Log generated LocalCommRes endpoints. */
void LogEndpointList(const std::vector<EndpointConfig> &endpoint_list);

/**
 * @brief Internal helper: resolve the default topo path from mainboard_id
 *
 * Shared by GenerateLocalCommRes default-path overloads.
 * **Internal use only**; callers must pass a valid phy_dev_id.
 *
 * @param [in]  phy_dev_id Physical device ID
 * @param [out] topo_path  Full path of the matched topo file in the default topo directory
 * @return SUCCESS on success; GetMainboardId error or PARAM_INVALID on failure
 */
Status ResolveDefaultLocalCommResPaths(int32_t phy_dev_id, std::string &topo_path);

/**
 * @brief Resolve default topo path and load the DCMI SPOD snapshot used for path selection.
 * @param [in] phy_dev_id Physical device ID
 * @param [out] topo_path Full path of the matched topo file in the default topo directory
 * @param [out] snapshot SPOD info snapshot (loaded for mainboards that need super_pod_type)
 * @return SUCCESS on success; GetMainboardId error or PARAM_INVALID on failure
 */
Status ResolveDefaultLocalCommResPaths(int32_t phy_dev_id, std::string &topo_path, Fm16SpodSnapshot &snapshot);

/**
 * @brief Resolve topo data and FM16 SPOD snapshot for a physical device.
 *        When explicit_topo_path is empty, the default topo path is resolved from mainboard id and DCMI info.
 */
Status ResolveDeviceTopoInfo(int32_t phy_dev_id, const std::string &explicit_topo_path, TopoData &topo_data,
                             Fm16SpodSnapshot &snapshot);

/**
 * @brief Resolve local id: FM16 topo id from snapshot on atlas_850_2.json, physical id otherwise.
 */
Status ResolveSelfTopoId(int32_t phy_dev_id, const TopoData &topo_data, Fm16SpodSnapshot &snapshot, int32_t &self_id);

/**
 * @brief Load the DCMI SPOD snapshot once for FM16 generation.
 */
Status LoadFm16SpodSnapshot(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot);

/**
 * @brief Serialize LocalCommRes to a 2-space-indented JSON string
 *
 * Shared by external tools such as hixl_tool and internal serialization.
 *
 * @param [in] local_comm_res LocalCommRes to serialize
 * @param [out] json_str Serialized JSON string
 * @return SUCCESS on success, other error codes on failure
 */
Status SerializeLocalCommResJson(const LocalCommRes &local_comm_res, std::string &json_str);

// ============ DCMI wrappers ============

/**
 * @brief Get mainboard ID
 * @param [in] phy_dev_id Physical device ID
 * @param [out] mainboard_id Mainboard ID
 * @return SUCCESS on success, other error codes on failure
 */
Status GetMainboardId(int32_t phy_dev_id, uint32_t &mainboard_id);

/**
 * @brief Get CLOS-layer net_instance_id
 * @param [in] phy_dev_id Physical device ID
 * @param [out] net_instance_id Output net_instance_id, format "superpod_{super_pod_id}"
 * @return SUCCESS on success, other error codes on failure
 */
Status GetClosNetInstanceId(int32_t phy_dev_id, std::string &net_instance_id);

// ============ File parsing ============

/**
 * @brief Parse a topology file
 * @param [in] topo_path Topology file path
 * @param [out] topo_data Parsed topology data
 * @return SUCCESS on success, other error codes on failure
 */
Status ParseTopoFile(const std::string &topo_path, TopoData &topo_data);

/**
 * @brief Whether the topo file name is the FM16 topology atlas_850_2.json
 * @param [in] path Topology file path
 * @return true when the base name equals atlas_850_2.json
 */
bool IsFm16TopoFilePath(const std::string &path);

/**
 * @brief Resolve CLOS die_id of an NPU from topo (min net_layer CLOS group, majority port die)
 * @param [in] topo_data Parsed topology data
 * @param [in] npu_id Physical NPU id
 * @param [out] clos_die_id Resolved CLOS die id (0 or 1), or -1 when CLOS is absent or unparsed
 * @return SUCCESS. A missing or unparsed CLOS edge does not fail the caller
 */
Status ResolveClosDieIdFromTopo(const TopoData &topo_data, int32_t npu_id, int32_t &clos_die_id);

// ============ Edge generation ============

/**
 * @brief Generate D2D direct edges (Device to Device)
 * @param [in] topo_data Topology data
 * @param [in] npu_rootinfos Rootinfo map of related NPUs
 * @param [in] phy_id Current NPU physical ID
 * @param [in,out] snapshot FM16 SPOD snapshot cache; loaded on demand
 * @param [out] edges Generated edges
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateD2DEdgesWithSpod(const TopoData &topo_data, const std::map<int32_t, NpuRootInfo> &npu_rootinfos,
                                int32_t phy_id, Fm16SpodSnapshot &snapshot, std::vector<EndpointConfig> &edges);

/**
 * @brief Whether dst_eid is an npu placeholder of the form npu:<canonical non-negative id>
 */
bool IsNpuPlaceholderDstEid(const std::string &dst_eid);

/**
 * @brief Reject a device dst_eid that starts with npu: but is not a canonical non-negative id
 * @param [in] endpoint_list Endpoints from generation or a user-supplied LocalCommRes
 * @return PARAM_INVALID when a dst_eid uses the npu: prefix with a non-canonical id
 */
Status ValidateNpuDstEids(const std::vector<EndpointConfig> &endpoint_list, int32_t phy_device_id = -1,
                          const std::string &context = "");

/**
 * @brief Format an npu placeholder id as dst_eid
 */
std::string FormatNpuDstEid(int32_t topo_id);

/**
 * @brief Map a physical device id to an FM16 topo id using a fresh DCMI server_index
 * @param [in] phy_dev_id Physical device id
 * @param [out] topo_id Topo id 0-15
 * @return PARAM_INVALID when server_index is not 0 or 1, or the logic id is outside 0-7
 */
Status MapPhyDeviceToFm16TopoId(int32_t phy_dev_id, int32_t &topo_id);

/**
 * @brief Generate D2U indirect edges (Device to UB Gateway)
 * @param [in] plane_pg_0_eid plane_pg_0 EID
 * @param [in] plane_pg_1_eid plane_pg_1 EID
 * @param [out] d2u_edges Generated edges
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateD2UEdges(const std::string &plane_pg_0_eid, const std::string &plane_pg_1_eid,
                        std::vector<EndpointConfig> &d2u_edges);

/**
 * @brief Generate H2D direct edges (Host to Device)
 * @param [in] route_data Route data
 * @param [out] edges Generated edges
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateH2DEdges(const RouteData &route_data, std::vector<EndpointConfig> &edges);

/**
 * @brief Generate D2H direct edges (Device to Host)
 * @param [in] route_data Route data
 * @param [in] phy_dev_id Current NPU physical ID; only matching device_id entries are used
 * @param [out] edges Generated edges
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateD2HEdges(const RouteData &route_data, int32_t phy_dev_id, std::vector<EndpointConfig> &edges);

/**
 * @brief Generate H2U indirect edges (Host to UB Gateway)
 * @param [in] host_pg_eid Host 8-port PG EID (from GenerateRouteDataViaDsmi)
 * @param [in] plane_pg_0_eid plane_pg_0 EID
 * @param [in] plane_pg_1_eid plane_pg_1 EID
 * @param [out] h2u_edges Generated edges
 * @return SUCCESS on success, other error codes on failure
 */
Status GenerateH2UEdges(const std::string &host_pg_eid, const std::string &plane_pg_0_eid,
                        const std::string &plane_pg_1_eid, std::vector<EndpointConfig> &h2u_edges);

// ============ TopoFileFinder ============

/**
 * @brief Topology file finder
 * Finds a matching topo file in a directory based on product form (mainboard_id)
 */
class TopoFileFinder {
 public:
  TopoFileFinder();
  ~TopoFileFinder();

  /**
   * @brief Find a matching topo file by mainboard_id
   * @param [in] topo_dir Topology file directory
   * @param [in] mainboard_id Mainboard ID
   * @return Matched topo file path, or empty string on failure
   */
  static std::string FindTopoFile(const std::string &topo_dir, uint32_t mainboard_id);

  /**
   * @brief Find a matching topo file by mainboard_id and DCMI super_pod_type
   * @param [in] topo_dir Topology file directory
   * @param [in] mainboard_id Mainboard ID
   * @param [in] super_pod_type DCMI SPOD super_pod_type. Value 3 selects atlas_850_2.json for
   *             mainboard ids 0x23, 0x25, 0x27, 0x29, and 0x2B. Other ids ignore this value.
   * @return Matched topo file path, or empty string on failure
   */
  static std::string FindTopoFile(const std::string &topo_dir, uint32_t mainboard_id, uint32_t super_pod_type);

  /**
   * @brief Whether mainboard_id is a Server product form
   */
  static bool IsProductServer(uint32_t mainboard_id);

  /**
   * @brief Match the product form to its default topo file name
   */
  static bool MatchProductForm(uint32_t mainboard_id, uint32_t super_pod_type, std::string &topo_file_name);
};

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_ENGINE_HIXL_LOCAL_COMM_RES_TOOL_H
