// Copyright 2018-2019 The simdjson authors

// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at

//     http://www.apache.org/licenses/LICENSE-2.0

// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// This file may have been modified by ByteDance authors. All ByteDance
// Modifications are Copyright 2022 ByteDance Authors.

// This file has been modified by Huawei authors.
// Modifications are Copyright (c) 2026 Huawei Technologies Co., Ltd.

#pragma once

#include <arm_neon.h>
#include <arm_sve.h>

#include "../common/arm_common/base.h"
#include "sonic/macro.h"

namespace sonic_json {
namespace internal {
namespace sve2_256 {

constexpr size_t kBlockBytes = 32;

using sonic_json::internal::arm_common::ClearLowestBit;
using sonic_json::internal::arm_common::CountOnes;
using sonic_json::internal::arm_common::InlinedMemcmp;
using sonic_json::internal::arm_common::InlinedMemcmpEq;
using sonic_json::internal::arm_common::LeadingZeroes;
using sonic_json::internal::arm_common::PrefixXor;
using sonic_json::internal::arm_common::TrailingZeroes;

template <bool EscapeEmoji>
sonic_force_inline svbool_t copy_get_escaped_mask_predicate(svbool_t pg,
                                                            const char* src,
                                                            char* dst) {
  svuint8_t v = svld1_u8(pg, reinterpret_cast<const uint8_t*>(src));
  svst1_u8(pg, reinterpret_cast<uint8_t*>(dst), v);
  svbool_t m1 = svcmpeq_n_u8(pg, v, '\\');
  svbool_t m2 = svcmpeq_n_u8(pg, v, '"');
  svbool_t m3 = svcmplt_n_u8(pg, v, '\x20');
  svbool_t m4 = svorr_b_z(pg, m1, m2);
  svbool_t m5 = svorr_b_z(pg, m3, m4);
  if constexpr (EscapeEmoji) {
    svbool_t m_emoji = svcmpge_n_u8(pg, v, (uint8_t)0xF0);
    m5 = svorr_b_z(pg, m5, m_emoji);
  }
  return m5;
}

// The function returns the index of first (to the rigth) active elem
sonic_force_inline int get_first_active_index(svbool_t input,
                                              svbool_t predicate) {
  return svcntp_b8(predicate, svbrkb_b_z(predicate, input));
}

sonic_force_inline int get_first_active_index(svbool_t input) {
  return get_first_active_index(input, svptrue_b8());
}

sonic_force_inline uint64_t predicate_to_bits_u64(svbool_t pred_lo,
                                                  svbool_t pred_hi) {
  uint64_t bits;
  uint32_t* lo = reinterpret_cast<uint32_t*>(&bits);
  __asm__ volatile(
      "str %2, [%0]\n\t"
      "str %3, [%1]"
      :
      : "r"(lo), "r"(lo + 1), "Upl"(pred_lo), "Upl"(pred_hi)
      : "memory");
  return bits;
}

template <size_t ChunkSize>
sonic_force_inline void Xmemcpy(void* dst_, const void* src_, size_t chunks) {
  std::memcpy(dst_, src_, chunks * ChunkSize);
}

template <>
sonic_force_inline void Xmemcpy<32>(void* dst_, const void* src_,
                                    size_t chunks) {
  uint8_t* dst = reinterpret_cast<uint8_t*>(dst_);
  const uint8_t* src = reinterpret_cast<const uint8_t*>(src_);
  size_t blocks = chunks / 2;
  svbool_t ptrue = svptrue_b8();
  for (size_t i = 0; i < blocks; i++) {
    svuint8x2_t s_input = svld2_u8(ptrue, src);
    svst2_u8(ptrue, dst, s_input);
    src += 64;
    dst += 64;
  }
  if (chunks % 2) {
    std::memcpy(dst, src, 32);
  }
}

template <>
sonic_force_inline void Xmemcpy<16>(void* dst_, const void* src_,
                                    size_t chunks) {
  uint8_t* dst = reinterpret_cast<uint8_t*>(dst_);
  const uint8_t* src = reinterpret_cast<const uint8_t*>(src_);
  size_t blocks = chunks / 2;
  svbool_t ptrue = svptrue_b8();
  for (size_t i = 0; i < blocks; i++) {
    svuint8_t s_input = svld1_u8(ptrue, src);
    svst1_u8(ptrue, dst, s_input);
    src += 32;
    dst += 32;
  }
  if (chunks % 2) {
    std::memcpy(dst, src, 16);
  }
}

}  // namespace sve2_256
}  // namespace internal
}  // namespace sonic_json
