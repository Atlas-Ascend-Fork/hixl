/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include "model_config.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <limits>
#include <stdexcept>

#include "nlohmann/json.hpp"

namespace hixl_kv_benchmark {
namespace {

constexpr std::uint64_t kKiB = 1024ULL;
constexpr std::uint64_t kMiB = kKiB * 1024ULL;
constexpr std::uint64_t kGiB = kMiB * 1024ULL;

struct SizeSuffix {
  const char *name;
  std::uint64_t factor;
};

// Size suffixes accepted by ParseByteSizeText, matched case-insensitively after whitespace removal.
constexpr SizeSuffix kSizeSuffixes[] = {
    {"", 1ULL},   {"K", kKiB},   {"KB", kKiB}, {"KIB", kKiB}, {"M", kMiB},
    {"MB", kMiB}, {"MIB", kMiB}, {"G", kGiB},  {"GB", kGiB},  {"GIB", kGiB},
};

std::string RemoveSpaces(std::string value) {
  value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch) != 0; }),
              value.end());
  return value;
}

std::string ToUpper(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
                 [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
  return value;
}

bool LookupSizeSuffix(const std::string &suffix, std::uint64_t *factor) {
  for (const auto &entry : kSizeSuffixes) {
    if (suffix == entry.name) {
      *factor = entry.factor;
      return true;
    }
  }
  return false;
}

[[noreturn]] void ThrowInvalidSize(const std::string &field, const std::string &text) {
  throw std::invalid_argument("invalid " + field + " \"" + text +
                              "\": expected an unsigned integer with an optional suffix K/KB/KiB, M/MB/MiB or "
                              "G/GB/GiB");
}

[[noreturn]] void ThrowSizeOverflow(const std::string &field, const std::string &text) {
  throw std::overflow_error("invalid " + field + " \"" + text + "\": value overflows 64 bits");
}

std::size_t ParseByteSize(const nlohmann::json &value) {
  if (value.is_number_unsigned()) {
    return value.get<std::size_t>();
  }
  if (!value.is_string()) {
    throw std::invalid_argument("bytes_per_key must be an unsigned integer or size string");
  }
  return static_cast<std::size_t>(ParseByteSizeText(value.get<std::string>(), "bytes_per_key"));
}

CacheSpec ParseCacheSpec(const nlohmann::json &cache) {
  CacheSpec spec;
  spec.name = cache.at("name").get<std::string>();
  spec.bytes_per_key = ParseByteSize(cache.at("bytes_per_key"));
  if (cache.contains("max_key_count")) {
    spec.max_key_count = cache.at("max_key_count").get<std::uint64_t>();
    if (spec.max_key_count == 0U) {
      throw std::invalid_argument("max_key_count must be greater than zero when present");
    }
  }
  if (spec.name.empty() || spec.bytes_per_key == 0U) {
    throw std::invalid_argument("cache name and bytes_per_key must be non-empty");
  }
  return spec;
}

LayerSpec ParseLayerTemplate(const nlohmann::json &caches) {
  if (!caches.is_array() || caches.empty()) {
    throw std::invalid_argument("caches_per_layer must be a non-empty array");
  }
  LayerSpec layer;
  for (const auto &cache : caches) {
    layer.caches.push_back(ParseCacheSpec(cache));
  }
  return layer;
}

ModelSpec ParseRepeatedLayerModel(const nlohmann::json &item) {
  const auto layer_count = item.at("layer_count").get<std::uint32_t>();
  if (layer_count == 0U) {
    throw std::invalid_argument("layer_count must be greater than zero");
  }
  const LayerSpec layer_template = ParseLayerTemplate(item.at("caches_per_layer"));
  ModelSpec model;
  model.name = item.at("name").get<std::string>();
  model.tokens_per_key = item.value("tokens_per_key", kDefaultTokensPerKey);
  model.kv_strategy = item.value("kv_strategy", "independent");
  model.layers.assign(layer_count, layer_template);
  return model;
}

ModelSpec ParseExplicitLayerModel(const nlohmann::json &item) {
  ModelSpec model;
  model.name = item.at("name").get<std::string>();
  model.tokens_per_key = item.value("tokens_per_key", kDefaultTokensPerKey);
  model.kv_strategy = item.value("kv_strategy", "independent");
  const auto &layers = item.at("layers");
  if (!layers.is_array() || layers.empty()) {
    throw std::invalid_argument("layers must be a non-empty array");
  }
  for (const auto &layer : layers) {
    model.layers.push_back(ParseLayerTemplate(layer.at("caches")));
  }
  return model;
}

ModelSpec ParseModelSpec(const nlohmann::json &item) {
  ModelSpec model = item.contains("layers") ? ParseExplicitLayerModel(item) : ParseRepeatedLayerModel(item);
  if (model.name.empty() || model.tokens_per_key == 0U || model.layers.empty() || model.BytesPerKey() == 0U) {
    throw std::invalid_argument("invalid model spec");
  }
  return model;
}

}  // namespace

