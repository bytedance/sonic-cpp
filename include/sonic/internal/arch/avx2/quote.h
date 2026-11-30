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

#pragma once

#include <sonic/error.h>
#include <sonic/macro.h>

#include <cstring>
#include <vector>

#include "../common/quote_common.h"
#include "../common/quote_tables.h"
#include "base.h"
#include "simd.h"
#include "unicode.h"

SONIC_PUSH_HASWELL

#if defined(VEC_FULL_MASK) || defined(VEC_LEN)
#error "VEC_FULL_MASK and VEC_LEN has been defined! This may cause error."
#endif

#define VEC_FULL_MASK 0xFFFFFFFF
#define VEC_LEN 32

namespace sonic_json {
namespace internal {
namespace avx2 {

using VecType = simd::simd256<uint8_t>;

#ifdef SONIC_ENABLE_SERIALIZE_OPT
struct QuoteShuffleTable {
  alignas(16) uint8_t rows[256][16]{};

  constexpr QuoteShuffleTable() {
    for (unsigned mask = 0; mask < 256; ++mask) {
      auto &row = rows[mask];
      // PSHUFB clears output bytes whose index has its high bit set.
      for (auto &lane : row) lane = 0x80;
      unsigned out = 0;
      for (unsigned i = 0; i < 8; ++i) {
        if ((mask >> i) & 1u) row[out++] = 8;  // Backslash from lane 8.
        row[out++] = static_cast<uint8_t>(i);
      }
    }
  }
};

inline constexpr QuoteShuffleTable kQuoteShuffleTable{};

static sonic_force_inline char *QuoteSimpleEscapes32(const char *src, char *dst,
                                                     uint32_t mask) {
  const __m128i backslashes = _mm_set1_epi8('\\');
  for (unsigned offset = 0; offset < 32; offset += 8) {
    const unsigned group = mask & 0xff;
    const __m128i input =
        _mm_loadl_epi64(reinterpret_cast<const __m128i *>(src + offset));
    const __m128i bytes = _mm_unpacklo_epi64(input, backslashes);
    const __m128i lanes = _mm_load_si128(
        reinterpret_cast<const __m128i *>(kQuoteShuffleTable.rows[group]));
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst),
                     _mm_shuffle_epi8(bytes, lanes));
    // The next group overwrites padding. Quote already requires SIMD slack.
    dst += 8 + __builtin_popcount(group);
    mask >>= 8;
  }
  return dst;
}
#endif

#include "../common/x86_common/quote.inc.h"

}  // namespace avx2
}  // namespace internal
}  // namespace sonic_json

#undef VEC_FULL_MASK
#undef VEC_LEN

SONIC_POP_TARGET
