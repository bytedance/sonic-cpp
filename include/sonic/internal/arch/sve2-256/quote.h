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

#include "../neon/quote.h"
#include "base.h"

#define MOVE_N_CHARS(src, N) \
    do {                     \
        (src) += (N);        \
        nb -= (N);           \
        dst += (N);          \
    } while (0)

namespace sonic_json {
namespace internal {
namespace sve2_256 {

using sonic_json::internal::neon::parseStringInplace;

template <SerializeFlags serializeFlags>
sonic_force_inline char *Quote(const char *src, size_t nb, char *dst)
{
    constexpr bool EscapeEmoji =
        serializeFlags & SerializeFlags::kSerializeEscapeEmoji;
    *dst++ = '"';
    sonic_assert(nb < (1ULL << 0x20));
    constexpr size_t svelen = kBlockBytes;
    svbool_t ptrue = svptrue_b8();
    while (nb > svelen) {
        svbool_t mask = copy_get_escaped_mask_predicate<EscapeEmoji>(ptrue, src, dst);
        if (svptest_any(ptrue, mask)) {
            auto cn = get_first_active_index(mask, ptrue);
            MOVE_N_CHARS(src, cn);
            DoEscape<serializeFlags>(src, dst, nb);
        } else {
            MOVE_N_CHARS(src, svelen);
        }
    }
    while (nb > 0) {
        svbool_t predicate = svwhilelt_b8_u64(0, nb);
        svbool_t mask = copy_get_escaped_mask_predicate<EscapeEmoji>(predicate, src, dst);
        if (svptest_any(predicate, mask)) {
            auto cn = get_first_active_index(mask, predicate);
            MOVE_N_CHARS(src, cn);
            DoEscape<serializeFlags>(src, dst, nb);
        } else {
            auto active_elems = svcntp_b8(predicate, predicate);
            MOVE_N_CHARS(src, active_elems);
        }
    }
    *dst++ = '"';
    return dst;
}

}  // namespace sve2_256
}  // namespace internal
}  // namespace sonic_json

#undef MOVE_N_CHARS
