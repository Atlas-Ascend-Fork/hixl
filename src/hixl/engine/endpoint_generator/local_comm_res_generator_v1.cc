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
 * @file local_comm_res_generator_v1.cc
 * @brief LocalCommRes generator implementation
 *
 * This file covers:
 * - DCMI wrappers (GetUBEntityList, GetMainboardId)
 * - File parsing (ParseTopoFile)
 * - Edge generation (GenerateD2DEdgesWithSpod, GenerateH2DEdges, GenerateD2HEdges)
 * - Core flow (GenerateLocalCommRes)
 *
 * RootInfo construction lives in the rootinfo_builder module
 */

#include "local_comm_res_generator_v1.h"
#include "std_card_local_comm_res_generator.h"
#include <fstream>
#include <memory>
#include <sstream>
#include <algorithm>
#include <array>
#include <cstring>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <limits.h>
#include <limits>
#include <set>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
#include "common/hixl_checker.h"
#include "common/hixl_log.h"
#include "common/hixl_utils.h"
#include "common/scope_guard.h"
#include "aclrt_proxy.h"
#include "dsmi_proxy.h"
#include "engine/engine_md.h"
#include "nlohmann/json.hpp"
#include "acl/acl_rt.h"

namespace hixl {

// ============ File-local constants and helpers ============

namespace {

// Product-form constants
constexpr uint32_t kMainboardIdPod1 = 0x3;
constexpr uint32_t kMainboardIdPod2 = 0x5;
constexpr uint32_t kMainboardIdPod3 = 0x7;
constexpr uint32_t kMainboardIdServerMin1 = 0x21;
constexpr uint32_t kMainboardIdServerMax1 = 0x2B;
constexpr uint32_t kMainboardIdServerMin2 = 0x40;
constexpr uint32_t kMainboardIdServerMax2 = 0x42;  // 0x44/0x46 are sp1/sp2, not Server
// These Server ids follow hcomm TopoGetFilePath: super_pod_type 3 selects atlas_850_2.json.
constexpr uint32_t kMainboardIdServerType1 = 0x23;
constexpr uint32_t kMainboardIdServer8Pmesh = 0x25;
constexpr uint32_t kMainboardIdServer8PmeshUboe = 0x27;
constexpr uint32_t kMainboardIdServer8PmeshNosp = 0x29;
constexpr uint32_t kMainboardIdServer8PmeshNospUboe = 0x2B;
constexpr uint32_t kTopoTypeServer16Fm = 3;

// pc16 product-form mainboard IDs
constexpr uint32_t kMainboardIdPc16a = 0x2D;  // Decimal 45; UBG transmission not supported.
constexpr uint32_t kMainboardIdPc16b = 0x2F;  // Decimal 47; support UBG transmission.

// sp1 / sp2 / sp3 product-form mainboard IDs (not Server)
constexpr uint32_t kMainboardIdSp1 = 0x44;
constexpr uint32_t kMainboardIdSp2 = 0x46;
constexpr uint32_t kMainboardIdSp3 = 0x48;

// Topology constants
constexpr const char *kLinkTypePeer2Peer = "PEER2PEER";
constexpr const char *kTopoType1DMesh = "1DMESH";
constexpr const char *kTopoTypeClos = "CLOS";
constexpr const char *kNpuDstEidPrefix = "npu:";
constexpr size_t kNpuDstEidPrefixLen = 4U;
constexpr int32_t kFm16LogicIdMax = 7;
constexpr uint32_t kFm16ServerIndexBase = 0U;
constexpr uint32_t kFm16ServerIndexHigh = 1U;
constexpr int32_t kFm16HighGroupOffset = 8;
constexpr int32_t kTopoDieIdMax = 1;       // Dual-die chip; valid die_id is 0 or 1
constexpr int32_t kInvalidTopoDieId = -1;  // Mesh or CLOS die was not resolved from topo

// Plane constants
constexpr const char *kPlanePg0 = "plane_pg_0";
constexpr const char *kPlanePg1 = "plane_pg_1";

// Network instance prefix
constexpr const char *kNetInstancePrefix = "superpod_";

// Default paths
constexpr const char *kDefaultTopoDir = "/usr/local/Ascend/driver/topo/950/";

// File-existence helper
inline bool IsFileExists(const std::string &path) {
  struct stat buffer;
  return (stat(path.c_str(), &buffer) == 0);
}

// Magic-number constants
constexpr size_t kNpuGroupSize = 8;        // NPU group size
constexpr size_t kPgEidSecondIndex = 1;    // Second PG EID index
constexpr size_t kSecondElementSize = 2;   // Size check for a second element
constexpr uint32_t kOddParity = 1;         // Odd parity
constexpr uint32_t kEvenParity = 0;        // Even parity
constexpr uint32_t kParityModuloBase = 2;  // Parity modulo base
constexpr size_t kCpuDieSegLen = 2;        // Length of a "cX"/"dY" segment: marker char + one digit
constexpr uint32_t kAsciiDigitZero = 48U;  // ASCII code of '0'
constexpr uint32_t kAsciiDigitNine = 57U;  // ASCII code of '9'
constexpr int32_t kDecimalRadix = 10;      // Decimal place value

// Topo file names. Standard-card mainboard ids live in local_comm_res_generator_v1.h.
constexpr const char *kTopoFileAtlas350NoMesh = "atlas_350_1.json";
constexpr const char *kTopoFileAtlas3502p = "atlas_350_2.json";
constexpr const char *kTopoFileAtlas3504p = "atlas_350_3.json";
constexpr const char *kTopoFileAtlas950 = "atlas_950_1.json";
constexpr const char *kTopoFileAtlas850 = "atlas_850_1.json";
constexpr const char *kTopoFileAtlas8502 = "atlas_850_2.json";
constexpr const char *kTopoFileAtlas950Pc16 = "atlas_950_2.json";
constexpr const char *kTopoFileSp1 = "atlas_850_3.json";
constexpr const char *kTopoFileSp2 = "atlas_550EL_100.json";
constexpr const char *kTopoFileSp3 = "atlas_550EL_200.json";

// urma_admin command path
constexpr const char *kUrmaAdminPath = "/usr/local/sbin/urma_admin";
constexpr size_t kPipeBufferSize = 512;  // popen output read buffer size in bytes

// DCMI main and sub commands
enum class DcmiMainCmd {
  CHIP_INF = 12,
};

enum class DcmiChipInfoSubCmd {
  SPOD_INFO = 1,
};

// TopoFileFinder helpers now live in namespace hixl

// Strip colons from a formatted EID
std::string FormatEidFromUrma(const std::string &eid_with_colons) {
  std::string result;
  for (char c : eid_with_colons) {
    if (c != ':') {
      result += c;
    }
  }
  return result;
}

// Single EID record from urma_admin show
struct UrmaEidEntry {
  std::string udma_name;  // "udma3"
  int eid_index = 0;      // eid0, eid1, ...
  std::string eid;        // Raw EID with colons
};

// Resolve urma_admin path (same lookup as hccn_tool)
std::string GetUrmaAdminPath() {
  // Prefer the absolute path when it exists
  if (access(kUrmaAdminPath, F_OK) == 0) {
    return kUrmaAdminPath;
  }
  // Fall back to command -v lookup on PATH
  std::string check_cmd = "command -v urma_admin > /dev/null 2>&1";
  if (system(check_cmd.c_str()) != 0) {
    HIXL_LOGW("[GetUrmaAdminPath] urma_admin not found in default path or PATH");
    return "";
  }
  return "urma_admin";  // Relative name; resolved from PATH
}

// Execute an urma_admin command
Status DefaultUrmaAdminExec(const std::string &cmd, std::string &output) {
  auto urma_path = GetUrmaAdminPath();
  HIXL_LOGI("[DefaultUrmaAdminExec] resolved urma_admin path: '%s'", urma_path.c_str());
  const char *path_env = std::getenv("PATH");
  HIXL_CHK_BOOL_RET_STATUS(!urma_path.empty(), FAILED,
                           "[DefaultUrmaAdminExec] urma_admin not found, default_path=%s, PATH=%s", kUrmaAdminPath,
                           path_env != nullptr ? path_env : "");
  std::string full_cmd = urma_path + " " + cmd;
  HIXL_LOGI("[DefaultUrmaAdminExec] exec cmd: '%s'", full_cmd.c_str());
  FILE *raw_pipe = popen(full_cmd.c_str(), "r");
  HIXL_CHK_BOOL_RET_STATUS(raw_pipe != nullptr, FAILED,
                           "[DefaultUrmaAdminExec] Call api:popen failed, cmd:%s, errno=%d(%s)", full_cmd.c_str(),
                           errno, strerror(errno));
  auto pipe_deleter = [](FILE *f) {
    if (f) {
      pclose(f);
    }
  };
  std::unique_ptr<FILE, decltype(pipe_deleter)> pipe(raw_pipe, pipe_deleter);

  char buf[kPipeBufferSize];
  while (fgets(buf, sizeof(buf), pipe.get()) != nullptr) {
    output += buf;
  }
  HIXL_LOGI("[DefaultUrmaAdminExec] output length: %zu bytes", output.size());
  return SUCCESS;
}

// Parse urma_admin show output and collect EID entries
Status ParseUrmaAdminOutput(const std::string &cmd_output, std::vector<UrmaEidEntry> &all_entries) {
  HIXL_LOGI("[ParseUrmaAdminOutput] urma_admin output length: %zu bytes", cmd_output.length());
  HIXL_CHK_BOOL_RET_STATUS(!cmd_output.empty(), FAILED, "[ParseUrmaAdminOutput] urma_admin output is empty");
  // Log the first 500 characters for debugging
  std::string output_preview = cmd_output.length() > 500 ? cmd_output.substr(0, 500) + "..." : cmd_output;
  std::replace(output_preview.begin(), output_preview.end(), '\n', ' ');
  std::replace(output_preview.begin(), output_preview.end(), '\r', ' ');
  HIXL_LOGI("[ParseUrmaAdminOutput] urma_admin output preview: %s", output_preview.c_str());

  std::istringstream stream(cmd_output);
  std::string line;
  while (std::getline(stream, line)) {
    // Skip table header and separator lines
    if ((line.find("num") != std::string::npos && line.find("ubep_dev") != std::string::npos) ||
        line.find("---") != std::string::npos || line.find("eid") == std::string::npos) {
      continue;
    }

    // Line format: "0 udma3 UB eid1 0000:0000:003f:0600:0010:0000:df00:1001 ACTIVE"
    std::istringstream iss(line);
    std::string num_str, udma_name, tp_type, eid_name, eid_value, link_status;
    iss >> num_str >> udma_name >> tp_type >> eid_name >> eid_value >> link_status;

    if (udma_name.empty() || eid_name.empty() || eid_value.empty()) {
      continue;
    }

    // Extract eid_index: "eid1" → 1
    int eid_index = 0;
    try {
      // Skip the 3-character "eid" prefix and parse the index
      eid_index = std::stoi(eid_name.substr(std::strlen("eid")));
    } catch (const std::exception &) {
      continue;
    }

    UrmaEidEntry entry;
    entry.udma_name = udma_name;
    entry.eid_index = eid_index;
    entry.eid = eid_value;
    all_entries.push_back(entry);
  }

  HIXL_CHK_BOOL_RET_STATUS(!all_entries.empty(), FAILED,
                           "[ParseUrmaAdminOutput] No entries parsed from urma_admin show output");
  HIXL_LOGI("[ParseUrmaAdminOutput] Successfully parsed %zu entries", all_entries.size());
  return SUCCESS;
}

// Extract CPU+die key (e.g. "c1d1") from UB dev name like "udmac1d1e2".
// The key is the concatenation of the 'c' segment and 'd' segment (each char + its digit).
std::string ExtractCpuDieKey(const std::string &ub_dev_name) {
  size_t c_pos = ub_dev_name.find('c');
  size_t d_pos = ub_dev_name.find('d', (c_pos == std::string::npos) ? 0 : c_pos + 1);
  if (c_pos == std::string::npos || d_pos == std::string::npos || d_pos + 1 >= ub_dev_name.size()) {
    return "";
  }
  // c segment: "cX", d segment: "dY" → "cXdY"
  return ub_dev_name.substr(c_pos, kCpuDieSegLen) + ub_dev_name.substr(d_pos, kCpuDieSegLen);
}

// Build CPU+die key → Host PG EID map from urma_admin entries.
// A Host 8-port PG group has eid_count >= 8 and contains a PG EID.
Status BuildCpuDieToHostPgEidMap(const std::vector<UrmaEidEntry> &all_entries,
                                 std::map<std::string, std::string> &cpu_die_to_pg_eid) {
  std::map<std::string, std::vector<UrmaEidEntry>> udma_groups;
  for (const auto &entry : all_entries) {
    udma_groups[entry.udma_name].push_back(entry);
  }

  for (const auto &[name, entries] : udma_groups) {
    if (entries.size() < kNpuGroupSize) {
      continue;
    }
    std::string cpu_die_key = ExtractCpuDieKey(name);
    if (cpu_die_key.empty()) {
      continue;
    }
    HIXL_LOGD("[BuildCpuDieToHostPgEidMap] Host UDMA group: %s (eid_count=%zu, cpu_die_key=%s)", name.c_str(),
              entries.size(), cpu_die_key.c_str());
    for (const auto &entry : entries) {
      std::string eid_no_colon = FormatEidFromUrma(entry.eid);
      auto info = ParseEidByte6(eid_no_colon);
      if (info.is_pg_eid) {
        cpu_die_to_pg_eid[cpu_die_key] = eid_no_colon;
        HIXL_LOGD("[BuildCpuDieToHostPgEidMap] PG EID for %s: %s", cpu_die_key.c_str(), eid_no_colon.c_str());
        break;
      }
    }
  }

  HIXL_CHK_BOOL_RET_STATUS(!cpu_die_to_pg_eid.empty(), FAILED,
                           "[BuildCpuDieToHostPgEidMap] No Host PG EID found (no UDMA group with eid_count >= 8)");
  return SUCCESS;
}

// Find remote_eid for Server: standalone non-PG EID on non-mesh die (die 0).
// The UDMA device has exactly 1 EID with no PG.
Status FindServerRemoteEid(const std::vector<UrmaDevice> &urma_devices, int32_t mesh_die_id, std::string &remote_eid) {
  int32_t non_mesh_die = 1 - mesh_die_id;
  for (const auto &dev : urma_devices) {
    if (dev.eid_list.size() != 1) {
      continue;
    }
    auto info = ParseEidByte6(dev.eid_list[0]);
    if (info.die_id != non_mesh_die || info.is_pg_eid) {
      continue;
    }
    remote_eid = dev.eid_list[0];
    HIXL_LOGI("[FindServerRemoteEid] remote_eid=%s (die_id=%d, standalone non-PG)", remote_eid.c_str(), non_mesh_die);
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "[FindServerRemoteEid] No standalone non-PG EID found on die %d",
                           non_mesh_die);
}

// Find remote_eid for PoD: PG EID of the 2+1 group (2 physical + 1 PG = 3 EIDs)
// on the same die as the CLOS 6-port out-of-box group (non-mesh die).
Status FindPodRemoteEid(const std::vector<UrmaDevice> &urma_devices, int32_t mesh_die_id, std::string &remote_eid) {
  int32_t non_mesh_die = 1 - mesh_die_id;
  for (const auto &dev : urma_devices) {
    if (dev.eid_list.size() != kSecondElementSize + 1) {  // 3 EIDs: 2 physical + 1 PG
      continue;
    }
    std::string pg_eid;
    int32_t die_id = -1;
    for (const auto &eid : dev.eid_list) {
      auto info = ParseEidByte6(eid);
      if (info.is_pg_eid) {
        pg_eid = eid;
        die_id = info.die_id;
        break;
      }
    }
    if (pg_eid.empty() || die_id != non_mesh_die) {
      continue;
    }
    remote_eid = pg_eid;
    HIXL_LOGI("[FindPodRemoteEid] remote_eid=%s (die_id=%d, 2+1 PG group)", remote_eid.c_str(), die_id);
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "[FindPodRemoteEid] No 2+1 PG EID found on die %d", non_mesh_die);
}

// Find the PG EID for a UDMA group. Returns FAILED if no PG EID exists.
Status FindPgEidForGroup(const std::vector<UrmaEidEntry> &entries, std::string &pg_eid) {
  for (const auto &entry : entries) {
    std::string eid_no_colon = FormatEidFromUrma(entry.eid);
    auto info = ParseEidByte6(eid_no_colon);
    if (info.is_pg_eid) {
      pg_eid = eid_no_colon;
      return SUCCESS;
    }
  }
  HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "[FindPgEidForGroup] No PG EID found in %zu entries", entries.size());
}

// Build UB dev name → PG EID map from urma_admin entries.
// Each UDMA group must contain a PG EID, otherwise FAILED.
Status BuildUbDevNameToEidMap(const std::vector<UrmaEidEntry> &all_entries,
                              std::map<std::string, std::string> &ub_name_to_eid) {
  std::map<std::string, std::vector<UrmaEidEntry>> udma_groups;
  for (const auto &entry : all_entries) {
    udma_groups[entry.udma_name].push_back(entry);
  }

  for (const auto &[name, entries] : udma_groups) {
    std::string pg_eid;
    if (FindPgEidForGroup(entries, pg_eid) != SUCCESS) {
      HIXL_LOGW("[BuildUbDevNameToEidMap] No PG EID found for UDMA group '%s', skipping", name.c_str());
      continue;
    }
    ub_name_to_eid[name] = pg_eid;
  }

  HIXL_CHK_BOOL_RET_STATUS(!ub_name_to_eid.empty(), FAILED, "[BuildUbDevNameToEidMap] No UDMA group with PG EID found");
  return SUCCESS;
}

// Generate a single RouteEntry for one NPU via DSMI + urma_admin + DCMI.
// local_eid = the eid corresponding to the UB dev name in urma_admin show.
// host_pg_eid (8-port PG) is computed separately for H2U and returned via out param
// when npu_id == phy_dev_id.
Status GenerateRouteEntryForNpu(int32_t npu_id, int32_t mesh_die_id, bool is_server,
                                const std::map<std::string, std::string> &ub_name_to_eid, RouteEntry &entry) {
  // Convert phy_dev_id to logic_id for DSMI call
  uint32_t logic_id = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetLogicIdFromPhyId(static_cast<uint32_t>(npu_id), &logic_id),
                      "[GenerateRouteEntryForNpu] Call api:GetLogicIdFromPhyId failed, npu_id:%d", npu_id);

