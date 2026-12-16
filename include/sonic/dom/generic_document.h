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

#include <algorithm>
#include <type_traits>
#include <utility>
#include <vector>

#include "sonic/dom/dynamicnode.h"
#include "sonic/dom/json_pointer.h"
#include "sonic/dom/parser.h"
#include "sonic/dom/root_schema_filter.h"

namespace sonic_json {

namespace internal {
template <typename A, typename = void>
struct has_clear : std::false_type {};
template <typename A>
struct has_clear<A, std::void_t<decltype(std::declval<A&>().Clear())>>
    : std::true_type {};
}  // namespace internal

template <ParseFlags parseFlags>
class Parser;
template <typename NodeType>
class GenericDocument : public NodeType {
 public:
  using node_traits = NodeTraits<NodeType>;
  using Allocator = typename node_traits::alloc_type;

  /**
   * @brief Default GenericDocument constructor.
   * @param allocator Allocator pointer to maintain all nodes' memory. If it is
   * not given or nullptr, GenericDocument will create one by itself.
   */
  GenericDocument(Allocator* allocator = nullptr)
      : NodeType(kNull), alloc_(allocator) {
    if (!alloc_) {
      own_alloc_ = std::unique_ptr<Allocator>(new Allocator());
      alloc_ = own_alloc_.get();
    }
  }

  GenericDocument(const GenericDocument& rhs) = delete;
  /**
   * @brief Move constructor
   */
  GenericDocument(GenericDocument&& rhs)
      : NodeType(std::forward<NodeType>(rhs)),
        own_alloc_(rhs.own_alloc_.release()),
        alloc_(rhs.alloc_),
        parse_result_(rhs.parse_result_),
        str_(rhs.str_),
        schema_str_(rhs.schema_str_),
        schema_str_bufs_(std::move(rhs.schema_str_bufs_)),
        str_cap_(rhs.str_cap_),
        strp_(rhs.strp_) {
    rhs.clear();
  }

  /**
   * @brief Move assignment
   */
  GenericDocument& operator=(GenericDocument&& rhs) {
    if (sonic_unlikely(this == &rhs)) {
      return *this;
    }
    // Step1: clear self memory
    // free the dynamic nodes in assignment
    NodeType::operator=(std::forward<NodeType>(rhs));
    // free the static memory if need
    if (Allocator::kNeedFree) {
      Allocator::Free(static_cast<void*>(str_));
      Allocator::Free(static_cast<void*>(schema_str_));
      for (char* buf : schema_str_bufs_) {
        Allocator::Free(static_cast<void*>(buf));
      }
      schema_str_bufs_.clear();
    }

    // Step2: assignment data member
    parse_result_ = rhs.parse_result_;
    alloc_ = rhs.alloc_;
    own_alloc_ = std::move(rhs.own_alloc_);
    str_ = rhs.str_;
    schema_str_ = rhs.schema_str_;
    schema_str_bufs_ = std::move(rhs.schema_str_bufs_);
    str_cap_ = rhs.str_cap_;
    strp_ = rhs.strp_;

    // Step3: clear rhs memory
    rhs.clear();
    return *this;
  }

  /**
   * @brief Swap function
   */
  GenericDocument& Swap(GenericDocument& rhs) {
    NodeType::Swap(rhs);
    std::swap(parse_result_, rhs.parse_result_);
    own_alloc_.swap(rhs.own_alloc_);
    std::swap(alloc_, rhs.alloc_);
    std::swap(str_, rhs.str_);
    std::swap(schema_str_, rhs.schema_str_);
    schema_str_bufs_.swap(rhs.schema_str_bufs_);
    std::swap(str_cap_, rhs.str_cap_);
    std::swap(strp_, rhs.strp_);
    return *this;
  }

  /**
   * @brief Get the reference of memory allocator.
   */
  sonic_force_inline Allocator& GetAllocator() { return *alloc_; }

  /**
   * @brief Get the reference of memory allocator.
   */
  sonic_force_inline const Allocator& GetAllocator() const { return *alloc_; }

  ~GenericDocument() { destroyDom(); }

  /**
   * @brief Parse by std::string
   * @param parseFlags combination of different ParseFlag.
   * @param json json string
   * @note If using memorypool allocator, memory will be cleared every time
   * before parsing to avoid memory overuse.
   */
  template <ParseFlags parseFlags = ParseFlags::kParseDefault>
  GenericDocument& Parse(StringView json) {
    return Parse<parseFlags>(json.data(), json.size());
  }

