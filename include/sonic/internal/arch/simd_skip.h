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

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "simd_dispatch.h"
#include "sonic/dom/flags.h"
#include "sonic/error.h"
#include "sonic/jsonpath/jsonpath.h"

#include INCLUDE_ARCH_FILE(skip.h)

#include <sonic/dom/parser.h>

namespace sonic_json {
namespace internal {

SONIC_USING_ARCH_FUNC(EqBytes4);
SONIC_USING_ARCH_FUNC(SkipLiteral);
SONIC_USING_ARCH_FUNC(GetNextToken);
SONIC_USING_ARCH_FUNC(SkipString);
SONIC_USING_ARCH_FUNC(SkipContainer);
SONIC_USING_ARCH_FUNC(skip_space);
SONIC_USING_ARCH_FUNC(skip_space_safe);

#define RETURN_FALSE_IF_PARSE_ERROR(x) \
  do {                                 \
    x;                                 \
    if (error_ != kErrorNone) {        \
      return false;                    \
    }                                  \
  } while (0)

static bool SkipArray(const uint8_t *data, size_t &pos, size_t len) {
  return SkipContainer(data, pos, len, '[', ']');
}

static bool SkipObject(const uint8_t *data, size_t &pos, size_t len) {
  return SkipContainer(data, pos, len, '{', '}');
}

static uint8_t SkipNumber(const uint8_t *data, size_t &pos, size_t len) {
  return GetNextToken(data, pos, len, "]},");
}

// SkipScanner is used to skip space and json values in json text.
class SkipScanner {
 public:
  sonic_force_inline uint8_t SkipSpace(const uint8_t *data, size_t &pos) {
    return skip_space(data, pos, nonspace_bits_end_, nonspace_bits_);
  }

  sonic_force_inline uint8_t SkipSpaceSafe(const uint8_t *data, size_t &pos,
                                           size_t len) {
    return skip_space_safe(data, pos, len, nonspace_bits_end_, nonspace_bits_);
  }

  sonic_force_inline SonicError GetArrayElem(const uint8_t *data, size_t &pos,
                                             size_t len, int index) {
    while (index > 0 && pos < len) {
      index--;
      char c = SkipSpaceSafe(data, pos, len);
      switch (c) {
        case '{': {
          if (!SkipObject(data, pos, len)) {
            return kParseErrorInvalidChar;
          }
          break;
        }
        case '[': {
          if (!SkipArray(data, pos, len)) {
            return kParseErrorInvalidChar;
          }
          break;
        }
        case '"': {
          if (!SkipString(data, pos, len)) {
            return kParseErrorInvalidChar;
          }
          break;
        }
      }
      // skip space and primitives
      // TODO (liuq): fast path for compat json.
      if (GetNextToken(data, pos, len, ",]") != ',') {
        return kParseErrorArrIndexOutOfRange;
      }
      pos++;
    }
    return index == 0 ? kErrorNone : kParseErrorInvalidChar;
  }

  // SkipOne skip one raw json value and return the start of value, return the
  // negative if errors.
  sonic_force_inline long SkipOne(const uint8_t *data, size_t &pos,
                                  size_t len) {
    uint8_t c = SkipSpaceSafe(data, pos, len);
    size_t start = pos - 1;
    long err = -kParseErrorInvalidChar;

    switch (c) {
      case '"': {
        if (!SkipString(data, pos, len)) return err;
        break;
      }
      case '{': {
        if (!SkipObject(data, pos, len)) return err;
        break;
      }
      case '[': {
        if (!SkipArray(data, pos, len)) return err;
        break;
      }
      case 't':
      case 'n':
      case 'f': {
        if (!SkipLiteral(data, pos, len, c)) return err;
        break;
      }
      case '0':
      case '1':
      case '2':
      case '3':
      case '4':
      case '5':
      case '6':
      case '7':
      case '8':
      case '9':
      case '-': {
        SkipNumber(data, pos, len);
        break;
      }
      default:
        return err;
    }
    return start;
  }