  // Get UB dev name from DSMI
  std::string ub_dev_name;
  HIXL_CHK_STATUS_RET(DsmiProxy::GetUbDevName(static_cast<int32_t>(logic_id), ub_dev_name),
                      "[GenerateRouteEntryForNpu] Call api:GetUbDevName failed, npu_id=%d", npu_id);

  // Look up local_eid from urma_admin entries by UB dev name
  auto name_it = ub_name_to_eid.find(ub_dev_name);
  HIXL_CHK_BOOL_RET_STATUS(name_it != ub_name_to_eid.end(), FAILED,
                           "[GenerateRouteEntryForNpu] UB dev name '%s' not found in urma_admin show (npu_id=%d)",
                           ub_dev_name.c_str(), npu_id);

  // Get device-side EIDs and find remote_eid
  std::vector<UrmaDevice> urma_devices;
  HIXL_CHK_STATUS_RET(GetUrmaDeviceList(npu_id, urma_devices),
                      "[GenerateRouteEntryForNpu] Failed to get urma devices for npu_id=%d", npu_id);

  std::string remote_eid;
  if (is_server) {
    HIXL_CHK_STATUS_RET(FindServerRemoteEid(urma_devices, mesh_die_id, remote_eid),
                        "[GenerateRouteEntryForNpu] Failed to find remote_eid for npu_id=%d", npu_id);
  } else {
    HIXL_CHK_STATUS_RET(FindPodRemoteEid(urma_devices, mesh_die_id, remote_eid),
                        "[GenerateRouteEntryForNpu] Failed to find remote_eid for npu_id=%d", npu_id);
  }

  entry.device_id = npu_id;
  entry.local_eid = name_it->second;  // PG EID from urma_admin for this UB dev name
  entry.remote_eid = remote_eid;
  HIXL_LOGI("[GenerateRouteEntryForNpu] npu_id=%d, local_eid=%s, remote_eid=%s", npu_id, entry.local_eid.c_str(),
            entry.remote_eid.c_str());
  return SUCCESS;
}

// Compute Host 8-port PG EID for phy_dev_id using DSMI UB dev name + urma_admin map
Status ComputeHostPgEid(int32_t phy_dev_id, const std::map<std::string, std::string> &cpu_die_to_pg_eid,
                        std::string &host_pg_eid) {
  uint32_t logic_id = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetLogicIdFromPhyId(static_cast<uint32_t>(phy_dev_id), &logic_id),
                      "[ComputeHostPgEid] Call api:GetLogicIdFromPhyId failed, phy_dev_id:%d", phy_dev_id);

  std::string ub_dev_name;
  HIXL_CHK_STATUS_RET(DsmiProxy::GetUbDevName(static_cast<int32_t>(logic_id), ub_dev_name),
                      "[ComputeHostPgEid] Call api:GetUbDevName failed, logic_id:%u", logic_id);

  std::string cpu_die_key = ExtractCpuDieKey(ub_dev_name);
  HIXL_CHK_BOOL_RET_STATUS(!cpu_die_key.empty(), FAILED,
                           "[ComputeHostPgEid] Failed to extract cpu_die_key from ub_dev_name:%s", ub_dev_name.c_str());

  auto it = cpu_die_to_pg_eid.find(cpu_die_key);
  HIXL_CHK_BOOL_RET_STATUS(it != cpu_die_to_pg_eid.end(), FAILED,
                           "[ComputeHostPgEid] No 8-port PG EID for cpu_die_key:%s", cpu_die_key.c_str());

  host_pg_eid = it->second;
  HIXL_LOGI("[ComputeHostPgEid] host_pg_eid=%s (cpu_die_key=%s)", host_pg_eid.c_str(), cpu_die_key.c_str());
  return SUCCESS;
}

// Parse a "die/port" string (e.g. "1/7") into die_id and port.
// die_id must be 0 or 1 (same encoding as EID byte6); port is non-negative; the whole string must be consumed.
// Returns FAILED without logging. Callers decide whether a bad die/port stops the flow.
Status ParseDiePort(const std::string &port_str, int32_t &die_id, int32_t &port) {
  const size_t slash = port_str.find('/');
  if (slash == std::string::npos || slash == 0U || slash + 1 >= port_str.size()) {
    return FAILED;
  }
  size_t parsed_die = 0;
  size_t parsed_port = 0;
  try {
    die_id = std::stoi(port_str.substr(0, slash), &parsed_die);
    port = std::stoi(port_str.substr(slash + 1), &parsed_port);
  } catch (const std::invalid_argument &) {
    return FAILED;
  } catch (const std::out_of_range &) {
    return FAILED;
  }
  const size_t port_start = slash + 1;
  constexpr int32_t kPortMin = 0;
  if (parsed_die != slash || parsed_port != port_str.size() - port_start || die_id < 0 || die_id > kTopoDieIdMax ||
      port < kPortMin) {
    return FAILED;
  }
  return SUCCESS;
}

// Parse die id from the first port in the list; SUCCESS on success.
Status ResolveDieIdFromPorts(const std::vector<std::string> &ports, int32_t &die_id) {
  if (ports.empty()) {
    return FAILED;
  }
  int32_t port = -1;
  return ParseDiePort(ports.front(), die_id, port);
}

// Keep CLOS links whose net_layer equals the minimum among this NPU's CLOS edges.
Status CollectMinNetLayerClosLinks(const TopoData &topo_data, int32_t npu_id, std::vector<const TopoLink *> &out) {
  out.clear();
  bool found = false;
  int32_t min_net_layer = 0;
  for (const auto &link : topo_data.links) {
    if (link.topo_type != kTopoTypeClos || link.local_a != npu_id) {
      continue;
    }
    if (!found || link.net_layer < min_net_layer) {
      found = true;
      min_net_layer = link.net_layer;
      out.clear();
      out.push_back(&link);
      continue;
    }
    if (link.net_layer == min_net_layer) {
      out.push_back(&link);
    }
  }
  if (out.empty()) {
    return SUCCESS;
  }
  HIXL_LOGI("[CollectMinNetLayerClosLinks] npu_id=%d, min_net_layer=%d, clos_links=%zu", npu_id, min_net_layer,
            out.size());
  return SUCCESS;
}

const std::vector<std::string> *MeshPortsForNpu(const TopoLink &link, int32_t npu_id) {
  if (link.topo_type != kTopoType1DMesh) {
    return nullptr;
  }
  if (link.local_a == npu_id) {
    return &link.local_a_ports;
  }
  if (link.local_b == npu_id) {
    return &link.local_b_ports;
  }
  return nullptr;
}

// An empty port string must not be used as the "no failure yet" flag.
void RememberFirstBadPort(const std::string &port_str, bool &saw_bad_port, std::string &first_bad_port) {
  if (saw_bad_port) {
    return;
  }
  saw_bad_port = true;
  first_bad_port = port_str.empty() ? "(empty)" : port_str;
}

