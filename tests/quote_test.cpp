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

#include <gtest/gtest.h>
#include <sonic/internal/arch/simd_quote.h>

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace sonic_json;
using namespace sonic_json::internal;

typedef struct quoteTests {
  std::string input;
  std::string expect;
} quoteTests;

template <SerializeFlags flags = SerializeFlags::kSerializeDefault>
void TestQuote(const std::string& input, const std::string& expect) {
  size_t n = input.size();
  auto buf = std::unique_ptr<char[]>(new char[(n + 2) * 6 + 32]);
  char* end = Quote<flags>(input.data(), n, buf.get());
  EXPECT_EQ(std::string(buf.get(), end), expect);
}

void TestQuoteEscapeEmoji(const char* input, size_t n,
                          const std::string& expect) {
  auto buf = std::unique_ptr<char[]>(new char[(n + 2) * 12 + 32]);
  char* end = Quote<SerializeFlags::kSerializeEscapeEmoji>(input, n, buf.get());
  EXPECT_EQ(std::string(buf.get(), end - buf.get()), expect);
}

TEST(Quote, Normal) {
  std::vector<quoteTests> tests = {
      {"", "\"\""},
      {"a", "\"a\""},
      {"\"", "\"\\\"\""},
      {"\\", "\"\\\\\""},
      {
          "\u666fhello\b\f\n\r\t\\\"world",
          R"("景hello\b\f\n\r\t\\\"world")",
      },
      {
          "<a href=\"http://twitter.com/download/iphone\" "
          "rel=\"nofollow\">Twitter for iPhone</a>",
          R"("<a href=\"http://twitter.com/download/iphone\" rel=\"nofollow\">Twitter for iPhone</a>")",
      }};
  for (const auto& t : tests) {
    TestQuote(t.input, t.expect);
  }
}

TEST(Quote, DiffSize) {
  for (size_t i = 0; i < 300; i++) {
    auto input = std::string(i, 'x');
    std::string expect = "\"" + std::string(i, 'x') + "\"";
    TestQuote(input, expect);
  }
  for (size_t i = 0; i < 300; i++) {
    auto input = std::string(i, '\\');
    std::string expect = "\"" + std::string(i * 2, '\\') + "\"";
    TestQuote(input, expect);
  }
}

TEST(Quote, EscapeEmojiStopsAtEndOfInvalidTail) {
  const char input[] = {'\xfe', '\xff', '\xff'};
  const char expect[] = {'"', '\xfe', '\xff', '\xff', '"'};
  TestQuoteEscapeEmoji(input, sizeof(input),
                       std::string(expect, sizeof(expect)));
}

TEST(Quote, SimpleEscapesAcrossGroupsAndBlocks) {
  for (unsigned mask = 0; mask < 256; ++mask) {
    SCOPED_TRACE(mask);
    std::string input;
    std::string expect = "\"";
    for (unsigned i = 0; i < 65; ++i) {
      char c = static_cast<char>('a' + i % 26);
      if ((mask >> (i % 8)) & 1u) {
        c = i % 2 == 0 ? '"' : '\\';
        expect += '\\';
      }
      input += c;
      expect += c;
    }
    TestQuote(input, expect + '"');
  }
}

TEST(Quote, MixedEscapesAcrossBlockBoundary) {
  const std::string prefix(28, 'x');
  const std::string suffix(39, '\\');
  const std::string input = prefix + "\"\\\xF0\x9F\x98\x80\x1A" + suffix;
  const std::string quoted_prefix = '"' + prefix + "\\\"\\\\";
  const std::string quoted_suffix = std::string(suffix.size() * 2, '\\') + '"';
  TestQuote(input, quoted_prefix + "\xF0\x9F\x98\x80\\u001a" + quoted_suffix);
  TestQuote<SerializeFlags::kSerializeEscapeEmoji |
            SerializeFlags::kSerializeUnicodeEscapeUppercase>(
      input, quoted_prefix + "\\uD83D\\uDE00\\u001A" + quoted_suffix);
}

}  // namespace