  template <ParseFlags parseFlags = ParseFlags::kParseDefault>
  GenericDocument& Parse(const char* data, size_t len) {
    destroyDom();
    return parseImpl<parseFlags>(data, len);
  }

  template <ParseFlags parseFlags = ParseFlags::kParseDefault>
  GenericDocument& ParseSchema(StringView json) {
    return ParseSchema<parseFlags>(json.data(), json.size());
  }

  template <ParseFlags parseFlags = ParseFlags::kParseDefault>
  GenericDocument& ParseSchema(const char* data, size_t len) {
    return parseSchemaImpl<parseFlags>(data, len);
  }

  // Callback overload: selects root members without materializing a template.
  // Missing keys are absent; order and duplicates are preserved. Rejected
  // values use the existing non-validating schema skip path. This overload
  // replaces the document; the original template overload is unchanged.
  // The predicate must not throw or retain references to the decoded key.
  template <ParseFlags parseFlags = ParseFlags::kParseDefault, typename Predicate,
            typename = decltype(static_cast<bool>(
                std::declval<const Predicate&>()(std::declval<StringView>())))>
  GenericDocument& ParseSchema(StringView json, const Predicate& keep) {
    return ParseSchema<parseFlags>(json.data(), json.size(), keep);
  }

  template <ParseFlags parseFlags = ParseFlags::kParseDefault, typename Predicate,
            typename = decltype(static_cast<bool>(
                std::declval<const Predicate&>()(std::declval<StringView>())))>
  GenericDocument& ParseSchema(const char* json, size_t len,
                               const Predicate& keep) {
    destroyDom();
    Parser<parseFlags> parser;
    internal::RootSchemaFilter<SAXHandler<NodeType>, Predicate> dom(*alloc_,
                                                                    keep);
    if (!dom.SetUp(StringView(json, len))) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    parse_result_ = allocateStringBuffer(json, len);
    if (sonic_unlikely(HasParseError())) return *this;
    parse_result_ = parser.Parse(str_, len, dom);
    if (sonic_unlikely(dom.oom_)) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    if (sonic_unlikely(HasParseError())) return *this;
    NodeType::operator=(std::move(dom.st_[0]));
    return *this;
  }

  /**
   * @brief Parse by std::string
   * @param parseFlags combination of different ParseFlag.
   * @param json json string pointer
   * @param len json string size
   * @param path the query path of the json keys
   * @note If using memorypool allocator, memory will be cleared every time
   * before parsing to avoid memory overuse.
   */
  template <ParseFlags parseFlags = ParseFlags::kParseDefault,
            typename JPStringType = SONIC_JSON_POINTER_NODE_STRING_DEFAULT_TYPE>
  GenericDocument& ParseOnDemand(StringView json,
                                 const GenericJsonPointer<JPStringType>& path) {
    return ParseOnDemand(json.data(), json.size(), path);
  }

  template <ParseFlags parseFlags = ParseFlags::kParseDefault,
            typename JPStringType = SONIC_JSON_POINTER_NODE_STRING_DEFAULT_TYPE>
  GenericDocument& ParseOnDemand(const char* data, size_t len,
                                 const GenericJsonPointer<JPStringType>& path) {
    destroyDom();
    return parseOnDemandImpl<parseFlags, JPStringType>(data, len, path);
  }
  /**
   * @brief Check parse has error
   */
  bool HasParseError() const { return parse_result_.Error() != kErrorNone; }

  /*
   * @brief Get parse error no.
   */
  sonic_force_inline SonicError GetParseError() const {
    return parse_result_.Error();
  }

  /*
   * @brief Get where has parse error
   */
  sonic_force_inline size_t GetErrorOffset() const {
    return parse_result_.Offset();
  }

 private:
  sonic_force_inline void clear() {
    parse_result_ = ParseResult();
    own_alloc_ = nullptr;
    alloc_ = nullptr;
    str_ = nullptr;
    schema_str_ = nullptr;
    schema_str_bufs_.clear();
  }