// Resolve the 1DMESH die of an NPU from topo. A bad port list is skipped so a later edge can still resolve the die.
Status ResolveMeshDieIdFromTopo(const TopoData &topo_data, int32_t npu_id, int32_t &mesh_die_id) {
  mesh_die_id = kInvalidTopoDieId;
  bool saw_edge = false;
  bool saw_bad_port = false;
  std::string first_bad_port;
  for (const auto &link : topo_data.links) {
    const std::vector<std::string> *ports = MeshPortsForNpu(link, npu_id);
    if (ports == nullptr) {
      continue;
    }
    saw_edge = true;
    int32_t parsed_die = kInvalidTopoDieId;
    if (ResolveDieIdFromPorts(*ports, parsed_die) != SUCCESS) {
      RememberFirstBadPort(ports->empty() ? std::string() : ports->front(), saw_bad_port, first_bad_port);
      continue;
    }
    mesh_die_id = parsed_die;
    HIXL_LOGI("[ResolveMeshDieIdFromTopo] npu_id=%d, mesh_die_id=%d", npu_id, mesh_die_id);
    return SUCCESS;
  }
  if (!saw_edge) {
    HIXL_EVENT("[ResolveMeshDieIdFromTopo] No fullmesh edge for npu_id=%d, topo_path=%s", npu_id,
               topo_data.path.c_str());
    return SUCCESS;
  }
  HIXL_EVENT("[ResolveMeshDieIdFromTopo] Mesh ports cannot be parsed, first_port=%s, npu_id=%d, topo_path=%s",
             first_bad_port.c_str(), npu_id, topo_data.path.c_str());
  return SUCCESS;
}

void CountParsedClosPorts(const std::vector<const TopoLink *> &clos_links, int32_t npu_id, const std::string &topo_path,
                          std::array<int32_t, kTopoDieIdMax + 1> &die_port_count) {
  die_port_count.fill(0);
  bool saw_bad_port = false;
  std::string first_bad_port;
  for (const TopoLink *link : clos_links) {
    for (const auto &port_str : link->local_a_ports) {
      int32_t die_id = kInvalidTopoDieId;
      int32_t port = -1;
      if (ParseDiePort(port_str, die_id, port) != SUCCESS) {
        RememberFirstBadPort(port_str, saw_bad_port, first_bad_port);
        continue;
      }
      ++die_port_count[die_id];
    }
  }
  if (saw_bad_port) {
    HIXL_EVENT("[ResolveClosDieIdFromTopo] Skip unparsed CLOS ports, first_port=%s, npu_id=%d, topo_path=%s",
               first_bad_port.c_str(), npu_id, topo_path.c_str());
  }
}

// hcomm TopoGetFilePath switches these five ids on super_pod_type. Other Server ids stay on atlas_850_1.json.
bool NeedsServer16FmTopoType(uint32_t mainboard_id) {
  switch (mainboard_id) {
    case kMainboardIdServerType1:
    case kMainboardIdServer8Pmesh:
    case kMainboardIdServer8PmeshUboe:
    case kMainboardIdServer8PmeshNosp:
    case kMainboardIdServer8PmeshNospUboe:
      return true;
    default:
      return false;
  }
}

}  // anonymous namespace

// Resolve the CLOS die of an NPU from topo: count CLOS ports per die and take the majority.
// Covers same-die 8-port CLOS and mixed 6+2 ports on one edge. CLOS edges have no local_b.
// Missing or unparsed CLOS leaves clos_die_id invalid and does not stop generation.
Status ResolveClosDieIdFromTopo(const TopoData &topo_data, int32_t npu_id, int32_t &clos_die_id) {
  clos_die_id = kInvalidTopoDieId;
  std::vector<const TopoLink *> clos_links;
  HIXL_CHK_STATUS_RET(CollectMinNetLayerClosLinks(topo_data, npu_id, clos_links),
                      "[ResolveClosDieIdFromTopo] CollectMinNetLayerClosLinks failed, npu_id=%d, topo_path=%s", npu_id,
                      topo_data.path.c_str());
  if (clos_links.empty()) {
    HIXL_EVENT("[ResolveClosDieIdFromTopo] No CLOS edge for npu_id=%d, topo_path=%s", npu_id, topo_data.path.c_str());
    return SUCCESS;
  }
  std::array<int32_t, kTopoDieIdMax + 1> die_port_count = {0, 0};
  CountParsedClosPorts(clos_links, npu_id, topo_data.path, die_port_count);
  const int32_t die0_ports = die_port_count[0];
  const int32_t die1_ports = die_port_count[1];
  if (die0_ports == 0 && die1_ports == 0) {
    HIXL_EVENT("[ResolveClosDieIdFromTopo] No parseable CLOS port for npu_id=%d, topo_path=%s", npu_id,
               topo_data.path.c_str());
    return SUCCESS;
  }
  clos_die_id = (die1_ports > die0_ports) ? 1 : 0;
  HIXL_LOGI("[ResolveClosDieIdFromTopo] npu_id=%d, clos_die_id=%d, die0_ports=%d, die1_ports=%d", npu_id, clos_die_id,
            die0_ports, die1_ports);
  return SUCCESS;
}

// ============================================================================
// TopoFileFinder
// ============================================================================

TopoFileFinder::TopoFileFinder() {}

TopoFileFinder::~TopoFileFinder() {}

bool IsStdCardMainboard(uint32_t mainboard_id) {
  return mainboard_id == kMainboardIdCardNoMesh || mainboard_id == kMainboardIdCard2pMesh ||
         mainboard_id == kMainboardIdCard4pMesh;
}

bool TopoFileFinder::MatchProductForm(uint32_t mainboard_id, uint32_t super_pod_type, std::string &topo_file_name) {
  // mainboard_id → default topo file name (case-when). Append mappings for new product forms.
  // Used only when the caller does not pass a topo file; an explicit topo path is unconstrained.
  switch (mainboard_id) {
    case kMainboardIdPod1:
    case kMainboardIdPod2:
    case kMainboardIdPod3:
      topo_file_name = kTopoFileAtlas950;
      return true;
    case kMainboardIdPc16a:
    case kMainboardIdPc16b:
      topo_file_name = kTopoFileAtlas950Pc16;
      return true;
    case kMainboardIdSp1:
      topo_file_name = kTopoFileSp1;
      return true;
    case kMainboardIdSp2:
      topo_file_name = kTopoFileSp2;
      return true;
    case kMainboardIdSp3:
      topo_file_name = kTopoFileSp3;
      return true;
    case kMainboardIdCardNoMesh:
      topo_file_name = kTopoFileAtlas350NoMesh;
      return true;
    case kMainboardIdCard2pMesh:
      topo_file_name = kTopoFileAtlas3502p;
      return true;
    case kMainboardIdCard4pMesh:
      topo_file_name = kTopoFileAtlas3504p;
      return true;
    default:
      break;
  }
  if (IsProductServer(mainboard_id)) {
    const bool use_16fm = NeedsServer16FmTopoType(mainboard_id) && (super_pod_type == kTopoTypeServer16Fm);
    topo_file_name = use_16fm ? kTopoFileAtlas8502 : kTopoFileAtlas850;
    return true;
  }
  return false;
}

bool TopoFileFinder::IsProductServer(uint32_t mainboard_id) {
  return ((mainboard_id >= kMainboardIdServerMin1 && mainboard_id <= kMainboardIdServerMax1 &&
           (mainboard_id % kParityModuloBase == kOddParity)) ||
          (mainboard_id >= kMainboardIdServerMin2 && mainboard_id <= kMainboardIdServerMax2 &&
           (mainboard_id % kParityModuloBase == kEvenParity)));
}

std::string TopoFileFinder::FindTopoFile(const std::string &topo_dir, uint32_t mainboard_id) {
  return FindTopoFile(topo_dir, mainboard_id, 0U);
}

std::string TopoFileFinder::FindTopoFile(const std::string &topo_dir, uint32_t mainboard_id, uint32_t super_pod_type) {
  std::string topo_file_name;
  if (!MatchProductForm(mainboard_id, super_pod_type, topo_file_name)) {
    HIXL_LOGW(
        "Unknown product form, mainboard_id=0x%x, super_pod_type=0x%x, expected Pod/Pc16/Sp/Card/Server product form "
        "or a valid topo file path",
        mainboard_id, super_pod_type);
    return "";
  }
  std::string full_path = topo_dir + "/" + topo_file_name;
  if (!IsFileExists(full_path)) {
    HIXL_LOGW("Topo file does not exist: %s, please provide a valid topo file path", full_path.c_str());
    return "";
  }
  return full_path;
}

// ============ DCMI wrappers ============

Status GetMainboardId(int32_t phy_dev_id, unsigned int &mainboard_id) {
  HIXL_CHK_STATUS_RET(DcmiProxy::LoadDcmi(), "[GetMainboardId] DCMI not loaded, phy_dev_id=%d", phy_dev_id);

  uint32_t logic_id = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetLogicIdFromPhyId(phy_dev_id, &logic_id),
                      "[GetMainboardId] Call api:GetLogicIdFromPhyId failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(DcmiProxy::GetMainboardId(logic_id, &mainboard_id),
                      "[GetMainboardId] Call api:GetMainboardId failed, phy_dev_id=%d", phy_dev_id);

  return SUCCESS;
}

Status GetClosNetInstanceId(int32_t phy_dev_id, std::string &net_instance_id) {
  HIXL_CHK_STATUS_RET(DcmiProxy::LoadDcmi(), "[GetClosNetInstanceId] DCMI not loaded, phy_dev_id=%d", phy_dev_id);

  uint32_t logic_id = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetLogicIdFromPhyId(phy_dev_id, &logic_id),
                      "[GetClosNetInstanceId] Call api:GetLogicIdFromPhyId failed, phy_dev_id=%d", phy_dev_id);

  DcmiSpodInfo spod_info = {};
  uint32_t buf_size = sizeof(DcmiSpodInfo);
  HIXL_CHK_STATUS_RET(
      DcmiProxy::GetDeviceInfo(logic_id, static_cast<int32_t>(DcmiMainCmd::CHIP_INF),
                               static_cast<int32_t>(DcmiChipInfoSubCmd::SPOD_INFO), &spod_info, &buf_size),
      "[GetClosNetInstanceId] Call api:GetDeviceInfo failed, phy_dev_id=%d", phy_dev_id);

  net_instance_id = std::string(kNetInstancePrefix) + std::to_string(spod_info.super_pod_id);
  HIXL_LOGI("phy_dev_id=%d, super_pod_id=%u, net_instance_id=%s", phy_dev_id, spod_info.super_pod_id,
            net_instance_id.c_str());
  return SUCCESS;
}