  sonic_force_inline bool matchKey(const uint8_t *data, size_t &pos, size_t len,
                                   StringView key, std::vector<uint8_t> &kbuf,
                                   SonicError &err) {
    auto start = data + pos;
    auto status = SkipString(data, pos, len);
    // has errors
    if (!status) {
      err = SonicError::kParseErrorInvalidChar;
      return false;
    }

    auto slen = data + pos - 1 - start;
    // has escaped char
    if (status == 2) {
      // parse escaped key
      kbuf.resize(slen + 64);
      uint8_t *nsrc = &kbuf[0];

      // parseStringInplace need `"` as the end
      std::memcpy(nsrc, start, slen + 1);
      slen = parseStringInplace<ParseFlags::kParseDefault>(nsrc, err);
      if (err) {
        pos = (start - data) + (nsrc - &kbuf[0]);
        return false;
      }
      start = &kbuf[0];
    }

    // compare the key
    return slen == static_cast<long>(key.size()) &&
           std::memcmp(start, key.data(), slen) == 0;
  }
  sonic_force_inline int matchKeys(const uint8_t *data, size_t &pos, size_t len,
                                   const std::vector<StringView> &keys,
                                   std::vector<uint8_t> &kbuf,
                                   SonicError &err) {
    auto start = data + pos;
    auto status = SkipString(data, pos, len);
    // has errors
    if (!status) {
      err = SonicError::kParseErrorInvalidChar;
      return -1;
    }

    auto slen = data + pos - 1 - start;
    // has escaped char
    if (status == 2) {
      // parse escaped key
      kbuf.resize(slen + 64);
      uint8_t *nsrc = &kbuf[0];

      // parseStringInplace need `"` as the end
      std::memcpy(nsrc, start, slen + 1);
      slen = parseStringInplace<ParseFlags::kParseDefault>(nsrc, err);
      if (err) {
        pos = (start - data) + (nsrc - &kbuf[0]);
        return -1;
      }
      start = &kbuf[0];
    }

    for (size_t i = 0; i < keys.size(); i++) {
      const auto &key = keys[i];
      if (slen == static_cast<long>(key.size()) &&
          std::memcmp(start, key.data(), slen) == 0) {
        return i;
      }
    }
    // compare the key
    return -1;
  }

  // GetOnDemand get the target json field through the path, and update the
  // position.
  template <typename JPStringType>
  long GetOnDemand(StringView json, size_t &pos,
                   const GenericJsonPointer<JPStringType> &path) {
    using namespace sonic_json::internal;
    size_t i = 0;
    uint8_t c;
    StringView key;
    // TODO: use stack smallvector here.
    std::vector<uint8_t> kbuf(32);  // key buffer for parsed keys
    const uint8_t *data = reinterpret_cast<const uint8_t *>(json.data());
    size_t len = json.size();
    SonicError err = kErrorNone;
    bool matched = false;

  query:
    if (i++ != path.size()) {
      c = SkipSpaceSafe(data, pos, len);
      if (path[i - 1].IsStr()) {
        if (c != '{') goto err_mismatch_type;
        c = GetNextToken(data, pos, len, "\"}");
        if (c != '"') goto err_unknown_key;
        key = StringView(path[i - 1].GetStr());
        goto obj_key;
      } else {
        if (c != '[') goto err_mismatch_type;
        err = GetArrayElem(data, pos, len, path[i - 1].GetNum());
        if (err) return -err;
        goto query;
      }
    }
    return SkipOne(data, pos, len);

  obj_key:
    // advance quote
    pos++;

    matched = matchKey(data, pos, len, key, kbuf, err);
    if (err != kErrorNone) {
      return -err;
    }

    c = SkipSpaceSafe(data, pos, len);
    if (c != ':') {
      goto err_invalid_char;
    }

    // match key and skip parsing unneeded fields
    if (matched) {
      goto query;
    } else {
      c = SkipSpaceSafe(data, pos, len);
      switch (c) {
        case '{': {
          if (!SkipObject(data, pos, len)) {
            goto err_invalid_char;
          }
          break;
        }
        case '[': {
          if (!SkipArray(data, pos, len)) {
            goto err_invalid_char;
          }
          break;
        }
        case '"': {
          if (!SkipString(data, pos, len)) {
            goto err_invalid_char;
          }
          break;
        }
      }
      // skip space and , find next " or }
      c = GetNextToken(data, pos, len, "\"}");
      if (c != '"') {
        goto err_unknown_key;
      }
      goto obj_key;
    }

  err_mismatch_type:
    if (pos > 0) pos -= 1;
    return -kParseErrorMismatchType;
  err_unknown_key:
    return -kParseErrorUnknownObjKey;
  err_invalid_char:
    if (pos > 0) pos -= 1;
    return -kParseErrorInvalidChar;
  }

