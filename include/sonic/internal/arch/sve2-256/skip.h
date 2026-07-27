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

#include <cstdint>
#include <cstring>

#include <sonic/internal/arch/common/skip_common.h>

#include "base.h"
#include "../common/unicode_common.h"
#include "../neon/simd.h"
#include "sonic/dom/json_pointer.h"
#include "sonic/error.h"
#include "sonic/internal/utils.h"
#include "sonic/macro.h"

namespace sonic_json {
namespace internal {
namespace sve2_256 {
using sonic_json::internal::common::EqBytes4;
using sonic_json::internal::common::SkipLiteral;

constexpr size_t kSpaceNMatchBytes = kBlockBytes;
constexpr size_t kSpaceCachedBytes = kSpaceNMatchBytes * 2;

// GetNextToken find the next characters in tokens and update the position to
// it.
template <size_t N>
sonic_force_inline uint8_t GetNextToken(const uint8_t *data, size_t &pos, size_t len, const char (&tokens)[N])
{
    for (; pos < len; pos += kBlockBytes) {
        svbool_t predicate = svwhilelt_b8_u64(pos, len);
        svuint8_t v = svld1_u8(predicate, reinterpret_cast<const uint8_t *>(data + pos));
        svbool_t vor = svpfalse_b();
        for (size_t i = 0; i < N - 1; i++) {
            svbool_t vtmp = svcmpeq_n_u8(predicate, v, (uint8_t)(tokens[i]));
            vor = svorr_b_z(predicate, vor, vtmp);
        }
        if (svptest_any(predicate, vor)) {
            pos += get_first_active_index(vor, predicate);
            return data[pos];
        }
    }
    pos = len;
    return '\0';
}

// pos is the after the ending quote
sonic_force_inline int SkipString(const uint8_t *data, size_t &pos, size_t len)
{
    const static int kEscaped = 2;
    const static int kNormal = 1;
    const static int kUnclosed = 0;
    svbool_t ptrue = svptrue_b8();
    int ret = kNormal;
    while (len > kBlockBytes && pos < len - kBlockBytes) {
        svuint8_t v = svld1_u8(ptrue, reinterpret_cast<const uint8_t *>(data + pos));
        svbool_t bs_bits = svcmpeq_n_u8(ptrue, v, (uint8_t)('\\'));
        svbool_t quote_bits = svcmpeq_n_u8(ptrue, v, (uint8_t)('"'));

        auto bs_first_bits = svbrkb_b_z(ptrue, bs_bits);
        if (svptest_any(ptrue, svand_b_z(ptrue, quote_bits, bs_first_bits))) {
            pos += get_first_active_index(quote_bits, ptrue) + 1;
            return ret;
        }

        if (svptest_any(ptrue, bs_bits)) {
            ret = kEscaped;
            pos += svcntp_b8(bs_first_bits, bs_first_bits) + 0x2;
            while (pos < len) {
                if (data[pos] == '\\') {
                    pos += 0x2;
                } else {
                    break;
                }
            }
        } else {
            pos += kBlockBytes;
        }
    }

    while (pos < len) {
        svbool_t predicate = svwhilelt_b8_u64(pos, len);
        svuint8_t v = svld1_u8(predicate, reinterpret_cast<const uint8_t *>(data + pos));
        svbool_t bs_bits = svcmpeq_n_u8(predicate, v, (uint8_t)('\\'));
        svbool_t quote_bits = svcmpeq_n_u8(predicate, v, (uint8_t)('"'));

        auto bs_first_bits = svbrkb_b_z(ptrue, bs_bits);
        if (svptest_any(predicate, svand_b_z(predicate, quote_bits, bs_first_bits))) {
            pos += get_first_active_index(quote_bits, predicate) + 1;
            return ret;
        }

        if (svptest_any(predicate, bs_bits)) {
            ret = kEscaped;
            pos += svcntp_b8(bs_first_bits, bs_first_bits) + 0x2;
            while (pos < len) {
                if (data[pos] == '\\') {
                    pos += 0x2;
                } else {
                    break;
                }
            }
        } else {
            pos += svcntp_b8(predicate, predicate);
        }
    }

    return kUnclosed;
}

template <typename T>
sonic_force_inline uint64_t GetStringBits(const uint8_t *data, uint64_t &prev_instring, uint64_t &prev_escaped)
{
    const T v(data);
    uint64_t escaped = 0;
    uint64_t bs_bits = v.eq('\\');
    if (bs_bits) {
        escaped = common::GetEscaped<64>(prev_escaped, bs_bits);
    } else {
        escaped = prev_escaped;
        prev_escaped = 0;
    }
    uint64_t quote_bits = v.eq('"') & ~escaped;
    uint64_t in_string = PrefixXor(quote_bits) ^ prev_instring;
    prev_instring = uint64_t(static_cast<int64_t>(in_string) >> 63);
    return in_string;
}

// return true if container is closed.
template <typename T>
sonic_force_inline bool skip_container(const uint8_t *data, size_t &pos, size_t len, uint8_t left, uint8_t right)
{
    uint64_t prev_instring = 0, prev_escaped = 0, instring;
    int rbrace_num = 0, lbrace_num = 0, last_lbrace_num;
    const uint8_t *p;
    while (pos + 64 <= len) {
        p = data + pos;

        instring = GetStringBits<T>(p, prev_instring, prev_escaped);
        T v(p);
        last_lbrace_num = lbrace_num;
        uint64_t rbrace = v.eq(right) & ~instring;
        uint64_t lbrace = v.eq(left) & ~instring;
        /* traverse each '}' */
        while (rbrace > 0) {
            rbrace_num++;
            lbrace_num = last_lbrace_num + CountOnes((rbrace - 1) & lbrace);
            bool is_closed = lbrace_num < rbrace_num;
            if (is_closed) {
                sonic_assert(rbrace_num == lbrace_num + 1);
                pos += TrailingZeroes(rbrace) + 1;
                return true;
            }
            rbrace &= (rbrace - 1);
        }
        lbrace_num = last_lbrace_num + CountOnes(lbrace);

        pos += 64;
    }
    uint8_t buf[64] = { 0 };
    std::memcpy(buf, data + pos, len - pos);
    p = buf;

    instring = GetStringBits<T>(p, prev_instring, prev_escaped);
    T v(p);
    last_lbrace_num = lbrace_num;
    uint64_t rbrace = v.eq(right) & ~instring;
    uint64_t lbrace = v.eq(left) & ~instring;
    /* traverse each '}' */
    while (rbrace > 0) {
        rbrace_num++;
        lbrace_num = last_lbrace_num + CountOnes((rbrace - 1) & lbrace);
        bool is_closed = lbrace_num < rbrace_num;
        if (is_closed) {
            sonic_assert(rbrace_num == lbrace_num + 1);
            pos += TrailingZeroes(rbrace) + 1;
            return true;
        }
        rbrace &= (rbrace - 1);
    }
    lbrace_num = last_lbrace_num + CountOnes(lbrace);

    return false;
}

sonic_force_inline bool SkipContainer(const uint8_t *data, size_t &pos, size_t len, uint8_t left, uint8_t right)
{
    return skip_container<sonic_json::internal::neon::simd8x64<uint8_t>>(data, pos, len, left, right);
}

sonic_force_inline uint8_t skip_space(const uint8_t *data, size_t &pos,
                                      size_t &nonspace_bits_end,
                                      uint64_t &nonspace_bits)
{
    if (!IsSpace(data[pos++]))
        return data[pos - 1];
    if (!IsSpace(data[pos++]))
        return data[pos - 1];

    // nonspace_bits caches [nonspace_bits_end - kSpaceCachedBytes,
    // nonspace_bits_end), so pos == nonspace_bits_end is already out of the
    // cached window and must rescan.
    if (sonic_likely(pos < nonspace_bits_end)) {
        size_t block_start = nonspace_bits_end - kSpaceCachedBytes;
        size_t offset = pos - block_start;
        uint64_t bits = nonspace_bits & (~0ull << offset);
        if (bits != 0) {
            pos = block_start + TrailingZeroes(bits);
            return data[pos++];
        }

        pos = nonspace_bits_end;
    }

    svbool_t ptrue = svptrue_b8();
    svuint8_t token = svreinterpret_u8_u32(svdup_n_u32(0x90a0d20U));

    while (1) {
        size_t block_start = pos;
        svuint8_t v0 = svld1_u8(ptrue, data + block_start);
        svuint8_t v1 = svld1_u8(ptrue, data + block_start + kSpaceNMatchBytes);

        svbool_t mask0 = svnmatch_u8(ptrue, v0, token);
        svbool_t mask1 = svnmatch_u8(ptrue, v1, token);

        uint64_t combined_bits = predicate_to_bits_u64(mask0, mask1);

        if (combined_bits != 0) {
            nonspace_bits = combined_bits;
            nonspace_bits_end = block_start + kSpaceCachedBytes;
            pos = block_start + TrailingZeroes(combined_bits);
            return data[pos++];
        }

        pos = block_start + kSpaceCachedBytes;
    }

    sonic_assert(false && "!should not happen");
}


sonic_force_inline uint8_t skip_space_safe(const uint8_t *data, size_t &pos, size_t len, size_t &, uint64_t &)
{
    while (pos < len && IsSpace(data[pos++]))
        ;
    // if not found, still return the space chars
    return data[pos - 1];
}

}  // namespace sve2_256
}  // namespace internal
}  // namespace sonic_json