static Status LoadFm16SpodOnce(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot) {
  if (snapshot.loaded) {
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(DcmiProxy::LoadDcmi(), "[LoadFm16SpodOnce] DCMI not loaded, phy_dev_id=%d", phy_dev_id);
  uint32_t logic_id = 0;
  HIXL_CHK_STATUS_RET(DcmiProxy::GetLogicIdFromPhyId(static_cast<uint32_t>(phy_dev_id), &logic_id),
                      "[LoadFm16SpodOnce] Call api:GetLogicIdFromPhyId failed, phy_dev_id=%d", phy_dev_id);
  DcmiSpodInfo spod_info = {};
  uint32_t buf_size = sizeof(DcmiSpodInfo);
  HIXL_CHK_STATUS_RET(
      DcmiProxy::GetDeviceInfo(logic_id, static_cast<int32_t>(DcmiMainCmd::CHIP_INF),
                               static_cast<int32_t>(DcmiChipInfoSubCmd::SPOD_INFO), &spod_info, &buf_size),
      "[LoadFm16SpodOnce] Call api:GetDeviceInfo failed, phy_dev_id=%d, logic_id=%u", phy_dev_id, logic_id);
  snapshot.logic_id = logic_id;
  snapshot.super_pod_type = spod_info.super_pod_type;
  snapshot.server_index = spod_info.server_index;
  snapshot.super_pod_id = spod_info.super_pod_id;
  snapshot.loaded = true;
  HIXL_LOGI("[LoadFm16SpodOnce] phy_dev_id=%d, logic_id=%u, super_pod_type=%u, server_index=%u", phy_dev_id, logic_id,
            snapshot.super_pod_type, snapshot.server_index);
  return SUCCESS;
}

Status LoadFm16SpodSnapshot(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot) {
  return LoadFm16SpodOnce(phy_dev_id, snapshot);
}

static bool StartsWithNpuDstPrefix(const std::string &dst_eid) {
  return dst_eid.size() >= kNpuDstEidPrefixLen && dst_eid.compare(0, kNpuDstEidPrefixLen, kNpuDstEidPrefix) == 0;
}

static bool ParseCanonicalNpuId(const std::string &suffix, int32_t &npu_id) {
  constexpr size_t kMaxNpuIdDigits = 10U;
  if (suffix.empty() || suffix.size() > kMaxNpuIdDigits || (suffix[0] == '0' && suffix.size() != 1U)) {
    return false;
  }
  int64_t value = 0;
  for (const unsigned char digit : suffix) {
    const uint32_t digit_code = static_cast<uint32_t>(digit);
    if (digit_code < kAsciiDigitZero || digit_code > kAsciiDigitNine) {
      return false;
    }
    value = value * kDecimalRadix + static_cast<int64_t>(digit_code - kAsciiDigitZero);
  }
  if (value > static_cast<int64_t>(std::numeric_limits<int32_t>::max())) {
    return false;
  }
  npu_id = static_cast<int32_t>(value);
  return true;
}

bool IsNpuPlaceholderDstEid(const std::string &dst_eid) {
  int32_t npu_id = -1;
  return StartsWithNpuDstPrefix(dst_eid) && ParseCanonicalNpuId(dst_eid.substr(kNpuDstEidPrefixLen), npu_id);
}

Status ValidateNpuDstEids(const std::vector<EndpointConfig> &endpoint_list, int32_t phy_device_id,
                          const std::string &context) {
  for (size_t i = 0U; i < endpoint_list.size(); ++i) {
    const auto &endpoint = endpoint_list[i];
    if (endpoint.placement != kPlacementDevice || !StartsWithNpuDstPrefix(endpoint.dst_eid)) {
      continue;
    }
    if (IsNpuPlaceholderDstEid(endpoint.dst_eid)) {
      continue;
    }
    if (phy_device_id >= 0) {
      HIXL_LOGE(PARAM_INVALID,
                "[ValidateNpuDstEids] invalid npu dst_eid, expect npu:<phy_device_id> (e.g. npu:0), decimal without "
                "leading zeros, range 0-2147483647, endpoint_index=%zu, dst_eid=%s, phy_device_id=%d",
                i, endpoint.dst_eid.c_str(), phy_device_id);
    } else if (!context.empty()) {
      HIXL_LOGE(PARAM_INVALID,
                "[ValidateNpuDstEids] invalid npu dst_eid, expect npu:<phy_device_id> (e.g. npu:0), decimal without "
                "leading zeros, range 0-2147483647, endpoint_index=%zu, dst_eid=%s, %s",
                i, endpoint.dst_eid.c_str(), context.c_str());
    } else {
      HIXL_LOGE(PARAM_INVALID,
                "[ValidateNpuDstEids] invalid npu dst_eid, expect npu:<phy_device_id> (e.g. npu:0), decimal without "
                "leading zeros, range 0-2147483647, endpoint_index=%zu, dst_eid=%s",
                i, endpoint.dst_eid.c_str());
    }
    return PARAM_INVALID;
  }
  return SUCCESS;
}

std::string FormatNpuDstEid(int32_t topo_id) {
  return std::string(kNpuDstEidPrefix) + std::to_string(topo_id);
}

static Status MapLogicIdWithServerIndex(uint32_t logic_id, uint32_t server_index, int32_t &topo_id) {
  const bool logic_ok = logic_id <= static_cast<uint32_t>(kFm16LogicIdMax);
  const bool index_ok = server_index == kFm16ServerIndexBase || server_index == kFm16ServerIndexHigh;
  HIXL_CHK_BOOL_RET_STATUS(
      logic_ok && index_ok, PARAM_INVALID,
      "Cannot find the topo for the current machine, please provide a topo file path, server_index=%u, logic_id=%u, "
      "valid server_index:{%u, %u}, max logic_id:%d",
      server_index, logic_id, kFm16ServerIndexBase, kFm16ServerIndexHigh, kFm16LogicIdMax);
  topo_id = static_cast<int32_t>(logic_id);
  if (server_index == kFm16ServerIndexHigh) {
    topo_id += kFm16HighGroupOffset;
  }
  return SUCCESS;
}

static Status TopoIdFromSpodSnapshot(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot, int32_t &topo_id) {
  HIXL_CHK_STATUS_RET(LoadFm16SpodOnce(phy_dev_id, snapshot),
                      "[TopoIdFromSpodSnapshot] SPOD info is unavailable, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(MapLogicIdWithServerIndex(snapshot.logic_id, snapshot.server_index, topo_id),
                      "[TopoIdFromSpodSnapshot] server_index=%u, logic_id=%u, phy_dev_id=%d", snapshot.server_index,
                      snapshot.logic_id, phy_dev_id);
  HIXL_LOGI("[TopoIdFromSpodSnapshot] phy_dev_id=%d, logic_id=%u, server_index=%u, topo_id=%d", phy_dev_id,
            snapshot.logic_id, snapshot.server_index, topo_id);
  return SUCCESS;
}

Status MapPhyDeviceToFm16TopoId(int32_t phy_dev_id, int32_t &topo_id) {
  Fm16SpodSnapshot snapshot;
  return TopoIdFromSpodSnapshot(phy_dev_id, snapshot, topo_id);
}

// Only the five hcomm Server ids need super_pod_type. A DCMI failure must not fall back to atlas_850_1.json.
static Status ResolveServerTopoType(int32_t phy_dev_id, uint32_t mainboard_id, Fm16SpodSnapshot &snapshot,
                                    uint32_t &super_pod_type) {
  super_pod_type = 0U;
  if (!NeedsServer16FmTopoType(mainboard_id)) {
    return SUCCESS;
  }
  HIXL_CHK_STATUS_RET(LoadFm16SpodOnce(phy_dev_id, snapshot),
                      "[ResolveServerTopoType] SPOD info is unavailable, phy_dev_id=%d", phy_dev_id);
  super_pod_type = snapshot.super_pod_type;
  return SUCCESS;
}

// ============ File parsing ============

static bool ParsePortsFromJson(const nlohmann::json &edge, const char *key, std::vector<std::string> &ports) {
  if (!edge.contains(key) || !edge[key].is_array()) {
    return false;
  }
  for (const auto &port : edge[key]) {
    if (port.is_string()) {
      ports.push_back(port.get<std::string>());
    }
  }
  return true;
}

static Status ParseSingleLink(const nlohmann::json &edge, const std::string &topo_path, TopoLink &link) {
  try {
    link.net_layer = edge.value("net_layer", 0);
    link.link_type = edge.value("link_type", "");
    link.topo_type = edge.value("topo_type", "");
    link.local_a_present = edge.contains("local_a");
    link.local_b_present = edge.contains("local_b");
    link.local_a = edge.value("local_a", 0);
    link.local_b = edge.value("local_b", 0);
    link.remote_a = edge.value("remote_a", -1);
    link.remote_b = edge.value("remote_b", -1);
    if (edge.contains("protocols") && edge["protocols"].is_array()) {
      for (const auto &protocol : edge["protocols"]) {
        if (protocol.is_string()) {
          link.protocols.push_back(protocol.get<std::string>());
        }
      }
    }
  } catch (const nlohmann::json::exception &e) {
    HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "Failed to parse topo edge fields: %s, topo_path=%s", e.what(),
                             topo_path.c_str());
  }
  ParsePortsFromJson(edge, "local_a_ports", link.local_a_ports);
  ParsePortsFromJson(edge, "local_b_ports", link.local_b_ports);
  return SUCCESS;
}

static Status ParseTopoJson(const std::string &topo_path, nlohmann::json &j, std::string &resolved_path) {
  // Normalize the path (resolve "..", ".", symlinks) before validating and opening it.
  // realpath fails with ENOENT if any path component does not exist, so success already proves existence.
  char canonical_path[PATH_MAX] = {0};
  const bool path_resolved = realpath(topo_path.c_str(), canonical_path) != nullptr;
  const int32_t realpath_errno = errno;
  HIXL_CHK_BOOL_RET_STATUS(path_resolved, PARAM_INVALID, "Call api:realpath failed, topo_path:%s, errno=%d(%s)",
                           topo_path.c_str(), realpath_errno, strerror(realpath_errno));
  resolved_path.assign(canonical_path);
  std::ifstream file(resolved_path.c_str());
  HIXL_CHK_BOOL_RET_STATUS(file.is_open(), PARAM_INVALID, "Failed to open topo file: %s, errno=%d(%s)",
                           resolved_path.c_str(), errno, strerror(errno));

  try {
    file >> j;
  } catch (const nlohmann::json::exception &e) {
    HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "Failed to parse topo file JSON: %s, path:%s", e.what(),
                             resolved_path.c_str());
  }
  file.close();

  HIXL_CHK_BOOL_RET_STATUS(j.contains("edge_list") && j["edge_list"].is_array() && !j["edge_list"].empty(), FAILED,
                           "No or empty edge_list found in path:%s", resolved_path.c_str());
  return SUCCESS;
}

bool IsFm16TopoFilePath(const std::string &path) {
  const size_t slash_pos = path.find_last_of('/');
  const std::string file_name = slash_pos == std::string::npos ? path : path.substr(slash_pos + 1U);
  return file_name == kTopoFileAtlas8502;
}

Status ParseTopoFile(const std::string &topo_path, TopoData &topo_data) {
  topo_data.links.clear();
  topo_data.path.clear();
  topo_data.is_fm16 = false;

  nlohmann::json j;
  std::string resolved_path;
  HIXL_CHK_STATUS_RET(ParseTopoJson(topo_path, j, resolved_path), "ParseTopoJson failed, topo_path=%s",
                      topo_path.c_str());
  topo_data.path = resolved_path;

  for (const auto &edge : j["edge_list"]) {
    TopoLink link;
    link.remote_a = -1;
    link.remote_b = -1;

    HIXL_CHK_STATUS_RET(ParseSingleLink(edge, topo_data.path, link), "ParseSingleLink failed, topo_path=%s",
                        topo_data.path.c_str());
    topo_data.links.push_back(link);
  }
  topo_data.is_fm16 = IsFm16TopoFilePath(topo_data.path);

  HIXL_LOGI("Parsed %zu links from %s", topo_data.links.size(), topo_data.path.c_str());
  return SUCCESS;
}

// ============ Edge generation ============

Status ResolveSelfTopoId(int32_t phy_id, const TopoData &topo_data, Fm16SpodSnapshot &snapshot, int32_t &self_id) {
  if (topo_data.is_fm16) {
    return TopoIdFromSpodSnapshot(phy_id, snapshot, self_id);
  }
  self_id = phy_id;
  return SUCCESS;
}

static void AppendD2DFullMeshEdge(int32_t phy_id, int32_t self_id, const std::string &comm_id, int32_t peer_id,
                                  std::vector<EndpointConfig> &edges) {
  EndpointConfig edge{};
  edge.protocol = kProtocolUbCtp;
  edge.placement = kPlacementDevice;
  edge.comm_id = comm_id;
  edge.dst_eid = FormatNpuDstEid(peer_id);
  edge.device_info.phy_device_id = phy_id;
  edge.device_info.local_id = self_id;
  edges.push_back(std::move(edge));
}

static void AppendD2DFullMeshEdgesForLink(const TopoLink &link, int32_t phy_id, int32_t self_id,
                                          const NpuRootInfo &self_rootinfo, std::vector<EndpointConfig> &edges) {
  if (link.link_type != kLinkTypePeer2Peer || link.topo_type != kTopoType1DMesh) {
    return;
  }
  const bool on_a = link.local_a == self_id;
  if (!on_a && link.local_b != self_id) {
    return;
  }
  const int32_t peer_id = on_a ? link.local_b : link.local_a;
  const std::vector<std::string> &local_ports = on_a ? link.local_a_ports : link.local_b_ports;
  for (const std::string &local_port : local_ports) {
    const auto eid_it = self_rootinfo.port_to_eid.find(local_port);
    if (eid_it == self_rootinfo.port_to_eid.end()) {
      HIXL_LOGD("[GenerateD2DEdges] Skip local port without EID, port=%s, self_id=%d", local_port.c_str(), self_id);
      continue;
    }
    AppendD2DFullMeshEdge(phy_id, self_id, eid_it->second, peer_id, edges);
  }
}

Status GenerateD2DEdgesWithSpod(const TopoData &topo_data, const std::map<int32_t, NpuRootInfo> &npu_rootinfos,
                                int32_t phy_id, Fm16SpodSnapshot &snapshot, std::vector<EndpointConfig> &edges) {
  edges.clear();
  int32_t self_id = phy_id;
  HIXL_CHK_STATUS_RET(ResolveSelfTopoId(phy_id, topo_data, snapshot, self_id),
                      "[GenerateD2DEdges] Failed to resolve self topo id, phy_id=%d", phy_id);
  const auto self_it = npu_rootinfos.find(phy_id);
  if (self_it == npu_rootinfos.end() || self_it->second.port_to_eid.empty()) {
    HIXL_EVENT("[GenerateD2DEdges] No mesh ports for phy_id=%d, self_id=%d, skip D2D", phy_id, self_id);
    return SUCCESS;
  }
  for (const auto &link : topo_data.links) {
    AppendD2DFullMeshEdgesForLink(link, phy_id, self_id, self_it->second, edges);
  }
  HIXL_LOGI("[GenerateD2DEdges] phy_id=%d, self_id=%d, matched=%zu", phy_id, self_id, edges.size());
  return SUCCESS;
}