std::uint64_t ParseByteSizeText(const std::string &text, const std::string &field) {
  const std::string upper = ToUpper(RemoveSpaces(text));
  const std::size_t digits_end = upper.find_first_not_of("0123456789");
  const std::string digits = upper.substr(0U, digits_end);
  const std::string suffix = digits_end == std::string::npos ? std::string() : upper.substr(digits_end);
  std::uint64_t factor = 0U;
  if (digits.empty() || !LookupSizeSuffix(suffix, &factor)) {
    ThrowInvalidSize(field, text);
  }
  constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t value = 0U;
  for (const char ch : digits) {
    const auto digit = static_cast<std::uint64_t>(ch - '0');
    if (value > (kMax - digit) / 10U) {
      ThrowSizeOverflow(field, text);
    }
    value = value * 10U + digit;
  }
  if (value != 0U && factor > kMax / value) {
    ThrowSizeOverflow(field, text);
  }
  return value * factor;
}

std::uint64_t CacheSpec::BytesForKey(std::uint64_t key_index) const {
  if (max_key_count != 0U && key_index >= max_key_count) {
    return 0U;
  }
  return static_cast<std::uint64_t>(bytes_per_key);
}

std::uint64_t CacheSpec::BytesForKeys(std::uint64_t key_count) const {
  const auto active_keys = max_key_count == 0U ? key_count : std::min(key_count, max_key_count);
  return active_keys * static_cast<std::uint64_t>(bytes_per_key);
}

std::size_t ModelSpec::BytesPerKey() const {
  return static_cast<std::size_t>(BytesForKey(0U));
}

std::uint64_t ModelSpec::BytesForKey(std::uint64_t key_index) const {
  std::uint64_t total = 0U;
  for (const auto &layer : layers) {
    for (const auto &cache : layer.caches) {
      total += cache.BytesForKey(key_index);
    }
  }
  return total;
}

std::uint64_t ModelSpec::BytesForKeys(std::uint64_t key_count) const {
  std::uint64_t total = 0U;
  for (const auto &layer : layers) {
    for (const auto &cache : layer.caches) {
      total += cache.BytesForKeys(key_count);
    }
  }
  return total;
}

std::uint64_t ModelSpec::TransferBytesForKeys(const std::uint64_t key_count) const {
  std::uint64_t total = 0U;
  for (std::uint64_t key_index = 0U; key_index < key_count; ++key_index) {
    std::vector<KvCacheSlice> slices;
    CollectCacheSlicesForKey(key_index, &slices);
    for (const auto &slice : slices) {
      total += slice.size_bytes;
    }
  }
  return total;
}

void ModelSpec::CollectCacheSlicesForKey(std::uint64_t key_index, std::vector<KvCacheSlice> *out) const {
  if (out == nullptr) {
    return;
  }
  for (std::uint32_t layer_idx = 0U; layer_idx < layers.size(); ++layer_idx) {
    for (const auto &cache : layers[layer_idx].caches) {
      const auto nbytes = cache.BytesForKey(key_index);
      if (nbytes == 0U) {
        continue;
      }
      KvCacheSlice slice;
      slice.key_index = key_index;
      slice.layer_index = layer_idx;
      slice.cache_name = cache.name;
      slice.size_bytes = nbytes;
      out->push_back(slice);
    }
  }
}

std::uint64_t ModelSpec::MaxSliceBytesForKeys(std::uint64_t key_count) const {
  std::uint64_t max_bytes = 0U;
  for (std::uint64_t key_index = 0U; key_index < key_count; ++key_index) {
    std::vector<KvCacheSlice> slices;
    CollectCacheSlicesForKey(key_index, &slices);
    for (const auto &slice : slices) {
      max_bytes = std::max(max_bytes, slice.size_bytes);
    }
  }
  return max_bytes;
}

std::uint64_t ModelSpec::CountTransferSlicesForKeys(std::uint64_t key_count) const {
  std::uint64_t count = 0U;
  for (std::uint64_t key_index = 0U; key_index < key_count; ++key_index) {
    std::vector<KvCacheSlice> slices;
    CollectCacheSlicesForKey(key_index, &slices);
    count += static_cast<std::uint64_t>(slices.size());
  }
  return count;
}

std::vector<ModelSpec> LoadModelSpecsFromJson(const std::string &config_path) {
  std::ifstream in(config_path);
  if (!in.good()) {
    throw std::runtime_error("failed to open model config: " + config_path);
  }
  nlohmann::json root;
  in >> root;
  const auto &models_json = root.at("models");
  if (!models_json.is_array() || models_json.empty()) {
    throw std::invalid_argument("model config must contain a non-empty models array");
  }
  std::vector<ModelSpec> models;
  for (const auto &item : models_json) {
    models.push_back(ParseModelSpec(item));
  }
  return models;
}

const ModelSpec *FindModelSpec(const std::vector<ModelSpec> &models, const std::string &name) {
  const auto it =
      std::find_if(models.begin(), models.end(), [&name](const ModelSpec &spec) { return spec.name == name; });
  return it == models.end() ? nullptr : &(*it);
}

std::vector<std::string> SupportedModelNames(const std::vector<ModelSpec> &models) {
  std::vector<std::string> names;
  for (const auto &model : models) {
    names.push_back(model.name);
  }
  return names;
}

std::uint64_t ParseTokenLength(const std::string &token_length) {
  return ParseByteSizeText(token_length, "token length");
}

}  // namespace hixl_kv_benchmark