 private:
  size_t nonspace_bits_end_{0};
  uint64_t nonspace_bits_{0};
};

class SkipScanner2 {
 public:
  sonic_force_inline StringView getOne() {
    long start = scanner_.SkipOne(data_, pos_, len_);
    if (start < 0) {
      setError(SonicError(-start));
      return "";
    }
    return StringView(reinterpret_cast<const char *>(data_) + start,
                      pos_ - start);
  }

  sonic_force_inline SonicError skipOne() {
    long start = scanner_.SkipOne(data_, pos_, len_);
    if (start < 0) {
      setError(SonicError(-start));
      return error_;
    }
    return SonicError::kErrorNone;
  }

  sonic_force_inline uint8_t peek() {
    if (sonic_unlikely(pos_ >= len_)) {
      setError(SonicError::kParseErrorEof);
      return 0;
    }

    auto c = scanner_.SkipSpaceSafe(data_, pos_, len_);

    // If we reached the end while still seeing spaces, there is no token.
    if (sonic_unlikely(pos_ >= len_) &&
        (c == ' ' || c == '\n' || c == '\r' || c == '\t')) {
      setError(SonicError::kParseErrorEof);
      return 0;
    }

    pos_ -= 1;
    return c;
  }

  sonic_force_inline bool hasError() {
    return error_ != SonicError::kErrorNone;
  }

  sonic_force_inline void setIsFieldName() { this->isFieldName = true; }
  sonic_force_inline bool getAndClearIsFieldName() {
    auto ret = this->isFieldName;
    this->isFieldName = false;
    return ret;
  }
  sonic_force_inline uint8_t advance() {
    return scanner_.SkipSpaceSafe(data_, pos_, len_);
  }

  //

  sonic_force_inline void skipIfPresent(const uint8_t c) {
    if (sonic_unlikely(pos_ == len_)) {
      setError(SonicError::kParseErrorEof);
      return;
    }
    if (peek() == c) {
      advance();
    }
  }

  sonic_force_inline bool consume(uint8_t c) {
    if (sonic_unlikely(pos_ >= len_)) {
      setError(SonicError::kParseErrorEof);
      return false;
    }

    auto got = scanner_.SkipSpaceSafe(data_, pos_, len_);
    if (got != c) {
      if (sonic_unlikely(pos_ >= len_) &&
          (got == ' ' || got == '\n' || got == '\r' || got == '\t')) {
        setError(SonicError::kParseErrorEof);
      } else {
        setError(SonicError::kParseErrorInvalidChar);
      }
      return false;
    }
    return true;
  }

  sonic_force_inline void setError(SonicError err) { error_ = err; }

  // Precondition: calling advance takes input the " of the first fieldname
  // post condition: if found peek() returns first char of the found value
  // if not found, peek() returns }
  sonic_force_inline bool advanceKey(StringView key) {
    auto c = advance();
    bool matched = false;
    while (c != '}') {
      if (c != '"') {
        setError(SonicError::kParseErrorInvalidChar);
        return false;
      }

      // match the key
      matched = scanner_.matchKey(data_, pos_, len_, key, kbuf_, error_);
      if (error_ != SonicError::kErrorNone) {
        return false;
      }

      if (!consume(':')) {
        setError(SonicError::kParseErrorInvalidChar);
        return false;
      }

      if (matched) {
        break;
      }

      RETURN_FALSE_IF_PARSE_ERROR(skipOne());

      // get the next key
      c = advance();
      if (c == ',') {
        c = advance();
      } else if (c != '}') {
        setError(SonicError::kParseErrorInvalidChar);
        return false;
      }
    }

    // When no key matches, the loop above would consume all members *and* the
    // closing '}'. However, getJsonPath() (including the Java/Spark-compatible
    // template variant with `serializeFlags = kSerializeJavaStyleFlag`) expects
    // '}' to be left unconsumed and handled by the caller that processes the
    // object.
    if (!matched && c == '}') {
      pos_--;
    }
    return matched;
  }