Status GenerateH2DEdges(const RouteData &route_data, std::vector<EndpointConfig> &edges) {
  edges.clear();

  HIXL_LOGI("H2D: route_entries=%zu", route_data.entries.size());

  for (const auto &entry : route_data.entries) {
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = entry.local_eid;
    edge.placement = kPlacementHost;
    edge.dst_eid = entry.remote_eid;
    edges.push_back(edge);
    HIXL_LOGD("H2D matched: device_id=%d, local_eid=%s, remote_eid=%s", entry.device_id, entry.local_eid.c_str(),
              entry.remote_eid.c_str());
  }

  HIXL_LOGI("H2D result: matched=%zu", edges.size());
  return SUCCESS;
}

Status GenerateD2HEdges(const RouteData &route_data, int32_t phy_dev_id, std::vector<EndpointConfig> &edges) {
  edges.clear();

  HIXL_LOGI("D2H: route_entries=%zu, phy_dev_id=%d", route_data.entries.size(), phy_dev_id);

  for (const auto &entry : route_data.entries) {
    if (entry.device_id != phy_dev_id) {
      continue;
    }
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = entry.remote_eid;
    edge.placement = kPlacementDevice;
    edge.dst_eid = entry.local_eid;
    edges.push_back(edge);
    HIXL_LOGD("D2H matched: device_id=%d, remote_eid=%s, local_eid=%s", entry.device_id, entry.remote_eid.c_str(),
              entry.local_eid.c_str());
  }

  HIXL_LOGI("D2H result: matched=%zu", edges.size());
  return SUCCESS;
}

// ============ Core APIs ============

void LogEndpointList(const std::vector<EndpointConfig> &endpoint_list) {
  for (size_t i = 0; i < endpoint_list.size(); ++i) {
    const auto &ep = endpoint_list[i];
    HIXL_LOGD("  [%zu] protocol=%s, comm_id=%s, placement=%s, plane=%s, dst_eid=%s, net_instance_id=%s", i,
              ep.protocol.c_str(), ep.comm_id.c_str(), ep.placement.c_str(), ep.plane.c_str(), ep.dst_eid.c_str(),
              ep.net_instance_id.c_str());
  }
}

Status CollectVisiblePhyIds(std::set<int32_t> &phy_ids) {
  phy_ids.clear();
  uint32_t device_count = 0;
  HIXL_CHK_ACL_RET(aclrtGetDeviceCount(&device_count), "aclrtGetDeviceCount failed");
  HIXL_CHK_BOOL_RET_STATUS(device_count > 0, FAILED,
                           "[CollectVisiblePhyIds] device_count out of range, current:%u, expected device_count > 0",
                           device_count);
  for (uint32_t i = 0; i < device_count; ++i) {
    int32_t phy_id = -1;
    const aclError acl_ret = AclrtProxy::GetPhyDevIdByUserDevId(static_cast<int32_t>(i), &phy_id);
    if (acl_ret != ACL_SUCCESS) {
      HIXL_LOGW("[CollectVisiblePhyIds] Call api:AclrtProxy::GetPhyDevIdByUserDevId failed, user_id=%u, ret=%d, skip",
                i, static_cast<int>(acl_ret));
      continue;
    }
    phy_ids.insert(phy_id);
  }
  HIXL_CHK_BOOL_RET_STATUS(!phy_ids.empty(), FAILED, "[CollectVisiblePhyIds] No visible NPU phy id");
  HIXL_LOGI("[CollectVisiblePhyIds] device_count=%u, phy_ids=%s", device_count, ToString(phy_ids).c_str());
  return SUCCESS;
}

Status CollectRelatedNpuIds(int32_t phy_dev_id, std::set<int32_t> &related_npu_ids) {
  HIXL_CHK_STATUS_RET(CollectVisiblePhyIds(related_npu_ids), "[CollectRelatedNpuIds] CollectVisiblePhyIds failed");
  HIXL_CHK_BOOL_RET_STATUS(related_npu_ids.count(phy_dev_id) > 0, FAILED,
                           "[CollectRelatedNpuIds] phy_dev_id=%d is not in the visible NPU set", phy_dev_id);
  return SUCCESS;
}

static void CollectFullMeshPortKeys(const TopoData &topo_data, int32_t npu_id, std::set<std::string> &mesh_port_keys) {
  mesh_port_keys.clear();
  bool saw_edge = false;
  bool saw_bad_port = false;
  std::string first_bad_port;
  for (const auto &link : topo_data.links) {
    const std::vector<std::string> *ports = MeshPortsForNpu(link, npu_id);
    if (ports == nullptr) {
      continue;
    }
    saw_edge = true;
    for (const auto &port_str : *ports) {
      int32_t die_id = kInvalidTopoDieId;
      int32_t port = -1;
      if (ParseDiePort(port_str, die_id, port) != SUCCESS) {
        RememberFirstBadPort(port_str, saw_bad_port, first_bad_port);
        continue;
      }
      mesh_port_keys.insert(std::to_string(die_id) + "/" + std::to_string(port));
    }
  }
  if (saw_bad_port) {
    HIXL_EVENT("[CollectFullMeshPortKeys] Skip unparsed fullmesh ports, first_port=%s, npu_id=%d, topo_path=%s",
               first_bad_port.c_str(), npu_id, topo_data.path.c_str());
  }
  if (saw_edge && mesh_port_keys.empty()) {
    HIXL_EVENT("[CollectFullMeshPortKeys] Mesh ports cannot be parsed, first_port=%s, npu_id=%d, topo_path=%s",
               first_bad_port.c_str(), npu_id, topo_data.path.c_str());
  }
}

Status CollectClosPortKeys(const TopoData &topo_data, int32_t npu_id, std::set<std::string> &clos_port_keys) {
  clos_port_keys.clear();
  std::vector<const TopoLink *> clos_links;
  HIXL_CHK_STATUS_RET(CollectMinNetLayerClosLinks(topo_data, npu_id, clos_links),
                      "[CollectClosPortKeys] CollectMinNetLayerClosLinks failed, npu_id=%d, topo_path=%s", npu_id,
                      topo_data.path.c_str());
  bool saw_bad_port = false;
  std::string first_bad_port;
  for (const TopoLink *link : clos_links) {
    for (const auto &port_str : link->local_a_ports) {
      int32_t die_id = kInvalidTopoDieId;
      int32_t port = -1;
      if (ParseDiePort(port_str, die_id, port) != SUCCESS) {
        RememberFirstBadPort(port_str, saw_bad_port, first_bad_port);
        continue;
      }
      clos_port_keys.insert(std::to_string(die_id) + "/" + std::to_string(port));
    }
  }
  if (saw_bad_port) {
    HIXL_EVENT("[CollectClosPortKeys] Skip unparsed CLOS ports, first_port=%s, npu_id=%d, topo_path=%s",
               first_bad_port.c_str(), npu_id, topo_data.path.c_str());
  }
  return SUCCESS;
}

Status AppendSelfClosRootInfo(int32_t phy_dev_id, const TopoData &topo_data,
                              std::map<int32_t, NpuRootInfo> &npu_rootinfos, std::vector<UrmaDevice> &self_devices) {
  int32_t clos_die_id = kInvalidTopoDieId;
  HIXL_CHK_STATUS_RET(ResolveClosDieIdFromTopo(topo_data, phy_dev_id, clos_die_id),
                      "[BuildNpuRootinfos] Failed to resolve CLOS die from topo, npu_id=%d, topo_path=%s", phy_dev_id,
                      topo_data.path.c_str());
  std::set<std::string> clos_port_keys;
  HIXL_CHK_STATUS_RET(CollectClosPortKeys(topo_data, phy_dev_id, clos_port_keys),
                      "[BuildNpuRootinfos] CollectClosPortKeys failed, npu_id=%d, topo_path=%s", phy_dev_id,
                      topo_data.path.c_str());
  HIXL_CHK_STATUS_RET(LoadNpuUrmaDevices(phy_dev_id, self_devices),
                      "[BuildNpuRootinfos] Failed to collect CLOS root info, npu_id=%d, topo_path=%s", phy_dev_id,
                      topo_data.path.c_str());
  NpuRootInfo clos_info;
  FillNpuClosRootInfo(self_devices, clos_die_id, clos_port_keys, clos_info);
  if (!clos_info.clos_pg_eids.empty()) {
    npu_rootinfos[phy_dev_id].clos_pg_eids = std::move(clos_info.clos_pg_eids);
  }
  return SUCCESS;
}

static Status AppendSelfMeshPorts(int32_t phy_dev_id, int32_t self_id, const TopoData &topo_data,
                                  const std::vector<UrmaDevice> &self_devices,
                                  std::map<int32_t, NpuRootInfo> &npu_rootinfos) {
  std::set<std::string> mesh_port_keys;
  CollectFullMeshPortKeys(topo_data, self_id, mesh_port_keys);
  if (mesh_port_keys.empty()) {
    HIXL_EVENT("[BuildNpuRootinfos] No mesh port in topo, phy_dev_id=%d, self_id=%d, topo_path=%s", phy_dev_id, self_id,
               topo_data.path.c_str());
    return SUCCESS;
  }
  NpuRootInfo mesh_info;
  HIXL_CHK_STATUS_RET(FillNpuMeshRootInfo(self_devices, mesh_port_keys, mesh_info),
                      "[BuildNpuRootinfos] Fullmesh port EID is not unique, phy_dev_id=%d, self_id=%d, topo_path=%s",
                      phy_dev_id, self_id, topo_data.path.c_str());
  if (mesh_info.port_to_eid.empty()) {
    HIXL_EVENT("[BuildNpuRootinfos] No mesh port EID matched, phy_dev_id=%d, self_id=%d, topo_path=%s", phy_dev_id,
               self_id, topo_data.path.c_str());
    return SUCCESS;
  }
  npu_rootinfos[phy_dev_id].port_to_eid = std::move(mesh_info.port_to_eid);
  return SUCCESS;
}

Status BuildNpuRootinfos(int32_t phy_dev_id, const TopoData &topo_data, Fm16SpodSnapshot &snapshot,
                         std::map<int32_t, NpuRootInfo> &npu_rootinfos) {
  npu_rootinfos.clear();
  int32_t self_id = phy_dev_id;
  HIXL_CHK_STATUS_RET(ResolveSelfTopoId(phy_dev_id, topo_data, snapshot, self_id),
                      "[BuildNpuRootinfos] Failed to resolve self topo id, phy_dev_id=%d", phy_dev_id);
  std::vector<UrmaDevice> self_devices;
  HIXL_CHK_STATUS_RET(AppendSelfClosRootInfo(phy_dev_id, topo_data, npu_rootinfos, self_devices),
                      "[BuildNpuRootinfos] AppendSelfClosRootInfo failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(AppendSelfMeshPorts(phy_dev_id, self_id, topo_data, self_devices, npu_rootinfos),
                      "[BuildNpuRootinfos] AppendSelfMeshPorts failed, phy_dev_id=%d, self_id=%d", phy_dev_id, self_id);
  HIXL_LOGI("Built rootinfo for phy_dev_id=%d, self_id=%d", phy_dev_id, self_id);
  return SUCCESS;
}

namespace {
struct ClosPgCollectResult {
  std::string plane_pg_0_eid;
  std::string plane_pg_1_eid;
};

Status CollectClosPgEids(const std::map<int32_t, NpuRootInfo> &npu_rootinfos, int32_t phy_dev_id,
                         ClosPgCollectResult &result) {
  auto self_it = npu_rootinfos.find(phy_dev_id);
  if (self_it == npu_rootinfos.end()) {
    HIXL_EVENT("[CollectClosPgEids] No rootinfo for phy_dev_id=%d, skip CLOS planes", phy_dev_id);
    return SUCCESS;
  }

  // rootinfo_builder already filters: clos_pg_eids[0]=plane_pg_0, [1]=plane_pg_1.
  // Mesh-only is allowed: no CLOS PG means no D2U/H2U, not a hard failure.
  const auto &pg_eids = self_it->second.clos_pg_eids;
  if (pg_eids.empty()) {
    HIXL_LOGI("[CollectClosPgEids] No CLOS PG EID for phy_dev_id:%d, skip CLOS planes", phy_dev_id);
    return SUCCESS;
  }
  result.plane_pg_0_eid = pg_eids[0].eid;
  if (pg_eids.size() >= kSecondElementSize) {
    result.plane_pg_1_eid = pg_eids[kPgEidSecondIndex].eid;
  }
  HIXL_LOGI("plane_pg_0_eid=%s die_id=%d, plane_pg_1_eid=%s die_id=%d", result.plane_pg_0_eid.c_str(),
            pg_eids[0].die_id, result.plane_pg_1_eid.empty() ? "(none)" : result.plane_pg_1_eid.c_str(),
            pg_eids.size() >= kSecondElementSize ? pg_eids[kPgEidSecondIndex].die_id : -1);
  return SUCCESS;
}
}  // namespace

