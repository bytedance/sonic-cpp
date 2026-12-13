/*
 * Copyright 2022 ByteDance Inc.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "sonic/writebuffer.h"

#include <gtest/gtest.h>

#include <cstdlib>

#include "sonic/internal/stack.h"
#ifdef SONIC_ENABLE_SERIALIZE_OPT
#include "sonic/sonic.h"
#endif

namespace {

using namespace sonic_json;

TEST(WriteBuffer, CopyControl) {
  WriteBuffer wb;
  wb.Push("hello", 5);
  WriteBuffer wb2(std::move(wb));
  EXPECT_EQ(wb2.Size(), 5);
  EXPECT_TRUE(wb.Empty());

  WriteBuffer wb3;
  wb3 = std::move(wb2);
  EXPECT_EQ(wb3.Size(), 5);
  EXPECT_TRUE(wb.Empty());
}

TEST(WriteBuffer, PushPop) {
  WriteBuffer wb;
  wb.Push("hello", 5);
  EXPECT_EQ(*wb.Top<char>(), 'o');
  wb.Push<char>(' ');
  for (const auto c : {'w', 'o', 'r', 'l', 'd'}) {
    wb.Push<char>(c);
  }
  EXPECT_EQ(*wb.Top<char>(), 'd');
  EXPECT_EQ(wb.Size(), 11);

  wb.Pop<char>(5);
  EXPECT_EQ(*wb.Top<char>(), ' ');
  EXPECT_EQ(wb.Size(), 6);
}

TEST(WriteBuffer, Reserve) {
  WriteBuffer wb;
  wb.Reserve(300);
  EXPECT_EQ(wb.Capacity(), 300);
  // donothing when reserve cap is smaller than current
  wb.Reserve(1);
  EXPECT_EQ(wb.Capacity(), 300);
  wb.Push(std::string(500, 'x').data(), 500);
  EXPECT_TRUE(wb.Size() <= wb.Capacity());
}

#ifdef SONIC_ENABLE_SERIALIZE_OPT
TEST(WriteBuffer, ReleaseBufferTransfersOwnership) {
  WriteBuffer wb;
  wb.Push("a\0b", 3);
  const size_t size = wb.Size();
  const char* original = wb.Begin<char>();
  char* released = wb.ReleaseBuffer();
  ASSERT_EQ(original, released);
  EXPECT_TRUE(wb.Empty());
  EXPECT_EQ(0u, wb.Capacity());
  EXPECT_EQ(nullptr, wb.ReleaseBuffer());
  EXPECT_EQ(nullptr, wb.GrowForString(0));

  wb.Push("new", 3);
  EXPECT_STREQ("new", wb.ToString());
  EXPECT_EQ(std::string("a\0b", 3), std::string(released, size));
  std::free(released);
}

TEST(WriteBuffer, ZeroStringGrowthPreservesEmptyBuffer) {
  WriteBuffer wb(0);
  EXPECT_EQ(wb.Begin<char>(), wb.GrowForString(0));
  EXPECT_EQ(0u, wb.Capacity());
  wb.Push<char>('a');
  EXPECT_EQ("a", wb.ToStringView());
}

TEST(WriteBuffer, GrowForStringPreservesContentsOnFailure) {
  WriteBuffer wb;
  wb.Push("abc", 3);
  const size_t capacity = wb.Capacity();
  EXPECT_EQ(nullptr, wb.GrowForString(SIZE_MAX));
  EXPECT_EQ(capacity, wb.Capacity());
  EXPECT_EQ("abc", wb.ToStringView());
}

TEST(WriteBuffer, StringGrowthIsOptInPerSerialization) {
  for (const size_t length : {256u, 256u * 1024u}) {
    const std::string value(length, 'x');
    Node node(value.data(), value.size());
    WriteBuffer normal;
    WriteBuffer extra;
    ASSERT_EQ(kErrorNone, node.Serialize(normal));
    ASSERT_EQ(
        kErrorNone,
        node.Serialize<SerializeFlags::kSerializeWriterStringGrowth>(extra));
    EXPECT_EQ(normal.ToStringView(), extra.ToStringView());
    const size_t capacity = normal.Capacity();
    EXPECT_EQ(length == 256 ? capacity : capacity + capacity / 4,
              extra.Capacity());
  }
}
#endif

TEST(WriteBuffer, ToString) {
  {
    WriteBuffer wb;
    wb.Push("hello", 5);
    EXPECT_STREQ(wb.ToString(), "hello");
  }
  {
    WriteBuffer wb;
    wb.Push("", 0);
    EXPECT_STREQ(wb.ToString(), "");
  }
  {
    WriteBuffer wb;
    wb.Push<char>('c');
    EXPECT_STREQ(wb.ToString(), "c");
  }
  // ToString()/ToStringView() must be callable on a const WriteBuffer&:
  // they write the terminator into pre-reserved slack via a `mutable`
  // stack, so the logical observable state does not change.  This
  // preserves v1.x source compatibility for callers that hold a const
  // reference (e.g. CRTP str_impl() methods).
  static_assert(
      std::is_invocable_v<decltype(&WriteBuffer::ToString), const WriteBuffer*>,
      "ToString() must be callable on a const WriteBuffer");
  static_assert(std::is_invocable_v<decltype(&WriteBuffer::ToStringView),
                                    const WriteBuffer*>,
                "ToStringView() must be callable on a const WriteBuffer");
  {
    const WriteBuffer cwb;
    EXPECT_STREQ(cwb.ToString(), "");
  }
  {
    WriteBuffer wb;
    wb.Push<char>('c');
    const WriteBuffer cwb = std::move(wb);
    EXPECT_STREQ(cwb.ToString(), "c");
  }
}

// Reserve must not update cap_ when realloc fails: callers check
// Size() < Capacity() to decide whether writes fit in the backing buffer.
TEST(Stack, ReservePreservesCapOnOom) {
  internal::Stack s(256);
  ASSERT_EQ(256u, s.Capacity());
  constexpr size_t kHuge = static_cast<size_t>(1) << 60;
  s.Reserve(kHuge);
  EXPECT_EQ(256u, s.Capacity());
}

// ToString's fast path must not reallocate when one slack byte already
// covers the terminator: Grow(1) would otherwise fire at Size == Cap - 1
// and invalidate any pointer a prior ToString()/Begin() handed out.
TEST(WriteBuffer, ToStringIsIdempotentWhenCapacityHasSlack) {
  WriteBuffer wb(16);
  const size_t cap_before = wb.Capacity();
  ASSERT_EQ(cap_before, 16u);
  // Per-char pushes avoid Push(s, n)'s Grow(n+1), landing on Size == Cap - 1.
  const char* text = "abcdefghijklmno";
  for (size_t i = 0; i < 15; ++i) wb.Push<char>(text[i]);
  ASSERT_EQ(wb.Size(), 15u);
  ASSERT_EQ(wb.Capacity(), cap_before);

  const char* p1 = wb.ToString();
  EXPECT_STREQ(p1, "abcdefghijklmno");
  EXPECT_EQ(wb.Capacity(), cap_before);
  const char* p2 = wb.ToString();
  EXPECT_EQ(p1, p2);
}

TEST(WriteBuffer, StringSize) {
  {
    WriteBuffer wb;
    wb.Push<char>('c');
    auto s = std::string(wb.ToString(), wb.Size());
    EXPECT_EQ(wb.Size(), 1);
    EXPECT_EQ(s.size(), 1);
    EXPECT_STREQ(s.c_str(), "c");
  }
  {
    WriteBuffer wb;
    auto s = std::string(wb.ToString(), wb.Size());
    EXPECT_EQ(wb.Size(), 0);
    EXPECT_EQ(s.size(), 0);
    EXPECT_STREQ(s.c_str(), "");
  }
}
}  // namespace