  // Precondition: calling advance takes input the " of the first fieldname
  // post condition: if found peek() returns first char of the found value
  // if not found, peek() returns }
  sonic_force_inline int advanceKeys(const std::vector<StringView> &keys) {
    auto c = advance();
    int matched = -1;
    while (c != '}') {
      if (c != '"') {
        setError(SonicError::kParseErrorInvalidChar);
        return -1;
      }

      // match the key
      matched = scanner_.matchKeys(data_, pos_, len_, keys, kbuf_, error_);
      if (error_ != SonicError::kErrorNone) {
        return -1;
      }

      if (!consume(':')) {
        setError(SonicError::kParseErrorInvalidChar);
        return -1;
      }

      if (matched != -1) {
        break;
      }

      if (skipOne() != SonicError::kErrorNone) {
        return -1;
      }

      // get the next key
      c = advance();
      if (c == ',') {
        c = advance();
      } else if (c != '}') {
        setError(SonicError::kParseErrorInvalidChar);
        return -1;
      }
    }

    // When no key matches, the loop above would consume all members *and* the
    // closing '}'. However, getJsonPath() (including the Java/Spark-compatible
    // template variant with `serializeFlags = kSerializeJavaStyleFlag`) expects
    // '}' to be left unconsumed and handled by the caller that processes the
    // object.
    if (matched == -1 && c == '}') {
      pos_--;
    }
    return matched;
  }

  sonic_force_inline SonicError traverseObject(const JsonPath &path,
                                               size_t index,
                                               std::vector<StringView> &res) {
    auto c = advance();
    while (c != '}') {
      if (c != '"') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      // skip the key
      if (!SkipString(data_, pos_, len_)) {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      if (!consume(':')) {
        return error_;
      }

      // recursively parse the value
      if (getJsonPath(path, index + 1, res, true) != SonicError::kErrorNone) {
        return error_;
      }

      // get the next key
      c = advance();
      if (c == ',') {
        c = advance();
      } else if (c != '}') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }
    }
    return kErrorNone;
  }

  sonic_force_inline SonicError traverseArray(const JsonPath &path,
                                              size_t index,
                                              std::vector<StringView> &res) {
    auto c = advance();
    pos_--;
    while (c != ']') {
      // recursively parse the value
      if (getJsonPath(path, index + 1, res, true) != SonicError::kErrorNone) {
        return error_;
      }

      // get the next elem
      c = advance();
      if (c == ',') {
        continue;
      } else if (c != ']') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }
    }
    return kErrorNone;
  }

  sonic_force_inline bool advanceIndex(size_t index) /* found */ {
    auto c = advance();
    if (c == ']') {
      return false;
    }

    pos_--;  // backwared for skip the first elem
    while (c != ']' && index > 0) {
      if (skipOne() != SonicError::kErrorNone) {
        return false;
      }

      // get the next key
      c = advance();
      if (c == ',') {
        index--;
      } else if (c != ']') {
        setError(SonicError::kParseErrorInvalidChar);
        return false;
      }
    }

    return (index == 0);
  }

  sonic_force_inline SonicError skipArrayRemain() {
    auto c = advance();
    while (c != ']') {
      if (c != ',') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      if (skipOne() != SonicError::kErrorNone) {
        return error_;
      }

      c = advance();
    }
    return kErrorNone;
  }