Status GenerateD2UEdges(const std::string &plane_pg_0_eid, const std::string &plane_pg_1_eid,
                        std::vector<EndpointConfig> &d2u_edges) {
  // Emit both planes when both CLOS PG EIDs exist; do not drop plane_pg_1.
  if (!plane_pg_0_eid.empty()) {
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = plane_pg_0_eid;
    edge.placement = kPlacementDevice;
    edge.plane = kPlanePg0;
    d2u_edges.push_back(edge);
  }
  if (!plane_pg_1_eid.empty()) {
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = plane_pg_1_eid;
    edge.placement = kPlacementDevice;
    edge.plane = kPlanePg1;
    d2u_edges.push_back(edge);
  }
  return SUCCESS;
}

Status GenerateH2UEdges(const std::string &host_pg_eid, const std::string &plane_pg_0_eid,
                        const std::string &plane_pg_1_eid, std::vector<EndpointConfig> &h2u_edges) {
  if (plane_pg_0_eid.empty() && plane_pg_1_eid.empty()) {
    HIXL_LOGI("[H2U] No CLOS plane PG EID, skip H2U");
    return SUCCESS;
  }
  // host_pg_eid (8-port PG) is computed in GenerateRouteDataViaDsmi and passed in
  HIXL_CHK_BOOL_RET_STATUS(!host_pg_eid.empty(), FAILED, "[H2U] host_pg_eid is empty");
  HIXL_LOGI("[H2U] Using Host PG EID: %s", host_pg_eid.c_str());
  if (!plane_pg_0_eid.empty()) {
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = host_pg_eid;
    edge.placement = kPlacementHost;
    edge.plane = kPlanePg0;
    h2u_edges.push_back(edge);
  }
  if (!plane_pg_1_eid.empty()) {
    EndpointConfig edge;
    edge.protocol = kProtocolUbCtp;
    edge.comm_id = host_pg_eid;
    edge.placement = kPlacementHost;
    edge.plane = kPlanePg1;
    h2u_edges.push_back(edge);
  }
  return SUCCESS;
}

namespace {
// Collect edges that do not need route_data (D2D direct + D2U gateway); generated first.
Status CollectForwardEdges(const TopoData &topo_data, const std::map<int32_t, NpuRootInfo> &npu_rootinfos,
                           int32_t phy_dev_id, Fm16SpodSnapshot &snapshot, const ClosPgCollectResult &clos_pg,
                           std::vector<EndpointConfig> &all_edges) {
  if (!topo_data.links.empty() && !npu_rootinfos.empty()) {
    std::vector<EndpointConfig> edges;
    HIXL_CHK_STATUS_RET(GenerateD2DEdgesWithSpod(topo_data, npu_rootinfos, phy_dev_id, snapshot, edges),
                        "[CollectForwardEdges] GenerateD2DEdges failed, phy_dev_id=%d", phy_dev_id);
    all_edges.insert(all_edges.end(), edges.begin(), edges.end());
  }
  if (!clos_pg.plane_pg_0_eid.empty() || !clos_pg.plane_pg_1_eid.empty()) {
    std::vector<EndpointConfig> edges;
    HIXL_CHK_STATUS_RET(GenerateD2UEdges(clos_pg.plane_pg_0_eid, clos_pg.plane_pg_1_eid, edges),
                        "[CollectForwardEdges] GenerateD2UEdges failed, phy_dev_id=%d", phy_dev_id);
    all_edges.insert(all_edges.end(), edges.begin(), edges.end());
  }
  return SUCCESS;
}

// Collect edges that depend on route_data (H2U / H2D / D2H); call only after route_data succeeds.
Status CollectRouteDependentEdges(const RouteGenResult &route_gen_result, int32_t phy_dev_id,
                                  const ClosPgCollectResult &clos_pg, std::vector<EndpointConfig> &all_edges) {
  std::vector<EndpointConfig> edges;
  HIXL_CHK_STATUS_RET(
      GenerateH2UEdges(route_gen_result.host_pg_eid, clos_pg.plane_pg_0_eid, clos_pg.plane_pg_1_eid, edges),
      "[CollectRouteDependentEdges] GenerateH2UEdges failed, phy_dev_id:%d", phy_dev_id);
  all_edges.insert(all_edges.end(), edges.begin(), edges.end());

  if (!route_gen_result.route_data.entries.empty()) {
    edges.clear();
    HIXL_CHK_STATUS_RET(GenerateH2DEdges(route_gen_result.route_data, edges),
                        "[CollectRouteDependentEdges] GenerateH2DEdges failed, phy_dev_id:%d", phy_dev_id);
    all_edges.insert(all_edges.end(), edges.begin(), edges.end());
    edges.clear();
    HIXL_CHK_STATUS_RET(GenerateD2HEdges(route_gen_result.route_data, phy_dev_id, edges),
                        "[CollectRouteDependentEdges] GenerateD2HEdges failed, phy_dev_id:%d", phy_dev_id);
    all_edges.insert(all_edges.end(), edges.begin(), edges.end());
  }
  return SUCCESS;
}

struct LocalCommResBuildCtx {
  int32_t phy_dev_id;
  bool is_server;
  const TopoData &topo_data;
  RouteGenResult &route_gen_result;
  LocalCommResGenerateMode mode;
  const std::string &user_local_comm_res;
  Fm16SpodSnapshot &spod;
};

static std::string JsonLogPreview(const nlohmann::json &value) {
  constexpr size_t kMaxJsonLogPreviewLength = 128U;
  std::string text = value.dump();
  if (text.size() > kMaxJsonLogPreviewLength) {
    text.resize(kMaxJsonLogPreviewLength);
    text += "...";
  }
  return text;
}

Status ParseUserProvidedServerId(const std::string &user_local_comm_res, std::string &server_id) {
  server_id.clear();
  if (user_local_comm_res.empty()) {
    return SUCCESS;
  }
  nlohmann::json config;
  try {
    config = nlohmann::json::parse(user_local_comm_res);
  } catch (const nlohmann::json::exception &e) {
    HIXL_CHK_BOOL_RET_STATUS(false, PARAM_INVALID, "[ParseUserProvidedServerId] Invalid user local_comm_res JSON: %s",
                             e.what());
  }
  HIXL_CHK_BOOL_RET_STATUS(config.is_object(), PARAM_INVALID,
                           "[ParseUserProvidedServerId] user local_comm_res JSON root must be an object, type=%s",
                           config.type_name());
  if (!config.contains("server_id")) {
    return SUCCESS;
  }
  const auto &server_id_json = config["server_id"];
  const std::string server_id_preview = JsonLogPreview(server_id_json);
  HIXL_CHK_BOOL_RET_STATUS(server_id_json.is_string(), PARAM_INVALID,
                           "[ParseUserProvidedServerId] invalid server_id=%s (type=%s), expect string",
                           server_id_preview.c_str(), server_id_json.type_name());
  server_id = server_id_json.get<std::string>();
  return SUCCESS;
}

Status ResolveHostIpServerId(int32_t phy_dev_id, std::string &host_ip) {
  HIXL_CHK_STATUS_RET(EngineMd::GetLocalHostIp(host_ip),
                      "[ResolveLocalCommResServerId] GetLocalHostIp failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_BOOL_RET_STATUS(!host_ip.empty(), FAILED,
                           "[ResolveLocalCommResServerId] GetLocalHostIp returned empty, phy_dev_id=%d", phy_dev_id);
  return SUCCESS;
}

bool IsHostEdge(const EndpointConfig &edge) {
  return edge.placement == kPlacementHost;
}

Status ApplyUniformServerId(const std::string &server_id, LocalCommRes &local_comm_res) {
  local_comm_res.server_id = server_id;
  for (auto &edge : local_comm_res.endpoint_list) {
    edge.server_id = server_id;
  }
  return SUCCESS;
}

Status FillFm16ServerIds(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot, LocalCommRes &local_comm_res) {
  HIXL_CHK_STATUS_RET(LoadFm16SpodOnce(phy_dev_id, snapshot),
                      "[ResolveLocalCommResServerId] SPOD info is unavailable, phy_dev_id=%d", phy_dev_id);
  const std::string device_server_id = std::to_string(snapshot.super_pod_id);
  bool has_host_edges = false;
  for (const auto &edge : local_comm_res.endpoint_list) {
    if (IsHostEdge(edge)) {
      has_host_edges = true;
      break;
    }
  }
  std::string host_ip;
  if (has_host_edges) {
    HIXL_CHK_STATUS_RET(ResolveHostIpServerId(phy_dev_id, host_ip),
                        "[ResolveLocalCommResServerId] failed to resolve host ip, phy_dev_id=%d", phy_dev_id);
  }
  local_comm_res.server_id = has_host_edges ? host_ip : device_server_id;
  for (auto &edge : local_comm_res.endpoint_list) {
    edge.server_id = IsHostEdge(edge) ? host_ip : device_server_id;
  }
  HIXL_LOGI("[ResolveLocalCommResServerId] FM16 server_id=%s, device_server_id=%s, has_host_edges=%d",
            local_comm_res.server_id.c_str(), device_server_id.c_str(), static_cast<int32_t>(has_host_edges));
  return SUCCESS;
}

Status ResolveLocalCommResServerId(const LocalCommResBuildCtx &ctx, LocalCommRes &local_comm_res) {
  std::string server_id;
  HIXL_CHK_STATUS_RET(ParseUserProvidedServerId(ctx.user_local_comm_res, server_id),
                      "[ResolveLocalCommResServerId] Failed to parse user server_id");
  if (!server_id.empty()) {
    HIXL_LOGI("[ResolveLocalCommResServerId] using user-provided server_id");
    return ApplyUniformServerId(server_id, local_comm_res);
  }
  if (ctx.topo_data.is_fm16) {
    return FillFm16ServerIds(ctx.phy_dev_id, ctx.spod, local_comm_res);
  }
  HIXL_CHK_STATUS_RET(ResolveHostIpServerId(ctx.phy_dev_id, server_id),
                      "[ResolveLocalCommResServerId] Failed to resolve host ip as server_id, phy_dev_id=%d",
                      ctx.phy_dev_id);
  return ApplyUniformServerId(server_id, local_comm_res);
}

void StampGeneratedLocalIds(int32_t phy_dev_id, int32_t self_id, std::vector<EndpointConfig> &edges) {
  for (auto &edge : edges) {
    if (edge.placement != kPlacementDevice) {
      continue;
    }
    if (edge.device_info.phy_device_id < 0) {
      edge.device_info.phy_device_id = phy_dev_id;
    }
    if (edge.device_info.local_id < 0) {
      edge.device_info.local_id = self_id;
    }
  }
}

Status GenerateRouteDataFromTopo(int32_t phy_dev_id, const TopoData &topo_data, bool is_server, RouteGenResult &result);

Status CollectLocalCommResEdges(LocalCommResBuildCtx &ctx, std::vector<EndpointConfig> &all_edges) {
  std::map<int32_t, NpuRootInfo> npu_rootinfos;
  HIXL_CHK_STATUS_RET(BuildNpuRootinfos(ctx.phy_dev_id, ctx.topo_data, ctx.spod, npu_rootinfos),
                      "[BuildLocalCommResResult] BuildNpuRootinfos failed, phy_dev_id=%d", ctx.phy_dev_id);

  ClosPgCollectResult clos_pg_result;
  HIXL_CHK_STATUS_RET(CollectClosPgEids(npu_rootinfos, ctx.phy_dev_id, clos_pg_result),
                      "[BuildLocalCommResResult] Failed to collect CLOS PG EIDs, phy_dev_id=%d", ctx.phy_dev_id);

  HIXL_CHK_STATUS_RET(
      CollectForwardEdges(ctx.topo_data, npu_rootinfos, ctx.phy_dev_id, ctx.spod, clos_pg_result, all_edges),
      "[BuildLocalCommResResult] CollectForwardEdges failed, phy_dev_id=%d", ctx.phy_dev_id);

  // Only kDeviceAndHost (caller passed ub_ctp:host) generates route_data and host edges;
  // route_data is a hard dependency of host edges, so generation failure is fatal.
  if (ctx.mode == LocalCommResGenerateMode::kDeviceAndHost) {
    HIXL_CHK_STATUS_RET(GenerateRouteDataFromTopo(ctx.phy_dev_id, ctx.topo_data, ctx.is_server, ctx.route_gen_result),
                        "[BuildLocalCommResResult] GenerateRouteDataFromTopo failed, phy_dev_id=%d", ctx.phy_dev_id);
    HIXL_CHK_STATUS_RET(CollectRouteDependentEdges(ctx.route_gen_result, ctx.phy_dev_id, clos_pg_result, all_edges),
                        "[BuildLocalCommResResult] CollectRouteDependentEdges failed, phy_dev_id=%d", ctx.phy_dev_id);
  }

  HIXL_CHK_BOOL_RET_STATUS(!all_edges.empty(), PARAM_INVALID,
                           "No endpoint edges generated, phy_dev_id=%d, mode=%d, topo_links=%zu", ctx.phy_dev_id,
                           static_cast<int>(ctx.mode), ctx.topo_data.links.size());
  return SUCCESS;
}

Status FillLocalCommResOutput(int32_t phy_dev_id, Fm16SpodSnapshot &snapshot, std::vector<EndpointConfig> &all_edges,
                              LocalCommRes &local_comm_res) {
  std::string net_instance_id;
  if (snapshot.loaded) {
    net_instance_id = std::string(kNetInstancePrefix) + std::to_string(snapshot.super_pod_id);
  } else {
    HIXL_CHK_STATUS_RET(GetClosNetInstanceId(phy_dev_id, net_instance_id),
                        "[BuildLocalCommResResult] GetClosNetInstanceId failed, phy_dev_id=%d", phy_dev_id);
  }

  local_comm_res.version = "1.3";
  local_comm_res.net_instance_id = net_instance_id;
  local_comm_res.endpoint_list = std::move(all_edges);
  for (auto &ep : local_comm_res.endpoint_list) {
    ep.net_instance_id = net_instance_id;
  }

  HIXL_LOGI("GenerateLocalCommRes result: version=%s, net_instance_id=%s, endpoints=%zu",
            local_comm_res.version.c_str(), local_comm_res.net_instance_id.c_str(),
            local_comm_res.endpoint_list.size());
  LogEndpointList(local_comm_res.endpoint_list);
  return SUCCESS;
}

// Assemble LocalCommRes internally
Status BuildLocalCommResResult(LocalCommResBuildCtx &ctx, LocalCommRes &local_comm_res) {
  // Unload the DCMI handle on every exit path (idempotent)
  HIXL_DISMISSABLE_GUARD(dcmi, []() { DcmiProxy::UnloadDcmi(); });

  std::vector<EndpointConfig> all_edges;
  HIXL_CHK_STATUS_RET(CollectLocalCommResEdges(ctx, all_edges),
                      "[BuildLocalCommResResult] CollectLocalCommResEdges failed, phy_dev_id=%d", ctx.phy_dev_id);
  // self_id is used as local_id for all device edges and the top-level local_id.
  int32_t self_id = ctx.phy_dev_id;
  if (ctx.topo_data.is_fm16) {
    HIXL_CHK_STATUS_RET(TopoIdFromSpodSnapshot(ctx.phy_dev_id, ctx.spod, self_id),
                        "[BuildLocalCommResResult] failed to resolve FM16 self id, phy_dev_id=%d", ctx.phy_dev_id);
  }
  StampGeneratedLocalIds(ctx.phy_dev_id, self_id, all_edges);
  HIXL_CHK_STATUS_RET(FillLocalCommResOutput(ctx.phy_dev_id, ctx.spod, all_edges, local_comm_res),
                      "[BuildLocalCommResResult] FillLocalCommResOutput failed, phy_dev_id=%d", ctx.phy_dev_id);
  local_comm_res.local_id = self_id;
  HIXL_CHK_STATUS_RET(ResolveLocalCommResServerId(ctx, local_comm_res),
                      "[BuildLocalCommResResult] ResolveLocalCommResServerId failed, phy_dev_id=%d", ctx.phy_dev_id);
  HIXL_LOGI("[BuildLocalCommResResult] server_id=%s", local_comm_res.server_id.c_str());
  return SUCCESS;
}
}  // namespace

