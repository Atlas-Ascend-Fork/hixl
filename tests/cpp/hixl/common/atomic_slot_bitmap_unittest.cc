/**
 * Copyright (c) 2026 Huawei Technologies Co., Ltd.
 * This program is free software, you can redistribute it and/or modify it under the terms and conditions of
 * CANN Open Software License Agreement Version 2.0 (the "License").
 * Please refer to the License for details. You may not use this file except in compliance with the License.
 * THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, EITHER EXPRESS OR IMPLIED,
 * INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT, MERCHANTABILITY, OR FITNESS FOR A PARTICULAR PURPOSE.
 * See LICENSE in the root of the software repository for the full text of the License.
 */

#include <atomic>
#include <cstdint>
#include <random>
#include <set>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "common/atomic_slot_bitmap.h"

namespace hixl {
namespace {

TEST(AtomicSlotBitmapTest, EmptyBitmapNeverClaims) {
  AtomicSlotBitmap bitmap;
  EXPECT_EQ(bitmap.SlotCount(), 0U);
  EXPECT_EQ(bitmap.TryClaim(), -1);
  EXPECT_FALSE(bitmap.Release(0U));
  EXPECT_FALSE(bitmap.IsTaken(0U));
}

TEST(AtomicSlotBitmapTest, ClaimsEverySlotOnceAndReportsExhaustion) {
  constexpr uint32_t kSlots = 100U;  // Not a multiple of 64: the last word carries padding bits.
  AtomicSlotBitmap bitmap;
  bitmap.Init(kSlots);
  EXPECT_EQ(bitmap.SlotCount(), kSlots);
  std::set<int32_t> claimed;
  for (uint32_t i = 0U; i < kSlots; ++i) {
    const int32_t index = bitmap.TryClaim();
    ASSERT_GE(index, 0) << i;
    ASSERT_TRUE(claimed.insert(index).second) << index;
    EXPECT_TRUE(bitmap.IsTaken(static_cast<uint32_t>(index)));
  }
  // The padding bits of the last word are never handed out.
  EXPECT_EQ(bitmap.TryClaim(), -1);

  ASSERT_TRUE(bitmap.Release(37U));
  EXPECT_FALSE(bitmap.IsTaken(37U));
  EXPECT_EQ(bitmap.TryClaim(), 37);
  // Releasing a free slot, or one out of range, is reported and changes nothing.
  EXPECT_FALSE(bitmap.Release(kSlots));
  EXPECT_FALSE(bitmap.Release(kSlots + 64U));
}

TEST(AtomicSlotBitmapTest, FindsFreedSlotBehindTheSearchHint) {
  constexpr uint32_t kSlots = 8192U;  // 128 words, two summary words.
  AtomicSlotBitmap bitmap;
  bitmap.Init(kSlots);
  // Fill every slot, then free and reclaim one of the second summary word so the search hint moves on to it.
  std::vector<uint32_t> parked;
  bitmap.ClaimAllFree(parked);
  ASSERT_EQ(parked.size(), kSlots);
  ASSERT_TRUE(bitmap.Release(4096U));
  ASSERT_EQ(bitmap.TryClaim(), 4096);
  EXPECT_EQ(bitmap.TryClaim(), -1);
  ASSERT_TRUE(bitmap.Release(5U));
  // The only free slot lies behind the hint; the summary level must still lead the claim to it.
  EXPECT_EQ(bitmap.TryClaim(), 5);
  EXPECT_EQ(bitmap.TryClaim(), -1);
}

TEST(AtomicSlotBitmapTest, ClaimAllFreeParksExactlyTheFreeSlots) {
  AtomicSlotBitmap bitmap;
  bitmap.Init(10U);
  ASSERT_EQ(bitmap.TryClaim(), 0);
  ASSERT_EQ(bitmap.TryClaim(), 1);
  std::vector<uint32_t> parked;
  bitmap.ClaimAllFree(parked);
  ASSERT_EQ(parked.size(), 8U);
  for (uint32_t i = 2U; i < 10U; ++i) {
    EXPECT_EQ(parked[i - 2U], i);
  }
  EXPECT_EQ(bitmap.TryClaim(), -1);
  for (const uint32_t index : parked) {
    ASSERT_TRUE(bitmap.Release(index));
  }
  EXPECT_EQ(bitmap.TryClaim(), 2);
}

TEST(AtomicSlotBitmapTest, ResetClearsEverySlot) {
  AtomicSlotBitmap bitmap;
  bitmap.Init(70U);
  ASSERT_GE(bitmap.TryClaim(), 0);
  bitmap.Reset();
  EXPECT_EQ(bitmap.SlotCount(), 0U);
  EXPECT_EQ(bitmap.TryClaim(), -1);
  bitmap.Init(3U);
  EXPECT_EQ(bitmap.TryClaim(), 0);
}

// A release must always make its slot visible to the next claim, whatever the order of earlier claims was.
TEST(AtomicSlotBitmapTest, RandomClaimsAndReleasesStayConsistent) {
  constexpr uint32_t kSlots = 300U;
  AtomicSlotBitmap bitmap;
  bitmap.Init(kSlots);
  std::set<uint32_t> taken;
  std::mt19937 rng(12345U);
  for (uint32_t round = 0U; round < 20000U; ++round) {
    if (taken.empty() || ((rng() % 3U) != 0U)) {
      const int32_t index = bitmap.TryClaim();
      if (taken.size() == kSlots) {
        EXPECT_EQ(index, -1);
        continue;
      }
      ASSERT_GE(index, 0) << round;
      EXPECT_TRUE(taken.insert(static_cast<uint32_t>(index)).second) << round;
      continue;
    }
    const auto it = std::next(taken.begin(), static_cast<long>(rng() % taken.size()));
    ASSERT_TRUE(bitmap.Release(*it));
    taken.erase(it);
    // The slot released above is free now, so a claim cannot report exhaustion.
    const int32_t index = bitmap.TryClaim();
    ASSERT_GE(index, 0) << round;
    EXPECT_TRUE(taken.insert(static_cast<uint32_t>(index)).second) << round;
  }
}

// Runs threads that claim a slot and release it right away. owner records the thread that holds each slot, so a
// slot handed out while another thread still holds it is counted in double_claims.
void RunConcurrentClaimAndRelease(AtomicSlotBitmap &bitmap, std::atomic<int32_t> *owner,
                                  std::atomic<uint32_t> &double_claims) {
  constexpr uint32_t kThreads = 8U;
  constexpr uint32_t kIterations = 4000U;
  std::vector<std::thread> threads;
  for (uint32_t t = 0U; t < kThreads; ++t) {
    threads.emplace_back([&bitmap, owner, &double_claims, t]() {
      for (uint32_t i = 0U; i < kIterations; ++i) {
        const int32_t index = bitmap.TryClaim();
        if (index < 0) {
          continue;
        }
        const int32_t previous = owner[static_cast<size_t>(index)].exchange(static_cast<int32_t>(t));
        if (previous >= 0) {
          ++double_claims;
        }
        // The owner is cleared before the release, otherwise the next claim of the slot would look like a double
        // claim of this one.
        owner[static_cast<size_t>(index)].store(-1);
        EXPECT_TRUE(bitmap.Release(static_cast<uint32_t>(index)));
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
}

// Claims every slot through TryClaim and checks that each one comes out exactly once before the bitmap reports
// exhaustion. Unlike ClaimAllFree this goes through the summary level.
void ExpectEverySlotClaimableOnce(AtomicSlotBitmap &bitmap) {
  std::set<int32_t> claimed;
  for (uint32_t i = 0U; i < bitmap.SlotCount(); ++i) {
    const int32_t index = bitmap.TryClaim();
    ASSERT_GE(index, 0) << i;
    ASSERT_TRUE(claimed.insert(index).second) << index;
  }
  EXPECT_EQ(bitmap.TryClaim(), -1);
}

TEST(AtomicSlotBitmapTest, ConcurrentClaimsNeverHandOutASlotTwice) {
  constexpr uint32_t kSlots = 64U * 3U + 7U;
  AtomicSlotBitmap bitmap;
  bitmap.Init(kSlots);
  std::atomic<int32_t> owner[kSlots];
  for (auto &slot : owner) {
    slot.store(-1);
  }
  std::atomic<uint32_t> double_claims{0U};
  RunConcurrentClaimAndRelease(bitmap, owner, double_claims);
  EXPECT_EQ(double_claims.load(), 0U);
  ExpectEverySlotClaimableOnce(bitmap);
}

// Right next to a full bitmap the summary level can briefly miss a slot that was just freed, because a release
// clears the word bit before it sets the summary bit. This test keeps most of the bitmap parked so the remaining
// words keep switching between full and not full while they are claimed and released.
TEST(AtomicSlotBitmapTest, ConcurrentClaimsOnANearFullBitmapStayConsistent) {
  constexpr uint32_t kSlots = 64U * 3U + 7U;
  AtomicSlotBitmap bitmap;
  bitmap.Init(kSlots);
  std::vector<uint32_t> parked;
  bitmap.ClaimAllFree(parked);
  ASSERT_EQ(parked.size(), kSlots);
  // Free slots spread over the words, including the padded last one.
  const std::set<uint32_t> freed = {0U, 63U, 64U, 100U, 127U, 128U, 190U, 198U};
  for (const uint32_t index : freed) {
    ASSERT_TRUE(bitmap.Release(index));
  }
  std::atomic<int32_t> owner[kSlots];
  for (auto &slot : owner) {
    slot.store(-1);
  }
  std::atomic<uint32_t> double_claims{0U};
  RunConcurrentClaimAndRelease(bitmap, owner, double_claims);
  EXPECT_EQ(double_claims.load(), 0U);
  // The parked slots stayed parked; once they are released every slot is reachable exactly once.
  for (const uint32_t index : parked) {
    EXPECT_EQ(bitmap.IsTaken(index), freed.count(index) == 0U) << index;
  }
  for (const uint32_t index : parked) {
    if (freed.count(index) == 0U) {
      ASSERT_TRUE(bitmap.Release(index));
    }
  }
  ExpectEverySlotClaimableOnce(bitmap);
}

}  // namespace
}  // namespace hixl
