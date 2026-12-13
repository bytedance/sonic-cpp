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

#include <string>

#include "sonic/dom/type.h"
#include "sonic/internal/arch/simd_base.h"
#include "sonic/string_view.h"
#include "sonic/writebuffer.h"

namespace sonic_json {

template <typename NodeType>
class GenericDocument;

template <typename NodeType>
class SchemaHandler {
 public:
  using Allocator = typename NodeType::AllocatorType;
  using MemberType = typename NodeType::MemberNode;

  bool oom_{false};

  SchemaHandler() = default;
  SchemaHandler(NodeType *root, Allocator &alloc)
      : parent_node_(root),
        cur_node_(root),
        remaining_mask_(initRemainingMask(root)),
        alloc_(&alloc) {
    parent_st_.reserve(16);
  }

  SchemaHandler(const SchemaHandler &) = delete;
  SchemaHandler &operator=(const SchemaHandler &rhs) = delete;
  SchemaHandler(SchemaHandler &&rhs)
      : oom_(rhs.oom_),
        st_(rhs.st_),
        parent_node_(rhs.parent_node_),
        cur_node_(rhs.cur_node_),
        np_(rhs.np_),
        cap_(rhs.cap_),
        parent_(rhs.parent_),
        remaining_mask_(rhs.remaining_mask_),
        alloc_(rhs.alloc_) {
    rhs.st_ = nullptr;
    rhs.parent_node_ = nullptr;
    rhs.cur_node_ = nullptr;
    rhs.cap_ = 0;
    rhs.np_ = 0;
    rhs.remaining_mask_ = 0;
    rhs.alloc_ = nullptr;
    rhs.oom_ = false;
    parent_st_ = std::move(rhs.parent_st_);
  }

  SchemaHandler &operator=(SchemaHandler &&rhs) {
    if (sonic_unlikely(this == &rhs)) {
      return *this;
    }
    TearDown();
    st_ = rhs.st_;
    parent_node_ = rhs.parent_node_;
    cur_node_ = rhs.cur_node_;
    np_ = rhs.np_;
    cap_ = rhs.cap_;
    parent_ = rhs.parent_;
    remaining_mask_ = rhs.remaining_mask_;
    alloc_ = rhs.alloc_;
    oom_ = rhs.oom_;

    rhs.st_ = nullptr;
    rhs.parent_node_ = nullptr;
    rhs.cur_node_ = nullptr;
    rhs.np_ = 0;
    rhs.cap_ = 0;
    rhs.parent_ = 0;
    rhs.remaining_mask_ = 0;
    rhs.alloc_ = nullptr;
    rhs.oom_ = false;
    parent_st_ = std::move(rhs.parent_st_);
    return *this;
  }

  ~SchemaHandler() { TearDown(); }

  sonic_force_inline bool SetUp(StringView json) {
    size_t len = json.size();
    size_t cap = len / 2 + 2;
    if (cap < 16) cap = 16;
    if (!st_ || cap_ < cap) {
      NodeType *new_st = static_cast<NodeType *>(
          std::realloc((void *)(st_), sizeof(NodeType) * cap));
      if (!new_st) return false;
      st_ = new_st;
      cap_ = cap;
    }
    return true;
  }

  sonic_force_inline void TearDown() {
    if (st_ == nullptr) return;
    for (size_t i = 0; i < np_; i++) {
      st_[i].~NodeType();
    }
    std::free(st_);
    st_ = nullptr;
  }

#define SONIC_ADD_NODE()       \
  do {                         \
    if (!node()) return false; \
  } while (0)