namespace {

Status ResolveTopoPathAndParse(int32_t phy_dev_id, const std::string &topo_path, TopoData &topo_data) {
  std::string resolved_topo_path = topo_path;
  if (resolved_topo_path.empty()) {
    HIXL_CHK_STATUS_RET(ResolveDefaultLocalCommResPaths(phy_dev_id, resolved_topo_path),
                        "[GenerateRouteDataViaDsmi] ResolveDefaultLocalCommResPaths failed, phy_dev_id=%d", phy_dev_id);
  }
  HIXL_CHK_STATUS_RET(ParseTopoFile(resolved_topo_path, topo_data),
                      "[GenerateRouteDataViaDsmi] ParseTopoFile failed, topo_path=%s", resolved_topo_path.c_str());
  return SUCCESS;
}

Status LoadUrmaMapsAndHostPgEid(int32_t phy_dev_id, std::map<std::string, std::string> &ub_name_to_eid,
                                RouteGenResult &result) {
  std::string cmd_output;
  HIXL_CHK_STATUS_RET(DefaultUrmaAdminExec("show", cmd_output),
                      "[GenerateRouteDataFromTopo] Call api:DefaultUrmaAdminExec failed, phy_dev_id=%d", phy_dev_id);
  HIXL_LOGD("[GenerateRouteDataFromTopo] urma_admin show output: %s", cmd_output.c_str());

  std::vector<UrmaEidEntry> all_entries;
  HIXL_CHK_STATUS_RET(ParseUrmaAdminOutput(cmd_output, all_entries),
                      "[GenerateRouteDataFromTopo] ParseUrmaAdminOutput failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(BuildUbDevNameToEidMap(all_entries, ub_name_to_eid),
                      "[GenerateRouteDataFromTopo] BuildUbDevNameToEidMap failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(BuildCpuDieToHostPgEidMap(all_entries, result.cpu_die_to_pg_eid),
                      "[GenerateRouteDataFromTopo] BuildCpuDieToHostPgEidMap failed, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(ComputeHostPgEid(phy_dev_id, result.cpu_die_to_pg_eid, result.host_pg_eid),
                      "[GenerateRouteDataFromTopo] ComputeHostPgEid failed, phy_dev_id=%d", phy_dev_id);
  return SUCCESS;
}

Status GenerateRouteEntriesForRelatedNpus(const std::set<int32_t> &related_npu_ids, const TopoData &topo_data,
                                          bool is_server, const std::map<std::string, std::string> &ub_name_to_eid,
                                          std::vector<RouteEntry> &entries) {
  for (int32_t npu_id : related_npu_ids) {
    int32_t mesh_die_id = kInvalidTopoDieId;
    HIXL_CHK_STATUS_RET(ResolveMeshDieIdFromTopo(topo_data, npu_id, mesh_die_id),
                        "[GenerateRouteDataFromTopo] Failed to resolve mesh die from topo for npu_id=%d, topo_path=%s",
                        npu_id, topo_data.path.c_str());
    HIXL_CHK_BOOL_RET_STATUS(mesh_die_id != kInvalidTopoDieId, FAILED,
                             "[GenerateRouteEntriesForRelatedNpus] Mesh die is unavailable, cannot build H2D/D2H "
                             "remote EID, npu_id=%d, topo_path=%s",
                             npu_id, topo_data.path.c_str());
    RouteEntry entry;
    HIXL_CHK_STATUS_RET(GenerateRouteEntryForNpu(npu_id, mesh_die_id, is_server, ub_name_to_eid, entry),
                        "[GenerateRouteDataFromTopo] Failed to generate route entry for npu_id=%d", npu_id);
    entries.push_back(entry);
  }
  return SUCCESS;
}

void LogRouteGenResult(const RouteGenResult &result) {
  HIXL_LOGI("[GenerateRouteDataFromTopo] Generated %zu route entries:", result.route_data.entries.size());
  for (size_t i = 0; i < result.route_data.entries.size(); ++i) {
    const auto &entry = result.route_data.entries[i];
    HIXL_LOGD("[GenerateRouteDataFromTopo]   [%zu] device_id=%d, local_eid=[%s], remote_eid=[%s]", i, entry.device_id,
              entry.local_eid.c_str(), entry.remote_eid.c_str());
  }
  HIXL_LOGI("[GenerateRouteDataFromTopo] 8-port PG host_pg_eid=%s", result.host_pg_eid.c_str());
}

Status GenerateRouteDataFromTopo(int32_t phy_dev_id, const TopoData &topo_data, bool is_server,
                                 RouteGenResult &result) {
  HIXL_CHK_STATUS_RET(CollectRelatedNpuIds(phy_dev_id, result.related_npu_ids),
                      "[GenerateRouteDataFromTopo] CollectRelatedNpuIds failed, phy_dev_id=%d", phy_dev_id);
  result.route_data.entries.clear();
  result.host_pg_eid.clear();
  result.cpu_die_to_pg_eid.clear();

  std::map<std::string, std::string> ub_name_to_eid;
  HIXL_CHK_STATUS_RET(LoadUrmaMapsAndHostPgEid(phy_dev_id, ub_name_to_eid, result),
                      "[GenerateRouteDataFromTopo] Failed to load urma maps, phy_dev_id=%d", phy_dev_id);
  HIXL_CHK_STATUS_RET(GenerateRouteEntriesForRelatedNpus(result.related_npu_ids, topo_data, is_server, ub_name_to_eid,
                                                         result.route_data.entries),
                      "[GenerateRouteDataFromTopo] Failed to generate route entries, phy_dev_id=%d", phy_dev_id);
  LogRouteGenResult(result);
  return SUCCESS;
}

}  // namespace

// Generate route data via DSMI (UB dev name) + urma_admin + DCMI (device EID).
// local_eid: PG EID from urma_admin matching the UB dev name (H2D/D2H).
// host_pg_eid: 8-port PG EID (H2U), computed from cpu_die_key.
// Mesh die of each NPU comes from topo fullmesh ports; is_server only selects host EID search.
// Deprecated: only used by hixl_tool host_route; will be removed in the next release.
Status GenerateRouteDataViaDsmi(int32_t phy_dev_id, const std::string &topo_path, bool is_server,
                                RouteGenResult &result) {
  TopoData topo_data;
  HIXL_CHK_STATUS_RET(ResolveTopoPathAndParse(phy_dev_id, topo_path, topo_data),
                      "[GenerateRouteDataViaDsmi] Failed to resolve/parse topo, phy_dev_id=%d", phy_dev_id);
  return GenerateRouteDataFromTopo(phy_dev_id, topo_data, is_server, result);
}

Status ResolveDefaultLocalCommResPaths(int32_t phy_dev_id, std::string &topo_path, Fm16SpodSnapshot &snapshot) {
  // 1. Get mainboard_id and pick the topo file from product form.
  uint32_t mainboard_id = 0;
  HIXL_CHK_STATUS_RET(GetMainboardId(phy_dev_id, mainboard_id),
                      "[ResolveDefaultLocalCommResPaths] GetMainboardId failed, phy_dev_id=%d", phy_dev_id);
  uint32_t super_pod_type = 0U;
  HIXL_CHK_STATUS_RET(
      ResolveServerTopoType(phy_dev_id, mainboard_id, snapshot, super_pod_type),
      "[ResolveDefaultLocalCommResPaths] ResolveServerTopoType failed, phy_dev_id=%d, mainboard_id=0x%x", phy_dev_id,
      mainboard_id);
  topo_path = TopoFileFinder::FindTopoFile(kDefaultTopoDir, mainboard_id, super_pod_type);
  std::string topo_file_name;
  const bool has_topo_name = TopoFileFinder::MatchProductForm(mainboard_id, super_pod_type, topo_file_name);
  const std::string expected_path =
      has_topo_name ? std::string(kDefaultTopoDir) + "/" + topo_file_name : std::string(kDefaultTopoDir);
  HIXL_CHK_BOOL_RET_STATUS(!topo_path.empty(), PARAM_INVALID,
                           "Topo file does not exist or cannot be found, mainboard_id=0x%x, topo_path=%s, please "
                           "provide a valid topo file path",
                           mainboard_id, expected_path.c_str());
  return SUCCESS;
}

Status ResolveDefaultLocalCommResPaths(int32_t phy_dev_id, std::string &topo_path) {
  Fm16SpodSnapshot snapshot;
  return ResolveDefaultLocalCommResPaths(phy_dev_id, topo_path, snapshot);
}

