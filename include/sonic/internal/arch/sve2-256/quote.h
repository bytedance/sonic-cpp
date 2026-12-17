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

// This file has been modified by Huawei authors.
// Modifications are Copyright (c) 2026 Huawei Technologies Co., Ltd.
#pragma once

#include "../common/quote_common.h"
#include "../common/unicode_common.h"
#include "base.h"

namespace sonic_json {
namespace internal {
namespace sve2_256 {

constexpr size_t kScanWindowBytes = kBlockBytes * 2;

enum class StringSpecialKind : uint8_t {
  kSonicNone = 0,
  Quote,
  Unescaped,
  Backslash,
};

struct StringScanBlock {
  size_t index;
  StringSpecialKind kind;

  sonic_force_inline bool HasSpecial() const {
    return kind != StringSpecialKind::kSonicNone;
  }

  sonic_force_inline svbool_t Prefix() const {
    return svwhilelt_b8_u64(0, index);
  }
};

struct StringScanWindow {
  size_t index;
  StringSpecialKind kind;
  bool second;

  sonic_force_inline bool HasSpecial() const {
    return kind != StringSpecialKind::kSonicNone;
  }

  sonic_force_inline size_t LocalIndex(size_t block_len) const {
    return second ? index - block_len : index;
  }

  sonic_force_inline svbool_t Prefix(size_t block_len) const {
    return svwhilelt_b8_u64(0, LocalIndex(block_len));
  }
};

sonic_force_inline StringScanBlock ClassifyStringBlock(svuint8_t v,
                                                       svbool_t ptrue) {
  svbool_t quote_bits = svcmpeq_n_u8(ptrue, v, (uint8_t)('"'));
  svbool_t bs_bits = svcmpeq_n_u8(ptrue, v, (uint8_t)('\\'));
  bool has_quote = svptest_any(ptrue, quote_bits);
  bool has_bs = svptest_any(ptrue, bs_bits);

  if (sonic_likely(has_quote && !has_bs)) {
    svbool_t escape_bits = svcmple_n_u8(ptrue, v, (uint8_t)('\x1f'));
    svbool_t quote_prefix = svbrkb_b_z(ptrue, quote_bits);
    if (svptest_any(quote_prefix, escape_bits)) {
      svbool_t escape_before_quote =
          svand_b_z(ptrue, quote_prefix, escape_bits);
      return {static_cast<size_t>(
                  get_first_active_index(escape_before_quote, ptrue)),
              StringSpecialKind::Unescaped};
    }
    return {static_cast<size_t>(svcntp_b8(ptrue, quote_prefix)),
            StringSpecialKind::Quote};
  }

  svbool_t escape_bits = svcmple_n_u8(ptrue, v, (uint8_t)('\x1f'));
  if (!has_quote && !has_bs) {
    if (!svptest_any(ptrue, escape_bits)) {
      return {0, StringSpecialKind::kSonicNone};
    }
    return {static_cast<size_t>(get_first_active_index(escape_bits, ptrue)),
            StringSpecialKind::Unescaped};
  }

  if (has_quote) {
    svbool_t quote_prefix = svbrkb_b_z(ptrue, quote_bits);
    svbool_t bs_escape = svorr_b_z(ptrue, bs_bits, escape_bits);
    svbool_t special_before_quote = svand_b_z(ptrue, quote_prefix, bs_escape);
    if (!svptest_any(ptrue, special_before_quote)) {
      return {static_cast<size_t>(svcntp_b8(ptrue, quote_prefix)),
              StringSpecialKind::Quote};
    }

    size_t special_index = get_first_active_index(special_before_quote, ptrue);
    if (svptest_any(ptrue, bs_bits) &&
        static_cast<size_t>(get_first_active_index(bs_bits, ptrue)) ==
            special_index) {
      return {special_index, StringSpecialKind::Backslash};
    }
    return {special_index, StringSpecialKind::Unescaped};
  }

  svbool_t bs_prefix = svbrkb_b_z(ptrue, bs_bits);
  if (svptest_any(bs_prefix, escape_bits)) {
    svbool_t escape_before_bs = svand_b_z(ptrue, bs_prefix, escape_bits);
    return {
        static_cast<size_t>(get_first_active_index(escape_before_bs, ptrue)),
        StringSpecialKind::Unescaped};
  }
  return {static_cast<size_t>(svcntp_b8(ptrue, bs_prefix)),
          StringSpecialKind::Backslash};
}

sonic_force_inline StringScanWindow ScanStringWindow2Blocks(const uint8_t *src,
                                                            svbool_t ptrue,
                                                            svuint8_t &v0,
                                                            svuint8_t &v1) {
  v0 = svld1_u8(ptrue, reinterpret_cast<const uint8_t *>(src));
  StringScanBlock block = ClassifyStringBlock(v0, ptrue);
  if (block.HasSpecial()) {
    return {block.index, block.kind, false};
  }

  v1 = svld1_u8(ptrue, reinterpret_cast<const uint8_t *>(src + kBlockBytes));
  block = ClassifyStringBlock(v1, ptrue);
  if (block.HasSpecial()) {
    return {kBlockBytes + block.index, block.kind, true};
  }
  return {0, StringSpecialKind::kSonicNone, false};
}

#define SONIC_MOVE_N_CHARS(src, N) \
  do {                             \
    (src) += (N);                  \
    nb -= (N);                     \
    dst += (N);                    \
  } while (0)

template <SerializeFlags serializeFlags>
sonic_force_inline char *Quote(const char *src, size_t nb, char *dst) {
  constexpr bool EscapeEmoji =
      serializeFlags & SerializeFlags::kSerializeEscapeEmoji;
  *dst++ = '"';
  sonic_assert(nb < (1ULL << 0x20));
  constexpr size_t svelen = kBlockBytes;
  svbool_t ptrue = svptrue_b8();
  while (nb > svelen) {
    svbool_t mask =
        copy_get_escaped_mask_predicate<EscapeEmoji>(ptrue, src, dst);
    if (svptest_any(ptrue, mask)) {
      auto cn = get_first_active_index(mask, ptrue);
      SONIC_MOVE_N_CHARS(src, cn);
      DoEscape<serializeFlags>(src, dst, nb);
    } else {
      SONIC_MOVE_N_CHARS(src, svelen);
    }
  }
  while (nb > 0) {
    svbool_t predicate = svwhilelt_b8_u64(0, nb);
    svbool_t mask =
        copy_get_escaped_mask_predicate<EscapeEmoji>(predicate, src, dst);
    if (svptest_any(predicate, mask)) {
      auto cn = get_first_active_index(mask, predicate);
      SONIC_MOVE_N_CHARS(src, cn);
      DoEscape<serializeFlags>(src, dst, nb);
    } else {
      auto active_elems = svcntp_b8(predicate, predicate);
      SONIC_MOVE_N_CHARS(src, active_elems);
    }
  }
  *dst++ = '"';
  return dst;
}

#undef SONIC_MOVE_N_CHARS

template <ParseFlags parseFlags = ParseFlags::kParseDefault>
sonic_force_inline size_t parseStringInplace(uint8_t *&src, SonicError &err) {
  // GenericDocument::allocateStringBuffer() and
  // allocateSchemaStringBuffer() reserve 64B trailing padding. The caller
  // guarantees this contract, so these vector loads do not read out of bounds.
  uint8_t *dst = src;
  uint8_t *sdst = src;
  svbool_t ptrue = svptrue_b8();
  constexpr size_t svelen = kBlockBytes;
  while (1) {
  find:
    __asm__ volatile("prfm pldl1keep, [%0, %1]" : : "r"(src), "r"(256ull));
    svuint8_t v = svld1_u8(ptrue, reinterpret_cast<const uint8_t *>(src));
    auto first_block = ClassifyStringBlock(v, ptrue);
    bool first_clean = !first_block.HasSpecial();
    if (sonic_unlikely(first_clean)) {
      v = svld1_u8(ptrue, reinterpret_cast<const uint8_t *>(src + svelen));
      first_block = ClassifyStringBlock(v, ptrue);
    }
    if (!first_block.HasSpecial()) {
      // Both 32B blocks are clean, so skip the whole 64B window.
      src += kScanWindowBytes;
      goto find;
    }
    if (first_clean) {
      first_block.index += svelen;
    }

    if (first_block.kind == StringSpecialKind::Quote) {
      src += first_block.index;
      *src++ = '\0';
      return src - sdst - 1;
    }

    if (sonic_unlikely(first_block.kind == StringSpecialKind::Unescaped)) {
      if constexpr ((parseFlags &
                     ParseFlags::kParseAllowUnescapedControlChars) == 0) {
        src += first_block.index;
        err = kParseErrorUnEscaped;
        return 0;
      }
      // Before the first escape, the original bytes are already in place.
      src += first_block.index + 1;
      goto find;
    }

    /* find out where the backspace is */
    src += first_block.index;
    dst = src;

  cont:
    uint8_t escape_char = src[1];
    if (sonic_unlikely(escape_char == 'u')) {
      if (!common::handle_unicode_codepoint(const_cast<const uint8_t **>(&src),
                                            &dst)) {
        err = kParseErrorEscapedUnicode;
        return 0;
      }
    } else {
      *dst = kEscapedMap[escape_char];
      if (sonic_unlikely(*dst == 0u)) {
        err = kParseErrorEscapedFormat;
        return 0;
      }
      src += 2;
      dst += 1;
    }
    // fast path for continous escaped chars
    if (*src == '\\') {
      goto cont;
    }

  find_and_move:
    // Copy the next n bytes, and find the backslash and quote in them.
    svuint8_t v0, v1;
    auto block = ScanStringWindow2Blocks(src, ptrue, v0, v1);
    if (!block.HasSpecial()) {
      // Both 32B blocks are clean, so copy and advance the whole 64B window.
      /* they are the same. Since they can't co-occur, it means we
       * encountered neither. */
      svst1_u8(ptrue, reinterpret_cast<uint8_t *>(dst), v0);
      svst1_u8(ptrue, reinterpret_cast<uint8_t *>(dst + kBlockBytes), v1);
      src += kScanWindowBytes;
      dst += kScanWindowBytes;
      goto find_and_move;
    }

    svuint8_t active = v0;
    if (block.second) {
      svst1_u8(ptrue, reinterpret_cast<uint8_t *>(dst), v0);
      src += svelen;
      dst += svelen;
      active = v1;
    }

    svbool_t prefix = block.Prefix(svelen);
    // If the next thing is the end quote, copy and return
    if (block.kind == StringSpecialKind::Quote) {
      svst1_u8(prefix, reinterpret_cast<uint8_t *>(dst), active);
      dst += block.LocalIndex(svelen);
      *dst = '\0';
      src += block.LocalIndex(svelen) + 1;
      return dst - sdst;
    }

    if (sonic_unlikely(block.kind == StringSpecialKind::Unescaped)) {
      if constexpr ((parseFlags &
                     ParseFlags::kParseAllowUnescapedControlChars) == 0) {
        src += block.LocalIndex(svelen);
        err = kParseErrorUnEscaped;
        return 0;
      }
      svst1_u8(prefix, reinterpret_cast<uint8_t *>(dst), active);
      src += block.LocalIndex(svelen);
      dst += block.LocalIndex(svelen);
      *dst++ = *src++;
      goto find_and_move;
    }
    svst1_u8(prefix, reinterpret_cast<uint8_t *>(dst), active);
    src += block.LocalIndex(svelen);
    dst += block.LocalIndex(svelen);
    goto cont;
  }
  sonic_assert(false);
}

}  // namespace sve2_256
}  // namespace internal
}  // namespace sonic_json
