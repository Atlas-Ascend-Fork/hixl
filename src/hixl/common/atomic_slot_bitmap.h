/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#ifndef CANN_HIXL_SRC_HIXL_COMMON_ATOMIC_SLOT_BITMAP_H_
#define CANN_HIXL_SRC_HIXL_COMMON_ATOMIC_SLOT_BITMAP_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace hixl {

// Lock-free occupancy map of a fixed number of slots; a set bit means the slot is taken. A summary level above
// the slot bits keeps one bit per bitmap word telling whether that word still has a free bit, so a claim reaches
// a word with room through the summary instead of walking over the taken words in front of it. Every claim and
// release is an atomic read-modify-write, so callers never need a mutex.
//
// Update order: a claim fills the word first and clears the summary bit afterwards, a release clears the word bit
// first and sets the summary bit afterwards. The summary can therefore be stale in two ways: by reporting room in
// a word that is already full, which a claim skips, or by not yet reporting room in a word that was just freed,
// which the word scan at the end of TryClaim covers.
class AtomicSlotBitmap {
 public:
  // Prepares the given number of slots, all free. A count of 0 leaves the bitmap empty.
  void Init(uint32_t slot_count);
  // Releases the memory of both levels.
  void Reset();

  // Claims a free slot, starting the search at the word that served the previous claim. Returns the slot index,
  // or -1 when every slot is taken.
  int32_t TryClaim();
  // Frees a slot. Returns false when the slot was already free.
  bool Release(uint32_t index);
  // Claims every free slot and appends the indices to claimed, which keeps them from being claimed again until
  // they are released.
  void ClaimAllFree(std::vector<uint32_t> &claimed);
  bool IsTaken(uint32_t index) const;
  uint32_t SlotCount() const {
    return slot_count_;
  }

 private:
  int32_t ClaimInWord(uint32_t word);
  void ClearSummaryBitIfFull(uint32_t word);
  uint64_t SummaryMask(uint32_t word) const;

  uint32_t slot_count_{0U};
  uint32_t word_count_{0U};
  std::unique_ptr<std::atomic<uint64_t>[]> words_{};
  uint32_t summary_word_count_{0U};
  std::unique_ptr<std::atomic<uint64_t>[]> summary_{};
  // Summary word that served the previous claim, so the search does not always restart at the first one.
  std::atomic<uint32_t> hint_{0U};
};

inline uint64_t AtomicSlotBitmap::SummaryMask(uint32_t word) const {
  return 1ULL << (word % 64U);
}

inline void AtomicSlotBitmap::Init(uint32_t slot_count) {
  slot_count_ = slot_count;
  word_count_ = (slot_count + 63U) / 64U;
  summary_word_count_ = (word_count_ + 63U) / 64U;
  words_.reset();
  summary_.reset();
  hint_.store(0U, std::memory_order_relaxed);
  if (word_count_ == 0U) {
    return;
  }
  words_.reset(new std::atomic<uint64_t>[word_count_]);
  summary_.reset(new std::atomic<uint64_t>[summary_word_count_]);
  for (uint32_t word = 0U; word < word_count_; ++word) {
    words_[word].store(0ULL, std::memory_order_relaxed);
    // Padding bits past slot_count are marked taken so a claim never hands them out as slots.
    const uint32_t used_bits = slot_count - word * 64U;
    if ((word == word_count_ - 1U) && (used_bits < 64U)) {
      words_[word].store(~((1ULL << used_bits) - 1ULL), std::memory_order_relaxed);
    }
  }
  for (uint32_t word = 0U; word < summary_word_count_; ++word) {
    summary_[word].store(0ULL, std::memory_order_relaxed);
  }
  for (uint32_t word = 0U; word < word_count_; ++word) {
    if (words_[word].load(std::memory_order_relaxed) != ~0ULL) {
      summary_[word / 64U].fetch_or(SummaryMask(word), std::memory_order_relaxed);
    }
  }
}

inline void AtomicSlotBitmap::Reset() {
  words_.reset();
  summary_.reset();
  slot_count_ = 0U;
  word_count_ = 0U;
  summary_word_count_ = 0U;
  hint_.store(0U, std::memory_order_relaxed);
}