Status ResolveDeviceTopoInfo(int32_t phy_dev_id, const std::string &explicit_topo_path, TopoData &topo_data,
                             Fm16SpodSnapshot &snapshot) {
  topo_data = TopoData{};
  snapshot = Fm16SpodSnapshot{};
  std::string resolved_path = explicit_topo_path;
  if (resolved_path.empty()) {
    HIXL_CHK_STATUS_RET(ResolveDefaultLocalCommResPaths(phy_dev_id, resolved_path, snapshot),
                        "[ResolveDeviceTopoInfo] ResolveDefaultLocalCommResPaths failed, phy_dev_id=%d", phy_dev_id);
  }
  HIXL_CHK_STATUS_RET(ParseTopoFile(resolved_path, topo_data),
                      "[ResolveDeviceTopoInfo] ParseTopoFile failed, phy_dev_id=%d, topo_path=%s", phy_dev_id,
                      resolved_path.c_str());
  if (topo_data.is_fm16 && !snapshot.loaded) {
    HIXL_CHK_STATUS_RET(LoadFm16SpodOnce(phy_dev_id, snapshot),
                        "[ResolveDeviceTopoInfo] failed to load FM16 SPOD snapshot, phy_dev_id=%d", phy_dev_id);
  }
  return SUCCESS;
}

namespace {
// A user-supplied LocalCommRes only overrides the std card template when it actually carries an
// endpoint_list. A version-only payload (e.g. {"version":"1.3"}) just requests auto generation and
// must still reach GenerateStdCardLocalCommRes.
Status ParseUserProvidedEndpointList(const std::string &user_local_comm_res, bool &provided) {
  provided = false;
  if (user_local_comm_res.empty()) {
    return SUCCESS;
  }
  nlohmann::json config;
  try {
    config = nlohmann::json::parse(user_local_comm_res);
  } catch (const nlohmann::json::exception &e) {
    HIXL_CHK_BOOL_RET_STATUS(false, PARAM_INVALID, "[ParseUserProvidedEndpointList] Invalid LocalCommRes JSON: %s",
                             e.what());
  }
  HIXL_CHK_BOOL_RET_STATUS(config.is_object(), PARAM_INVALID,
                           "[ParseUserProvidedEndpointList] LocalCommRes must be a JSON object, type=%s",
                           config.type_name());
  auto it = config.find("endpoint_list");
  if (it == config.end()) {
    return SUCCESS;
  }
  HIXL_CHK_BOOL_RET_STATUS(it->is_array(), PARAM_INVALID,
                           "[ParseUserProvidedEndpointList] endpoint_list must be an array, actual type:%s, expect "
                           "type:array",
                           it->type_name());
  provided = !it->empty();
  return SUCCESS;
}

// The standard-card template has its own entry and only emits device edges. ub_ctp:host is ignored
// after one warning; the caller must not drop these edges in the protocol_desc filter.
Status FinishStdCardLocalCommRes(int32_t phy_dev_id, uint32_t mainboard_id, bool user_provided,
                                 LocalCommResGenerateMode mode, LocalCommRes &local_comm_res, bool &done) {
  done = !user_provided && IsStdCardMainboard(mainboard_id);
  if (!done) {
    return SUCCESS;
  }
  if (mode == LocalCommResGenerateMode::kDeviceAndHost) {
    HIXL_LOGW(
        "[GenerateStdCardLocalCommRes] standard card does not support ub_ctp:host, keep device endpoints, "
        "phy_dev_id=%d, mainboard_id=0x%x",
        phy_dev_id, mainboard_id);
  }
  return GenerateStdCardLocalCommRes(phy_dev_id, mainboard_id, local_comm_res);
}
}  // namespace

Status GenerateLocalCommRes(int32_t phy_dev_id, LocalCommResGenerateMode mode, LocalCommRes &local_comm_res) {
  return GenerateLocalCommRes(phy_dev_id, mode, "", local_comm_res);
}

static Status GenerateLocalCommResWithSpod(int32_t phy_dev_id, const std::string &topo_path,
                                           LocalCommResGenerateMode mode, const std::string &user_local_comm_res,
                                           const Fm16SpodSnapshot &snapshot, LocalCommRes &local_comm_res);

Status GenerateLocalCommRes(int32_t phy_dev_id, LocalCommResGenerateMode mode, const std::string &user_local_comm_res,
                            LocalCommRes &local_comm_res) {
  // Standard-card fullmesh is fixed by phy id and does not need a topo file on disk.
  uint32_t mainboard_id = 0U;
  HIXL_CHK_STATUS_RET(GetMainboardId(phy_dev_id, mainboard_id),
                      "[GenerateLocalCommRes] GetMainboardId failed, phy_dev_id=%d", phy_dev_id);
  bool user_provided = false;
  HIXL_CHK_STATUS_RET(ParseUserProvidedEndpointList(user_local_comm_res, user_provided),
                      "[GenerateLocalCommRes] ParseUserProvidedEndpointList failed");
  bool std_card_done = false;
  HIXL_CHK_STATUS_RET(
      FinishStdCardLocalCommRes(phy_dev_id, mainboard_id, user_provided, mode, local_comm_res, std_card_done),
      "[GenerateLocalCommRes] standard card generation failed, phy_dev_id=%d", phy_dev_id);
  if (std_card_done) {
    return SUCCESS;
  }
  Fm16SpodSnapshot snapshot;
  std::string topo_path;
  HIXL_CHK_STATUS_RET(ResolveDefaultLocalCommResPaths(phy_dev_id, topo_path, snapshot),
                      "[GenerateLocalCommRes] ResolveDefaultLocalCommResPaths failed, phy_dev_id=%d", phy_dev_id);
  return GenerateLocalCommResWithSpod(phy_dev_id, topo_path, mode, user_local_comm_res, snapshot, local_comm_res);
}

Status GenerateLocalCommRes(int32_t phy_dev_id, const std::string &topo_path, LocalCommResGenerateMode mode,
                            LocalCommRes &local_comm_res) {
  return GenerateLocalCommRes(phy_dev_id, topo_path, mode, "", local_comm_res);
}

static Status GenerateLocalCommResWithSpod(int32_t phy_dev_id, const std::string &topo_path,
                                           LocalCommResGenerateMode mode, const std::string &user_local_comm_res,
                                           const Fm16SpodSnapshot &snapshot, LocalCommRes &local_comm_res) {
  // 1. Get product form
  uint32_t mainboard_id = 0;
  HIXL_CHK_STATUS_RET(GetMainboardId(phy_dev_id, mainboard_id),
                      "[GenerateLocalCommRes] GetMainboardId failed, phy_dev_id=%d", phy_dev_id);
  bool user_provided = false;
  HIXL_CHK_STATUS_RET(ParseUserProvidedEndpointList(user_local_comm_res, user_provided),
                      "[GenerateLocalCommRes] ParseUserProvidedEndpointList failed");
  bool std_card_done = false;
  HIXL_CHK_STATUS_RET(
      FinishStdCardLocalCommRes(phy_dev_id, mainboard_id, user_provided, mode, local_comm_res, std_card_done),
      "[GenerateLocalCommRes] standard card generation failed, phy_dev_id=%d", phy_dev_id);
  if (std_card_done) {
    return SUCCESS;
  }
  // Whether this is a Server product form
  bool is_server = TopoFileFinder::IsProductServer(mainboard_id);

  // 2. Parse topo and collect related NPUs
  TopoData topo_data;
  RouteGenResult route_gen_result;
  HIXL_CHK_STATUS_RET(ParseTopoFile(topo_path, topo_data),
                      "[GenerateLocalCommRes] ParseTopoFile failed, phy_dev_id=%d, topo_path=%s", phy_dev_id,
                      topo_path.c_str());
  HIXL_EVENT("Use topo file, mainboard_id=0x%x, topo_path=%s", mainboard_id, topo_data.path.c_str());

  // 3. Assemble result (D2D/D2U first; route_data and host edges only in kDeviceAndHost).
  // Later steps may fill SPOD fields. Copy so this parameter can stay const.
  Fm16SpodSnapshot spod_snapshot = snapshot;
  LocalCommResBuildCtx ctx{phy_dev_id, is_server,           topo_data,    route_gen_result,
                           mode,       user_local_comm_res, spod_snapshot};
  return BuildLocalCommResResult(ctx, local_comm_res);
}

Status GenerateLocalCommRes(int32_t phy_dev_id, const std::string &topo_path, LocalCommResGenerateMode mode,
                            const std::string &user_local_comm_res, LocalCommRes &local_comm_res) {
  Fm16SpodSnapshot snapshot;
  return GenerateLocalCommResWithSpod(phy_dev_id, topo_path, mode, user_local_comm_res, snapshot, local_comm_res);
}

// An explicit topo path leaves mainboard_id at 0 so the standard-card template is not selected.
// Host EID search still needs the product form, and only that path queries GetMainboardId here.
static Status ResolveIsServerForTopo(int32_t phy_dev_id, uint32_t mainboard_id, LocalCommResGenerateMode mode,
                                     bool &is_server) {
  is_server = false;
  if (mode != LocalCommResGenerateMode::kDeviceAndHost) {
    if (mainboard_id != 0U) {
      is_server = TopoFileFinder::IsProductServer(mainboard_id);
    }
    return SUCCESS;
  }
  uint32_t resolved_id = mainboard_id;
  if (resolved_id == 0U) {
    HIXL_CHK_STATUS_RET(GetMainboardId(phy_dev_id, resolved_id),
                        "[ResolveIsServerForTopo] GetMainboardId failed, phy_dev_id=%d", phy_dev_id);
  }
  is_server = TopoFileFinder::IsProductServer(resolved_id);
  return SUCCESS;
}

Status GenerateLocalCommResFromTopo(const LocalCommResTopoInput &input, LocalCommRes &local_comm_res) {
  const uint32_t mainboard_id = input.topo_data.mainboard_id;
  bool user_provided = false;
  HIXL_CHK_STATUS_RET(ParseUserProvidedEndpointList(input.user_local_comm_res, user_provided),
                      "[GenerateLocalCommResFromTopo] ParseUserProvidedEndpointList failed");
  bool std_card_done = false;
  HIXL_CHK_STATUS_RET(FinishStdCardLocalCommRes(input.phy_dev_id, mainboard_id, user_provided, input.mode,
                                                local_comm_res, std_card_done),
                      "[GenerateLocalCommResFromTopo] standard card generation failed, phy_dev_id=%d",
                      input.phy_dev_id);
  if (std_card_done) {
    return SUCCESS;
  }
  bool is_server = false;
  HIXL_CHK_STATUS_RET(ResolveIsServerForTopo(input.phy_dev_id, mainboard_id, input.mode, is_server),
                      "[GenerateLocalCommResFromTopo] failed to resolve server form, phy_dev_id=%d", input.phy_dev_id);
  RouteGenResult route_gen_result;
  Fm16SpodSnapshot snapshot = input.snapshot;
  LocalCommResBuildCtx ctx{input.phy_dev_id,          is_server, input.topo_data, route_gen_result, input.mode,
                           input.user_local_comm_res, snapshot};
  return BuildLocalCommResResult(ctx, local_comm_res);
}

Status SerializeLocalCommResJson(const LocalCommRes &local_comm_res, std::string &json_str) {
  nlohmann::json j;
  j["version"] = local_comm_res.version;
  j["net_instance_id"] = local_comm_res.net_instance_id;
  if (!local_comm_res.server_id.empty()) {
    j["server_id"] = local_comm_res.server_id;
  }
  if (local_comm_res.local_id >= 0) {
    j["local_id"] = local_comm_res.local_id;
  }
  j["endpoint_list"] = nlohmann::json::array();
  for (const auto &ep : local_comm_res.endpoint_list) {
    nlohmann::json ep_json;
    ep_json["protocol"] = ep.protocol;
    ep_json["comm_id"] = ep.comm_id;
    ep_json["placement"] = ep.placement;
    if (!ep.plane.empty()) {
      ep_json["plane"] = ep.plane;
    }
    if (!ep.dst_eid.empty()) {
      ep_json["dst_eid"] = ep.dst_eid;
    }
    if (!ep.net_instance_id.empty()) {
      ep_json["net_instance_id"] = ep.net_instance_id;
    }
    if (!ep.server_id.empty() && ep.server_id != local_comm_res.server_id) {
      ep_json["server_id"] = ep.server_id;
    }
    j["endpoint_list"].push_back(std::move(ep_json));
  }

  constexpr int32_t kJsonIndent = 2;
  try {
    json_str = j.dump(kJsonIndent);
  } catch (const nlohmann::json::exception &e) {
    HIXL_CHK_BOOL_RET_STATUS(false, FAILED, "[SerializeLocalCommResJson] Failed to dump JSON: %s", e.what());
  }
  return SUCCESS;
}

}  // namespace hixl