  void destroyDom() {
    if constexpr (!Allocator::kNeedFree) {
      this->setType(kNull);
      if (own_alloc_) {
        if constexpr (internal::has_clear<Allocator>::value) {
          alloc_->Clear();
        }
        str_ = nullptr;
        schema_str_ = nullptr;
      }
      return;
    }
    // NOTE: must free dynamic nodes at first
    reinterpret_cast<DNode<Allocator>*>(this)->~DNode();
    Allocator::Free(str_);
    Allocator::Free(schema_str_);
    for (char* buf : schema_str_bufs_) {
      Allocator::Free(buf);
    }
    schema_str_bufs_.clear();
    // Avoid Double Free
    str_ = nullptr;
    schema_str_ = nullptr;
    this->setType(kNull);
  }

  template <ParseFlags parseFlags>
  GenericDocument& parseImpl(const char* json, size_t len) {
    Parser<parseFlags> p;
    SAXHandler<NodeType> sax(*alloc_);
    if (!sax.SetUp(StringView(json, len))) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    parse_result_ = allocateStringBuffer(json, len);
    if (sonic_unlikely(HasParseError())) {
      return *this;
    }
    parse_result_ = p.Parse(str_, len, sax);
    if (sonic_unlikely(sax.oom_)) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    if (sonic_unlikely(HasParseError())) {
      return *this;
    }
    NodeType::operator=(std::move(sax.st_[0]));
    return *this;
  }

  template <ParseFlags parseFlags>
  GenericDocument& parseSchemaImpl(const char* json, size_t len) {
    Parser<parseFlags> p;
    SchemaHandler<NodeType> sax(this, *alloc_);
    if (!sax.SetUp(StringView(json, len))) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    parse_result_ = allocateSchemaStringBuffer(json, len);
    if (sonic_unlikely(HasParseError())) {
      return *this;
    }
    parse_result_ = p.Parse(schema_str_, len, sax);
    if (sonic_unlikely(sax.oom_)) {
      parse_result_ = kErrorNoMem;
      return *this;
    }
    if (sonic_unlikely(HasParseError())) {
      return *this;
    }
    return *this;
  }

  template <ParseFlags parseFlags, typename JPStringType>
  GenericDocument& parseOnDemandImpl(
      const char* json, size_t len,
      const GenericJsonPointer<JPStringType>& path) {
    // get the target json field
    StringView target;
    parse_result_ = GetOnDemand(StringView(json, len), path, target);
    if (sonic_unlikely(HasParseError())) {
      return *this;
    }
    // parse the target field
    return parseImpl<parseFlags>(target.data(), target.size());
  }

  SonicError allocateStringBuffer(const char* json, size_t len) {
    size_t pad_len = len + 64;
    str_ = (char*)(alloc_->Malloc(pad_len));
    if (str_ == nullptr) {
      return kErrorNoMem;
    }
    std::memcpy(str_, json, len);
    // Add ending mask to support parsing invalid json
    str_[len] = 'x';
    str_[len + 1] = '"';
    str_[len + 2] = 'x';
    return kErrorNone;
  }

  SonicError allocateSchemaStringBuffer(const char* json, size_t len) {
    if (Allocator::kNeedFree && schema_str_ != nullptr) {
      schema_str_bufs_.push_back(schema_str_);
      schema_str_ = nullptr;
    }
    size_t pad_len = len + 64;
    schema_str_ = (char*)(alloc_->Malloc(pad_len));
    if (schema_str_ == nullptr) {
      return kErrorNoMem;
    }
    std::memcpy(schema_str_, json, len);
    // Add ending mask to support parsing invalid json
    schema_str_[len] = 'x';
    schema_str_[len + 1] = '"';
    schema_str_[len + 2] = 'x';
    return kErrorNone;
  }
  template <ParseFlags parseFlags>
  friend class Parser;

  // Note: it is a callback function in parse.parse_impl
  void copyToRoot(DNode<Allocator>& node) {
    // copy to inherited DNode member
    NodeType::operator=(std::move(node));
  }

  std::unique_ptr<Allocator> own_alloc_{nullptr};
  Allocator* alloc_{nullptr};  // maybe external allocator
  ParseResult parse_result_{};

  // Node Buffer for internal stack
  DNode<Allocator>* st_{nullptr};
  size_t cap_{0};
  long np_{0};

  // String Buffer for all parsed string values
  char* str_{nullptr};
  char* schema_str_{nullptr};
  std::vector<char*> schema_str_bufs_{};
  size_t str_cap_{0};
  long strp_{0};
};

using Document = GenericDocument<DNode<SONIC_DEFAULT_ALLOCATOR>>;

}  // namespace sonic_json