inline void AtomicSlotBitmap::ClearSummaryBitIfFull(uint32_t word) {
  summary_[word / 64U].fetch_and(~SummaryMask(word), std::memory_order_relaxed);
  // A release may have freed a slot of this word after the claim filled it, and the summary bit of that release
  // must survive the clearing above.
  if (words_[word].load(std::memory_order_relaxed) != ~0ULL) {
    summary_[word / 64U].fetch_or(SummaryMask(word), std::memory_order_relaxed);
  }
}

inline int32_t AtomicSlotBitmap::ClaimInWord(uint32_t word) {
  uint64_t current = words_[word].load(std::memory_order_relaxed);
  while (current != ~0ULL) {
    const uint32_t bit = static_cast<uint32_t>(__builtin_ctzll(~current));
    const uint64_t mask = 1ULL << bit;
    if (words_[word].compare_exchange_weak(current, current | mask, std::memory_order_acq_rel,
                                           std::memory_order_relaxed)) {
      if ((current | mask) == ~0ULL) {
        ClearSummaryBitIfFull(word);
      }
      return static_cast<int32_t>(word * 64U + bit);
    }
  }
  return -1;
}

inline int32_t AtomicSlotBitmap::TryClaim() {
  if (word_count_ == 0U) {
    return -1;
  }
  const uint32_t start = hint_.load(std::memory_order_relaxed) % summary_word_count_;
  for (uint32_t offset = 0U; offset < summary_word_count_; ++offset) {
    const uint32_t summary_word = static_cast<uint32_t>((start + offset) % summary_word_count_);
    // Every bit is tried once; a bit that only looks free is left for the claim that is about to clear it.
    uint64_t pending = summary_[summary_word].load(std::memory_order_relaxed);
    while (pending != 0ULL) {
      const uint32_t bit = static_cast<uint32_t>(__builtin_ctzll(pending));
      pending &= ~(1ULL << bit);
      const int32_t claimed = ClaimInWord(summary_word * 64U + bit);
      if (claimed >= 0) {
        hint_.store(summary_word, std::memory_order_relaxed);
        return claimed;
      }
    }
  }
  // The summary snapshot can be stale: a release that freed a slot after we read its summary bit may not have set
  // that bit yet, so the summary alone can report exhaustion while a slot is free. Scan the words directly so a
  // free slot is never reported as -1; each ClaimInWord is still an atomic CAS, so this never hands out a taken slot.
  for (uint32_t word = 0U; word < word_count_; ++word) {
    const int32_t claimed = ClaimInWord(word);
    if (claimed >= 0) {
      hint_.store(word / 64U, std::memory_order_relaxed);
      return claimed;
    }
  }
  return -1;
}

inline bool AtomicSlotBitmap::Release(uint32_t index) {
  if (index >= slot_count_) {
    return false;
  }
  const uint32_t word = index / 64U;
  const uint64_t mask = 1ULL << (index % 64U);
  const uint64_t previous = words_[word].fetch_and(~mask, std::memory_order_acq_rel);
  if ((previous & mask) == 0ULL) {
    return false;
  }
  if (previous == ~0ULL) {
    summary_[word / 64U].fetch_or(SummaryMask(word), std::memory_order_relaxed);
  }
  return true;
}

inline void AtomicSlotBitmap::ClaimAllFree(std::vector<uint32_t> &claimed) {
  for (uint32_t word = 0U; word < word_count_; ++word) {
    uint64_t previous = words_[word].exchange(~0ULL, std::memory_order_acq_rel);
    while (previous != ~0ULL) {
      const uint32_t bit = static_cast<uint32_t>(__builtin_ctzll(~previous));
      previous |= 1ULL << bit;
      claimed.push_back(word * 64U + bit);
    }
    ClearSummaryBitIfFull(word);
  }
}

inline bool AtomicSlotBitmap::IsTaken(uint32_t index) const {
  if (index >= slot_count_) {
    return false;
  }
  return (words_[index / 64U].load(std::memory_order_relaxed) & (1ULL << (index % 64U))) != 0ULL;
}

}  // namespace hixl

#endif  // CANN_HIXL_SRC_HIXL_COMMON_ATOMIC_SLOT_BITMAP_H_