  sonic_force_inline bool Null() noexcept {
    if (cur_node_) {
      cur_node_->SetNull();
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType(kNull);
    return true;
  }

  sonic_force_inline bool Bool(bool val) noexcept {
    if (cur_node_) {
      cur_node_->SetBool(val);
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType(val);
    return true;
  }

  sonic_force_inline bool Uint(uint64_t val) noexcept {
    if (cur_node_) {
      cur_node_->SetUint64(val);
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType(val);
    return true;
  }

  sonic_force_inline bool Int(int64_t val) noexcept {
    if (cur_node_) {
      cur_node_->SetInt64(val);
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType(val);
    return true;
  }

  sonic_force_inline bool Double(double val) noexcept {
    if (cur_node_) {
      cur_node_->SetDouble(val);
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType(val);
    return true;
  }

  sonic_force_inline bool Raw(const char *data, size_t len) {
    if (cur_node_) {
      cur_node_->setRaw(StringView(data, len));
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType();
    st_[np_ - 1].setRaw(StringView(data, len));
    return true;
  }

  sonic_force_inline bool Key(StringView s) {
    if (parent_node_ && parent_node_->IsObject()) {
      if (remaining_mask_ == 0) {
        cur_node_ = nullptr;
        return false;
      }
      auto m = parent_node_->FindMember(s);
      if (m != parent_node_->MemberEnd()) {
        cur_node_ = &(m->value);
        if (parent_node_->Size() <= 64) {
          size_t idx = static_cast<size_t>(m - parent_node_->MemberBegin());
          remaining_mask_ &= ~(uint64_t(1) << idx);
        }
        return true;
      } else {
        cur_node_ = nullptr;
        return false;
      }
    }
    // parent node ptr doesn't exist, we need save value into a new object.
    // cur_node_ need to be set as nullptr!
    cur_node_ = nullptr;
    return stringImpl(s);
  }

  sonic_force_inline bool String(StringView s) {
    if (cur_node_) {
      cur_node_->SetString(s, *alloc_);
    } else {
      return stringImpl(s);
    }
    return true;
  }

  sonic_force_inline bool StartObject() noexcept {
    if (cur_node_) {
      parent_st_.push_back(ParentFrame{parent_node_, remaining_mask_});
      parent_node_ = cur_node_;
      cur_node_ = nullptr;
      if (!parent_node_->IsObject() || parent_node_->Size() == 0) {
        parent_st_.push_back(ParentFrame{parent_node_, 0});
        parent_node_ = nullptr;
      } else {
        remaining_mask_ = initRemainingMask(parent_node_);
      }
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType();
    NodeType *cur = &st_[np_ - 1];
    cur->o.next.ofs = parent_;
    parent_ = np_ - 1;
    return true;
  }

  sonic_force_inline bool StartArray() noexcept {
    if (cur_node_) {
      parent_st_.push_back(ParentFrame{parent_node_, remaining_mask_});
      parent_st_.push_back(ParentFrame{cur_node_, 0});
      parent_node_ = nullptr;
      cur_node_ = nullptr;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType();
    NodeType *cur = &st_[np_ - 1];
    cur->o.next.ofs = parent_;
    parent_ = np_ - 1;
    return true;
  }

  sonic_force_inline bool NumStr(StringView s) {
    if (cur_node_) {
      cur_node_->setLength(s.size(), kNumStr);
      cur_node_->sv.p = s.data();
      return true;
    }
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType();
    st_[np_ - 1].setLength(s.size(), kNumStr);
    st_[np_ - 1].sv.p = s.data();
    return true;
  }

  sonic_force_inline bool EndObject(uint32_t pairs) {
    if (parent_node_ && parent_node_->IsObject()) {
      ParentFrame frame = parent_st_.back();
      parent_st_.pop_back();
      parent_node_ = frame.node;
      remaining_mask_ = frame.remaining_mask;
      cur_node_ = nullptr;
      return true;
    }
    // all object is need create
    NodeType *obj_ptr;
    void *obj_member_ptr;
    if (parent_ == 0) {
      obj_ptr = parent_st_.back().node;
      obj_member_ptr = &st_[0];
      parent_st_.pop_back();
      // restore parent node ptr and remaining mask
      ParentFrame frame = parent_st_.back();
      parent_st_.pop_back();
      parent_node_ = frame.node;
      remaining_mask_ = frame.remaining_mask;
      cur_node_ = nullptr;
      np_ = 0;
      parent_ = 0;
      obj_ptr->~NodeType();
      new (obj_ptr) NodeType();
    } else {
      obj_ptr = &(st_[parent_]);
      obj_member_ptr = &st_[parent_ + 1];
      np_ = parent_ + 1;
      parent_ = obj_ptr->o.next.ofs;
    }
    NodeType &obj = *obj_ptr;
    obj.setLength(pairs, kObject);
    if (pairs) {
      void *mem = obj.template containerMalloc<MemberType>(pairs, *alloc_);
      if (sonic_unlikely(mem == nullptr)) {
        NodeType *children = static_cast<NodeType *>(obj_member_ptr);
        for (size_t i = 0; i < size_t(pairs) * 2; i++) children[i].~NodeType();
        obj.setLength(0, kObject);
        obj.setChildren(nullptr);
        oom_ = true;
      } else {
        obj.setChildren(mem);
        internal::Xmemcpy<sizeof(MemberType)>(
            (void *)obj.getObjChildrenFirstUnsafe(), obj_member_ptr, pairs);
      }
    } else {
      obj.setChildren(nullptr);
    }
    return !oom_;
  }

  sonic_force_inline bool EndArray(uint32_t count) {
    // Assert cur_node != nullptr!!
    NodeType *arr_ptr;
    void *arr_element_ptr;
    if (parent_ == 0) {
      arr_ptr = parent_st_.back().node;
      arr_element_ptr = &st_[1];
      parent_st_.pop_back();
      ParentFrame frame = parent_st_.back();
      parent_st_.pop_back();
      parent_node_ = frame.node;
      remaining_mask_ = frame.remaining_mask;
      cur_node_ = nullptr;
      np_ = 0;
      parent_ = 0;
      arr_ptr->~NodeType();
      new (arr_ptr) NodeType();
    } else {
      arr_ptr = &st_[parent_];
      arr_element_ptr = &st_[parent_ + 1];
      np_ = parent_ + 1;
      parent_ = arr_ptr->o.next.ofs;
    }
    NodeType &arr = *arr_ptr;
    arr.setLength(count, kArray);
    if (count) {
      void *mem = arr.template containerMalloc<NodeType>(count, *alloc_);
      if (sonic_unlikely(mem == nullptr)) {
        NodeType *children = static_cast<NodeType *>(arr_element_ptr);
        for (size_t i = 0; i < count; i++) children[i].~NodeType();
        arr.setLength(0, kArray);
        arr.setChildren(nullptr);
        oom_ = true;
      } else {
        arr.setChildren(mem);
        internal::Xmemcpy<sizeof(NodeType)>(
            (void *)arr.getArrChildrenFirstUnsafe(), arr_element_ptr, count);
      }
    } else {
      arr.setChildren(nullptr);
    }
    return !oom_;
  }
  static constexpr bool check_key_return = true;

 private:
  friend class GenericDocument<NodeType>;

  sonic_force_inline bool stringImpl(StringView s) {
    SONIC_ADD_NODE();
    new (&st_[np_ - 1]) NodeType();
    st_[np_ - 1].setLength(s.size(), kStringCopy);
    st_[np_ - 1].sv.p = s.data();
    return true;
  }

#undef SONIC_ADD_NODE

  sonic_force_inline bool node() noexcept {
    if (sonic_likely(np_ < cap_)) {
      np_++;
      return true;
    } else {
      return false;
    }
  }

  struct ParentFrame {
    NodeType *node;
    uint64_t remaining_mask;
  };

  static sonic_force_inline uint64_t
  initRemainingMask(const NodeType *node) noexcept {
    if (!node || !node->IsObject()) return ~uint64_t(0);
    size_t sz = node->Size();
    if (sz == 0) return 0;
    if (sz >= 64) return ~uint64_t(0);
    return (uint64_t(1) << sz) - 1;
  }

  NodeType *st_{nullptr};
  NodeType *parent_node_{nullptr};
  NodeType *cur_node_{nullptr};
  size_t np_{0};
  size_t cap_{0};
  size_t parent_{0};
  uint64_t remaining_mask_{0};
  Allocator *alloc_{nullptr};
  std::vector<ParentFrame> parent_st_{};
};

}  // namespace sonic_json