  sonic_force_inline SonicError skipObjectRemain() {
    auto c = advance();
    while (c != '}') {
      if (c != ',') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      c = advance();
      if (c != '"') {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      // skip the key
      if (!SkipString(data_, pos_, len_)) {
        setError(SonicError::kParseErrorInvalidChar);
        return error_;
      }

      if (!consume(':')) {
        return error_;
      }

      if (skipOne() != SonicError::kErrorNone) {
        return error_;
      }

      // get the next key
      c = advance();
    }
    return kErrorNone;
  }

  enum WriteStyle { RAW, FLATTEN, QUOTE };
  enum JsonValueType { STRING, OTHER };

  template <SerializeFlags serializeFlags>
  class JsonGeneratorInterface {
   public:
    virtual bool writeRaw(StringView sv) = 0;
    virtual bool copyCurrentStructure(StringView sv) = 0;
    virtual bool copyCurrentStructureSingleResult(StringView sv) = 0;
    virtual bool copyCurrentStructureJsonTupleCodeGen(
        StringView raw, size_t index,
        std::vector<std::optional<std::string>> &result,
        JsonValueType type) = 0;
    virtual bool writeRawValue(StringView sv) = 0;
    virtual bool writeStartArray() = 0;
    virtual bool writeEndArray() = 0;
    virtual bool writeComma() = 0;
    virtual bool isEmpty() = 0;
    virtual bool isBeginArray() = 0;
    virtual ~JsonGeneratorInterface() {}
  };
  template <SerializeFlags serializeFlags>
  using JsonGeneratorFactory =
      std::function<std::shared_ptr<JsonGeneratorInterface<serializeFlags>>(
          WriteBuffer &)>;

  template <WriteStyle style,
            SerializeFlags serializeFlags = kSerializeJavaStyleFlag>
  inline bool getJsonPathArrayIndex(
      const JsonPath &path, size_t index,
      JsonGeneratorInterface<serializeFlags> *jsonGenerator,
      const JsonGeneratorFactory<serializeFlags> &jsonGeneratorFactory,
      const int64_t idx) {
    // On-demand scanning is forward-only, so a negative index cannot be
    // resolved without knowing the array length up front. Report that
    // explicitly: the loop below compares `cur_idx == idx` with cur_idx >= 0,
    // which a negative idx never satisfies, so without this check the scan
    // walks the whole array and the caller receives kErrorNoneNoMatch -- the
    // same result as a key that genuinely is not there.
    if (idx < 0) {
      setError(SonicError::kUnsupportedJsonPath);
      return false;
    }
    RETURN_FALSE_IF_PARSE_ERROR(consume('['));
    int64_t cur_idx = 0;
    bool dirty = false;
    while (peek() != ']') {
      if (cur_idx == idx) {
        dirty = getJsonPath<style, serializeFlags>(
            path, index + 1, jsonGenerator, jsonGeneratorFactory);
        while (peek() != ']') {
          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
          if (peek() == ']') {
            break;
          }
          RETURN_FALSE_IF_PARSE_ERROR(skipOne());
        }
        break;
      } else {
        RETURN_FALSE_IF_PARSE_ERROR(skipOne());
      }
      RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
      cur_idx++;
    }
    RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
    return dirty;
  }
  template <SerializeFlags serializeFlags>
  inline bool jsonTupleWithCodeGenImpl(
      const std::vector<StringView> &keys,
      JsonGeneratorInterface<serializeFlags> *jsonGenerator,
      std::vector<std::optional<std::string>> &result) {
    RETURN_FALSE_IF_PARSE_ERROR(consume('{'));

    int todo = keys.size();

    while (peek() != '}' && todo > 0) {
      int keyMatchIndex = advanceKeys(keys);
      if (error_ != SonicError::kErrorNone) {
        return false;
      }
      if (keyMatchIndex != -1) {
        todo--;
        JsonValueType type =
            peek() == '"' ? JsonValueType::STRING : JsonValueType::OTHER;
        if (peek() == 'n') {
          // do not do anything for null
          RETURN_FALSE_IF_PARSE_ERROR(skipOne());
        } else {
          const auto sv = getOne();
          if (error_ != kErrorNone) {
            return false;
          }
          const auto copy_success =
              jsonGenerator->copyCurrentStructureJsonTupleCodeGen(
                  sv, keyMatchIndex, result, type);
          if (!copy_success) {
            error_ = kParseErrorUnexpect;
            return false;
          }
        }
      }
      RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
    }

    return true;
  }
  template <SerializeFlags serializeFlags>
  inline std::vector<std::optional<std::string>> jsonTupleWithCodeGen(
      const std::vector<StringView> &keys,
      JsonGeneratorInterface<serializeFlags> *jsonGenerator, bool legacy) {
    std::vector<std::optional<std::string>> result(keys.size(), std::nullopt);
    const auto success = jsonTupleWithCodeGenImpl(keys, jsonGenerator, result);

    if (!success && !legacy) {
      std::vector<std::optional<std::string>> all_nulls(keys.size(),
                                                        std::nullopt);
      return all_nulls;
    }

    return result;
  }
  template <WriteStyle style,
            SerializeFlags serializeFlags = kSerializeJavaStyleFlag>
  inline bool getJsonPath(
      const JsonPath &path, size_t index,
      JsonGeneratorInterface<serializeFlags> *jsonGenerator,
      const JsonGeneratorFactory<serializeFlags> &jsonGeneratorFactory) {
    const bool path_is_nil = index >= path.size();
    const auto c = peek();
    const bool is_field_name = getAndClearIsFieldName();
    const bool value_string = !is_field_name && c == '"';
    const bool field_name = c == '"' && is_field_name;

    if (is_field_name && !value_string && !field_name) {
      setError(kParseErrorUnexpect);
      return false;
    }
    // superhack to guarantee advancement
    if (c == 'n' && !path_is_nil) {
      // null cannot evaluate
      RETURN_FALSE_IF_PARSE_ERROR(skipOne());
      return false;
    }
    if (value_string && !path_is_nil) {
      RETURN_FALSE_IF_PARSE_ERROR(skipOne());
      return false;
    }

    if (value_string && path_is_nil) {
      if constexpr (style == RAW) {
        const auto sv = getOne();
        if (error_ != kErrorNone) {
          return false;
        }
        if (!jsonGenerator->writeRaw(sv)) {
          setError(kParseErrorUnexpect);
          return false;
        }
        return true;
      }
    }

    if (c == '[' && path_is_nil) {
      if constexpr (style == FLATTEN) {
        RETURN_FALSE_IF_PARSE_ERROR(consume('['));
        bool dirty = false;

        while (peek() != ']') {
          dirty |= getJsonPath<FLATTEN, serializeFlags>(
              path, index + 1, jsonGenerator, jsonGeneratorFactory);
          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
        }
        RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
        return dirty;
      }
    }

    if (path_is_nil) {
      if (!jsonGenerator->isBeginArray() && !jsonGenerator->isEmpty()) {
        jsonGenerator->writeComma();
      }

      const auto sv = getOne();
      if (error_ != kErrorNone) {
        return false;
      }
      const auto copy_success = jsonGenerator->copyCurrentStructure(sv);
      if (!copy_success) {
        error_ = kParseErrorUnexpect;
        return false;
      }

      return true;
    }

    if (c == '{' && path[index].is_key()) {
      RETURN_FALSE_IF_PARSE_ERROR(consume('{'));
      bool dirty = false;
      while (peek() != '}') {
        if (dirty) {
          // Skip children
          while (peek() != '}') {
            RETURN_FALSE_IF_PARSE_ERROR(skipOne());
            RETURN_FALSE_IF_PARSE_ERROR(consume(':'));
            RETURN_FALSE_IF_PARSE_ERROR(skipOne());
            RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
          }
        } else {
          // The next "string_value" is a key
          setIsFieldName();
          dirty = getJsonPath<style, serializeFlags>(path, index, jsonGenerator,
                                                     jsonGeneratorFactory);

          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
        }
      }
      RETURN_FALSE_IF_PARSE_ERROR(consume('}'));
      return dirty;
    }

    if (c == '[' && index + 1 < path.size() && path[index].is_wildcard() &&
        path[index + 1].is_wildcard()) {
      RETURN_FALSE_IF_PARSE_ERROR(consume('['));
      bool dirty = false;
      if (!jsonGenerator->isBeginArray() && !jsonGenerator->isEmpty()) {
        jsonGenerator->writeComma();
      }
      jsonGenerator->writeStartArray();
      while (peek() != ']') {
        const auto index_plus_two = index + 2;
        dirty |= getJsonPath<FLATTEN, serializeFlags>(
            path, index_plus_two, jsonGenerator, jsonGeneratorFactory);
        RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
      }
      jsonGenerator->writeEndArray();
      RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
      return dirty;
    }

    if (c == '[' && path[index].is_wildcard()) {
      if constexpr (style != QUOTE) {
        int64_t dirty = 0;
        auto constexpr nextStyle = style == RAW ? QUOTE : style;
        WriteBuffer wb;
        auto localJsonGenerator = jsonGeneratorFactory(wb);

        RETURN_FALSE_IF_PARSE_ERROR(consume('['));
        while ((pos_ < len_) && peek() != ']') {
          size_t pos_before = pos_;
          dirty += getJsonPath<nextStyle, serializeFlags>(
                       path, index + 1, localJsonGenerator.get(),
                       jsonGeneratorFactory)
                       ? 1
                       : 0;
          if (pos_ == pos_before) {
            // getJsonPath() must consume at least one value on success/failure.
            // If not, skip the current JSON value to avoid infinite loop and
            // prevent desync by blindly advancing one byte.
            RETURN_FALSE_IF_PARSE_ERROR(skipOne());
          }
          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
        }
        if (sonic_unlikely(pos_ == len_)) {
          setError(SonicError::kParseErrorEof);
          return false;
        }
        RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
        if (dirty > 1) {
          if (!jsonGenerator->isBeginArray() && !jsonGenerator->isEmpty()) {
            jsonGenerator->writeComma();
          }
          jsonGenerator->writeStartArray();
          // should always use explicit `Size`, because there maybe '\0' in the
          // wb
          jsonGenerator->writeRawValue(wb.ToStringView());
          jsonGenerator->writeEndArray();
        } else if (dirty == 1) {
          if (!jsonGenerator->copyCurrentStructureSingleResult(
                  wb.ToStringView())) {
            setError(kParseErrorUnexpect);
            return false;
          }
        }

        return dirty > 0;
      }
    }

    if (c == '[' && path[index].is_wildcard()) {
      bool dirty = false;
      if (!jsonGenerator->isBeginArray() && !jsonGenerator->isEmpty()) {
        jsonGenerator->writeComma();
      }
      jsonGenerator->writeStartArray();
      RETURN_FALSE_IF_PARSE_ERROR(consume('['));
      while (peek() != ']') {
        const auto index_plus_one = index + 1;

        dirty |= getJsonPath<QUOTE, serializeFlags>(
            path, index_plus_one, jsonGenerator, jsonGeneratorFactory);
        RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
      }
      RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
      jsonGenerator->writeEndArray();
      return dirty;
    }

    if (c == '[' && path[index].is_index()) {
      const auto array_index = path[index].index();

      const bool path_has_two_more = index + 2 < path.size();
      if (path_has_two_more && path[index + 1].is_wildcard()) {
        return getJsonPathArrayIndex<QUOTE, serializeFlags>(
            path, index, jsonGenerator, jsonGeneratorFactory, array_index);
      }

      return getJsonPathArrayIndex<style, serializeFlags>(
          path, index, jsonGenerator, jsonGeneratorFactory, array_index);
    }

    if (field_name && path[index].is_key()) {
      const bool found = advanceKey(path[index].key());
      if (error_ != kErrorNone) {
        return false;
      }

      if (found) {
        // A null value only has to be skipped when the path continues past it,
        // because nothing can be selected out of null. When the key is the last
        // step, null is the result the caller asked for, so recurse and let the
        // path_is_nil branch emit it -- exactly what the array element path
        // already does for e.g. "$[0]" over "[null]".
        // Under FLATTEN/QUOTE this call is collecting wildcard results, where
        // nulls are deliberately dropped (see JsonPath.WildcardFiltersNull),
        // so the skip must stay unconditional there.
        if (peek() == 'n' && (style != RAW || index + 1 < path.size())) {
          // skip null
          RETURN_FALSE_IF_PARSE_ERROR(skipOne());
          return false;
        }
        return getJsonPath<style, serializeFlags>(
            path, index + 1, jsonGenerator, jsonGeneratorFactory);
      }
      return false;
    }

    if (field_name && path[index].is_wildcard()) {
      RETURN_FALSE_IF_PARSE_ERROR(skipOne());
      RETURN_FALSE_IF_PARSE_ERROR(consume(':'));
      return getJsonPath<style, serializeFlags>(path, index + 1, jsonGenerator,
                                                jsonGeneratorFactory);
    }

    if (c == '{' || c == '[') {
      if (c == '{') {
        RETURN_FALSE_IF_PARSE_ERROR(consume('{'));
        while (peek() != '}') {
          // SkipString returns a status (0/1/2) but doesn't set error_.
          // Don't use RETURN_FALSE_IF_PARSE_ERROR here.
          if (!SkipString(data_, pos_, len_)) {
            setError(SonicError::kParseErrorInvalidChar);
            return false;
          }
          RETURN_FALSE_IF_PARSE_ERROR(consume(':'));
          RETURN_FALSE_IF_PARSE_ERROR(skipOne());
          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
        }
        RETURN_FALSE_IF_PARSE_ERROR(consume('}'));
      } else if (c == '[') {
        RETURN_FALSE_IF_PARSE_ERROR(consume('['));
        while (peek() != ']') {
          RETURN_FALSE_IF_PARSE_ERROR(skipOne());
          RETURN_FALSE_IF_PARSE_ERROR(skipIfPresent(','));
        }
        RETURN_FALSE_IF_PARSE_ERROR(consume(']'));
      }
    }
    return false;
  }
  // SkipOne skip one raw json value and return the start of value, return the
  // negative if errors.
  inline SonicError getJsonPath(const JsonPath &path, size_t index,
                                std::vector<StringView> &res,
                                bool complete = false) {
    if (index >= path.size()) {
      res.push_back(getOne());
      return error_;
    }

    auto c = advance();
    if (path[index].is_wildcard()) {
      if (c == '{') {
        return traverseObject(path, index, res);
      } else if (c == '[') {
        return traverseArray(path, index, res);
      } else {
        // wildcard do nothing when meets the primitive value
        return kErrorNone;
      }
    }

    if (path[index].is_key()) {
      if (c != '{') {
        if (complete) {
          pos_--;
          skipOne();
        } else {
          setError(SonicError::kUnmatchedTypeInJsonPath);
        }
        return error_;
      }

      bool found = advanceKey(path[index].key());
      if (hasError()) {
        return error_;
      }

      if (!found) {
        return complete ? kErrorNone : kParseErrorUnknownObjKey;
      }

      error_ = getJsonPath(path, index + 1, res, complete);
      if (hasError()) {
        return error_;
      }
      return complete ? skipObjectRemain() : kErrorNone;
    }

    if (path[index].is_index()) {
      if (c != '[') {
        if (complete) {
          pos_--;
          skipOne();
        } else {
          setError(SonicError::kUnmatchedTypeInJsonPath);
        }
        return error_;
      }

      // index maybe negative
      int64_t idx = path[index].index();
      if (idx < 0) {
        setError(SonicError::kUnsupportedJsonPath);
        return error_;
      }

      bool found = advanceIndex(path[index].index());
      if (hasError()) {
        return error_;
      }

      if (found) {
        error_ = getJsonPath(path, index + 1, res, complete);
        if (!hasError() && complete) {
          return skipArrayRemain();
        }
        return error_;
      }

      // not found the index
      if (!complete) {
        return kParseErrorArrIndexOutOfRange;
      }
      return kErrorNone;
    }
    return kUnsupportedJsonPath;
  }

 public:
  SkipScanner scanner_;
  const uint8_t *data_ = nullptr;
  size_t pos_ = 0;
  size_t len_ = 0;
  SonicError error_ = SonicError::kErrorNone;
  std::vector<uint8_t> kbuf_ = {};
  bool isFieldName = false;
};
}  // namespace internal
}  // namespace sonic_json

#undef RETURN_FALSE_IF_PARSE_ERROR
