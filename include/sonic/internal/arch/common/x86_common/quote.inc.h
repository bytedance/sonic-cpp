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

#ifndef PAGE_SIZE
#define PAGE_SIZE 4096
#endif

#ifdef __GNUC__
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__) || \
    defined(__SANITIZE_LEAK__) || defined(__SANITIZE_UNDEFINED__)
#ifndef SONIC_USE_SANITIZE
#define SONIC_USE_SANITIZE
#endif
#endif
#endif

#if defined(__clang__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(memory_sanitizer) ||                                     \
    __has_feature(undefined_behavior_sanitizer) ||                         \
    __has_feature(leak_sanitizer)
#ifndef SONIC_USE_SANITIZE
#define SONIC_USE_SANITIZE
#endif
#endif
#endif
#endif

#if !defined(VEC_LEN) || !defined(VEC_FULL_MASK)
#error "You should define VEC macros before including quote.h"
#endif

// sse macros
// #define VEC_LEN 16
// #define VEC_FULL_MASK 0xFFFF

// avx2 macros
// #define VEC_LEN 32
// #define VEC_FULL_MASK 0xFFFFFFFF

#define MOVE_N_CHARS(src, N) \
  do {                       \
    (src) += (N);            \
    nb -= (N);               \
    dst += (N);              \
  } while (0)

using common::handle_unicode_codepoint;

template <ParseFlags parseFlags = ParseFlags::kParseDefault>
sonic_force_inline size_t parseStringInplace(uint8_t *&src, SonicError &err) {
#define SONIC_REPEAT8(v) \
  { v v v v v v v v }
  constexpr bool kAllowUnescapedControlChars =
      (parseFlags & ParseFlags::kParseAllowUnescapedControlChars) != 0;
  uint8_t *dst = src;
  uint8_t *sdst = src;
  while (1) {
  find:
    auto block = StringBlock::Find(src);
    if (block.HasQuoteFirst<parseFlags>()) {
      int idx = block.QuoteIndex();
      src += idx;
      *src++ = '\0';
      return src - sdst - 1;
    }
    if constexpr (!kAllowUnescapedControlChars) {
      if (block.HasUnescaped()) {
        err = kParseErrorUnEscaped;
        return 0;
      }
    }
    if (!block.HasBackslash()) {
      src += VEC_LEN;
      goto find;
    }

    /* find out where the backspace is */
    auto bs_dist = block.BsIndex();
    src += bs_dist;
    dst = src;
  cont:
    uint8_t escape_char = src[1];
    if (sonic_unlikely(escape_char == 'u')) {
      if (!handle_unicode_codepoint(const_cast<const uint8_t **>(&src), &dst)) {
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
    // fast path for continuous escaped chars
    if (*src == '\\') {
      bs_dist = 0;
      goto cont;
    }

  find_and_move:
    // Copy the next n bytes, and find the backslash and quote in them.
    VecType v(src);
    block = StringBlock{
        static_cast<uint32_t>((v == '\\').to_bitmask()),  // bs_bits

        static_cast<uint32_t>((v == '"').to_bitmask()),  // quote_bits
        static_cast<uint32_t>((v <= '\x1f').to_bitmask()),
    };
    // If the next thing is the end quote, copy and return
    if (block.HasQuoteFirst<parseFlags>()) {
      // we encountered quotes first. Move dst to point to quotes and exit
      while (1) {
        SONIC_REPEAT8(if (sonic_unlikely(*src == '"')) break;
                      else { *dst++ = *src++; })  // ;
      }
      *dst = '\0';
      src++;
      return dst - sdst;
    }
    if constexpr (!kAllowUnescapedControlChars) {
      if (block.HasUnescaped()) {
        err = kParseErrorUnEscaped;
        return 0;
      }
    }
    if (!block.HasBackslash()) {
      /* they are the same. Since they can't co-occur, it means we
       * encountered neither. */
      v.store(dst);
      src += VEC_LEN;
      dst += VEC_LEN;
      goto find_and_move;
    }
    while (1) {
      SONIC_REPEAT8(if (sonic_unlikely(*src == '\\')) break;
                    else { *dst++ = *src++; })  // ;
    }
    goto cont;
  }
  sonic_assert(false);
#undef SONIC_REPEAT8
}

struct EscapeMasks {
  uint32_t all;
  uint32_t control_or_emoji;
};

template <bool EscapeEmoji>
static sonic_force_inline EscapeMasks CopyAndGetEscapeMasks(const char *src,
                                                            char *dst) {
  VecType v(reinterpret_cast<const uint8_t *>(src));
  v.store(reinterpret_cast<uint8_t *>(dst));
  auto special = v < '\x20';
  if constexpr (EscapeEmoji) special = special | (v >= '\xF0');
  return {
      static_cast<uint32_t>((special | (v == '\\') | (v == '"')).to_bitmask()),
      static_cast<uint32_t>(special.to_bitmask())};
}

template <SerializeFlags serializeFlags>
sonic_static_inline char *Quote(const char *src, size_t nb, char *dst) {
  constexpr bool EscapeEmoji =
      serializeFlags & SerializeFlags::kSerializeEscapeEmoji;
  *dst++ = '"';
  sonic_assert(nb < (1ULL << 32));
  uint32_t mm;
  int cn;

  /* VEC_LEN-byte loop */
  while (nb >= VEC_LEN) {
    /* check for matches */
    const auto masks = CopyAndGetEscapeMasks<EscapeEmoji>(src, dst);
    if (masks.all != 0) {
#if defined(SONIC_ENABLE_SERIALIZE_OPT) && VEC_LEN == 32
      if (masks.control_or_emoji == 0) {
        dst = QuoteSimpleEscapes32(src, dst, masks.all);
        src += VEC_LEN;
        nb -= VEC_LEN;
        continue;
      }
#endif
      cn = __builtin_ctz(masks.all);
      MOVE_N_CHARS(src, cn);
      DoEscape<serializeFlags>(src, dst, nb);
    } else {
      /* move to next block */
      MOVE_N_CHARS(src, VEC_LEN);
    }
  }

  if (nb > 0) {
    char tmp_src[VEC_LEN * 2] = {0};
    const char *src_r;
#ifdef SONIC_USE_SANITIZE
    if (0) {
#else
    /* This code would cause address sanitizer report heap-buffer-overflow. */
    if (((size_t)(src) & (PAGE_SIZE - 1)) <= (PAGE_SIZE - VEC_LEN * 2)) {
      src_r = src;
#endif
    } else {
      std::memcpy(tmp_src, src, nb);
      src_r = tmp_src;
    }
    while (nb > 0) {
      mm = CopyAndGetEscapeMasks<EscapeEmoji>(src_r, dst).all &
           (VEC_FULL_MASK >> (VEC_LEN - nb));
      if (mm) {
        cn = __builtin_ctz(mm);
        MOVE_N_CHARS(src_r, cn);
        DoEscape<serializeFlags>(src_r, dst, nb);
      } else {
        dst += nb;
        nb = 0;
      }
    }
  }

  *dst++ = '"';
  return dst;
}

#undef MOVE_N_CHARS
#undef SONIC_USE_SANITIZE
#undef PAGE_SIZE
