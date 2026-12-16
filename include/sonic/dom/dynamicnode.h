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

#include <map>
#include <type_traits>
#include <utility>

#include "sonic/allocator.h"
#include "sonic/dom/genericnode.h"
#include "sonic/dom/handler.h"
#include "sonic/dom/schema_handler.h"
#include "sonic/dom/serialize.h"
#include "sonic/dom/type.h"
#include "sonic/error.h"
#include "sonic/internal/ftoa.h"
#include "sonic/writebuffer.h"

namespace sonic_json {

// OOM invariant: mutating operations (Reserve, AddMember, PushBack, ...)
// leave the node unchanged on allocation failure rather than propagating an
// error. Callers that need to detect OOM should use Allocator::HadOom().
template <typename Allocator = SONIC_DEFAULT_ALLOCATOR>
class DNode : public GenericNode<DNode<Allocator>> {
 public:
  using NodeType = DNode;
  using BaseNode = GenericNode<DNode<Allocator>>;
  using AllocatorType = Allocator;
  using MemberNode = typename NodeTraits<DNode>::MemberNode;
  using MemberIterator = typename NodeTraits<DNode>::MemberIterator;
  using ConstMemberIterator = typename NodeTraits<DNode>::ConstMemberIterator;
  using ValueIterator = typename NodeTraits<DNode>::ValueIterator;
  using ConstValueIterator = typename NodeTraits<DNode>::ConstValueIterator;

  friend class SAXHandler<DNode>;
  friend class LazySAXHandler<DNode>;
  friend class SchemaHandler<DNode>;

  friend BaseNode;
  template <typename>
  friend class DNode;
  template <SerializeFlags serializeFlags, typename NodeType>
  friend SonicError internal::SerializeImpl(const NodeType*, WriteBuffer&);

  // constructor
  using BaseNode::BaseNode;
  /**
   * @brief move constructor
   * @param rhs moved value, must be a rvalue reference
   */
  DNode() noexcept : BaseNode() {}
  DNode(DNode&& rhs) noexcept : BaseNode() { rawAssign(rhs); }
  DNode(const DNode& rhs) = delete;

  /**
   * @brief copy constructor
   * @tparam rhs class Allocator type
   * @param rhs copied value reference
   * @param alloc allocator reference that maintain this node memory
   * @param copyString false defautlly, copy const string or not.
   */
  template <typename SourceAllocator>
  DNode(const DNode<SourceAllocator>& rhs, Allocator& alloc,
        bool copyString = false)
      : BaseNode() {
    using rhsNodeType = DNode<SourceAllocator>;
    switch (rhs.getBasicType()) {
      case kObject: {
        size_t count = rhs.Size();
        this->o.len = rhs.getTypeAndLen();  // Copy size and type.
        if (count > 0) {
          void* mem = containerMalloc<MemberNode>(count, alloc);
          if (sonic_unlikely(mem == nullptr)) {
            this->setLength(0, kObject);
            setChildren(nullptr);
            break;
          }
          rhsNodeType* rn = rhs.getObjChildrenFirst();
          DNode* ln = (DNode*)((char*)mem + sizeof(MetaNode));
          for (size_t i = 0; i < count * 2; i += 2) {
            new (ln + i) DNode(*(rn + i), alloc, copyString);
            new (ln + i + 1) DNode(*(rn + i + 1), alloc, copyString);
          }
          setChildren(mem);
        } else {
          setChildren(nullptr);
        }
        break;
      }
      case kArray: {
        size_t a_size = rhs.Size();
        this->a.len = rhs.getTypeAndLen();  // Copy size and type.
        if (a_size > 0) {
          void* mem = containerMalloc<DNode>(a_size, alloc);
          if (sonic_unlikely(mem == nullptr)) {
            this->setLength(0, kArray);
            setChildren(nullptr);
            break;
          }
          rhsNodeType* rn = rhs.getArrChildrenFirst();
          DNode* ln = (DNode*)((char*)mem + sizeof(MetaNode));
          for (size_t i = 0; i < a_size; ++i) {
            new (ln + i) DNode(*(rn + i), alloc, copyString);
          }
          setChildren(mem);
          setCapacity(a_size);
        } else {
          setChildren(nullptr);
        }
        break;
      }
      case kString: {
        this->sv.len = rhs.getTypeAndLen();  // Copy size and type.
        if (rhs.GetType() != kStringConst || copyString) {
          this->StringCopy(rhs.GetStringView().data(), rhs.Size(), alloc);
        } else {
          this->sv.p = rhs.GetStringView().data();
        }
        break;
      }
      case kNumber: {
        if (rhs.GetType() != kNumStr) {
          std::memcpy(&(this->data), &rhs, sizeof(this->data));
          break;
        }
        [[fallthrough]];
      }
      case kRaw: {
        size_t len = rhs.Size();
        char* p = static_cast<char*>(alloc.Malloc(len + 1));
        if (p) {
          // Mark buffer as owned so destroy() will free it for kNeedFree alloc.
          this->sv.len = rhs.getTypeAndLen() | kOwnedStringMask;
          this->sv.p = p;
          std::memcpy(const_cast<char*>(this->sv.p), rhs.GetStringView().data(),
                      len);
          const_cast<char*>(this->sv.p)[len] = '\0';
        } else {
          this->sv.p = "";
          this->setLength(0, rhs.GetType());
        }
        break;
      }
      default:
        std::memcpy(&(this->data), &rhs, sizeof(this->data));
        break;
    }
  }

  /**
   * @brief destructor
   */
  ~DNode() {
    if (!Allocator::kNeedFree) {
      return;
    }
    destroy();
  }

  DNode& operator=(const DNode& rhs) = delete;
  DNode& operator=(DNode& rhs) = delete;
  /**
   * @brief move assignment
   * @param rhs rvalue reference to right hand side
   * @return DNode& this reference
   */
  DNode& operator=(DNode&& rhs) {
    if (sonic_likely(this != &rhs)) {
      // Can't destroy "this" before assigning "rhs", otherwise "rhs"
      // could be used after free if it's a sub-node of "this",
      // hence the temporary dance.
      // Copied from RapidJSON.
      DNode temp;
      temp.rawAssign(rhs);
      this->destroy();
      rawAssign(temp);
    }
    return *this;
  }

  using BaseNode::operator==;
  /**
   * @brief compare with another node
   * @tparam SourceAllocator Allocator type of rhs
   * @param rhs right hand side
   * @retval true equals to
   * @retval false not equals to
   */
  template <typename SourceAllocator>
  bool operator==(const DNode<SourceAllocator>& rhs) const noexcept {
    if (this->getBasicType() != rhs.getBasicType()) {
      return false;
    }
    switch (this->GetType()) {
      case kObject: {
        const size_t n = this->Size();
        if (n != rhs.Size()) {
          return false;
        }
        auto lhs_b = this->MemberBegin();
        auto rhs_b = rhs.MemberBegin();
        if (n <= 64) {
          uint64_t matched_mask = 0;
          for (size_t i = 0; i < n; ++i) {
            bool found = false;
            for (size_t j = 0; j < n; ++j) {
              if ((matched_mask & (uint64_t(1) << j)) != 0) {
                continue;
              }
              if (lhs_b[i].name.GetStringView() ==
                      rhs_b[j].name.GetStringView() &&
                  lhs_b[i].value == rhs_b[j].value) {
                matched_mask |= (uint64_t(1) << j);
                found = true;
                break;
              }
            }
            if (!found) {
              return false;
            }
          }
          return true;
        }
        for (size_t i = 0; i < n; ++i) {
          StringView key = lhs_b[i].name.GetStringView();
          bool already_checked = false;
          for (size_t prev = 0; prev < i; ++prev) {
            if (lhs_b[prev].name.GetStringView() == key &&
                lhs_b[prev].value == lhs_b[i].value) {
              already_checked = true;
              break;
            }
          }
          if (already_checked) {
            continue;
          }
          size_t lhs_count = 1;
          for (size_t k = i + 1; k < n; ++k) {
            if (lhs_b[k].name.GetStringView() == key &&
                lhs_b[k].value == lhs_b[i].value) {
              ++lhs_count;
            }
          }
          size_t rhs_count = 0;
          for (size_t j = 0; j < n; ++j) {
            if (rhs_b[j].name.GetStringView() == key &&
                rhs_b[j].value == lhs_b[i].value) {
              ++rhs_count;
            }
          }
          if (lhs_count != rhs_count) {
            return false;
          }
        }
        return true;
      }
      case kArray: {
        if (this->Size() != rhs.Size()) {
          return false;
        }
        auto rhs_it = rhs.Begin();
        for (auto lhs_it = this->Begin(), lhs_e = this->End(); lhs_it != lhs_e;
             ++rhs_it, ++lhs_it) {
          if (*lhs_it != *rhs_it) {
            return false;
          }
        }
        return true;
      }

      case kStringCopy:
      case kStringFree:
      case kStringConst:
      case kNumStr:
      case kRaw:
        return this->GetStringView() == rhs.GetStringView();

      case kReal:
      case kSint:
      case kUint:
        if (this->GetType() != rhs.GetType()) {
          return false;
        }
        // Exactly equal for double.
        return !std::memcmp(this, &rhs, sizeof(rhs));

      default:
        return this->GetType() == rhs.GetType();
    }
  }

  using BaseNode::operator!=;
  /**
   * @brief operator!=
   */
  template <typename SourceAllocator>
  bool operator!=(const DNode<SourceAllocator>& rhs) const noexcept {
    return !(*this == rhs);
  }

  // Object APIs

  using BaseNode::operator[];
  using BaseNode::FindMember;

  /**
   * @brief Find a specific member in an object. A member is a pair node of key
   * and name.
   * @param key target name pointer
   * @param len target name length
   * @retval MemberEnd() not found
   * @retval others iterator for found member
   * @note If target name is a literal string, string_view can be optimized by
   * compiler. This function will provide a better memcmp implementation than
   * std::memcmp while length is not too large.
   */
  sonic_force_inline MemberIterator FindMember(const char* key,
                                               size_t len) noexcept {
    return findMemberImpl(key, len);
  }

  /**
   * @brief Find a specific member in an object. A member is a pair node of key
   * and name.
   * @param key target name pointer
   * @param len target name length
   * @retval MemberEnd() not found
   * @retval others iterator for found member
   * @note If target name is a literal string, string_view can be optimized by
   * compiler. This function will provide a better memcmp implementation than
   * std::memcmp while length is not too large.
   */
  sonic_force_inline ConstMemberIterator FindMember(const char* key,
                                                    size_t len) const noexcept {
    return findMemberImpl(key, len);
  }

  using BaseNode::HasMember;

  /**
   * @brief Create a map to trace all members of this object.
   * @param alloc allocator that maintain this node's memory
   * @retval true successful
   * @retval false failed, which means that no memory can be allocated by
   * allocator.
   */
  bool CreateMap(Allocator& alloc) {
    sonic_assert(this->IsObject());
    sonic_assert(this->Capacity() >= this->Size());
    // Empty object: reserve meta storage first so children() is non-null.
    // If the reserve OOMs, children() stays null and we bail instead of
    // dereferencing it via getMapUnsafe() / setMap.
    if (nullptr == children()) {
      this->memberReserveImpl(16, alloc);
      if (nullptr == children()) return false;
    }
    if (getMapUnsafe()) return true;
    map_type* map = static_cast<map_type*>(alloc.Malloc(sizeof(map_type)));
    if (nullptr == map) return false;
    new (map) map_type(MAType(&alloc));
    MemberNode* m = (MemberNode*)getObjChildrenFirstUnsafe();
    for (size_t i = 0; i < this->Size(); ++i) {
      map->emplace(std::make_pair((m + i)->name.GetStringView(), i));
    }
    setMap(map);
    return true;
  }

  bool atJsonPathImpl(const internal::JsonPath& path, size_t index,
                      std::vector<DNode*>& res) {
    return atJsonPathImplCommon<DNode*>(this, path, index, res);
  }

  bool atJsonPathImpl(const internal::JsonPath& path, size_t index,
                      std::vector<const DNode*>& res) const {
    return atJsonPathImplCommon<const DNode*>(this, path, index, res);
  }

  /**
   * @brief Destroy the created map. This means that you don't want maintain the
   * map anymore.
   */
  void DestroyMap() {
    sonic_assert(this->IsObject());
    if (getMap()) {
      getMap()->~map_type();
      Allocator::Free(getMap());
      setMap(nullptr);
    }
  }

  using BaseNode::RemoveMember;

  /**
   * @brief Copy another node depthly.
   * @tparam SourceAllocator another-node's allocator type
   * @param rhs source node.
   * @param alloc reference of allocator which maintains this node's memory
   * @param copyString whether copy const string in source node, default is not.
   * @return DNode& reference to this node to support streaming APIs
   * @node This function will recursively. If json-tree is too depth, this
   * function maybe cause stackoveflow.
   */
  template <typename SourceAllocator>
  DNode& CopyFrom(const DNode<SourceAllocator>& rhs, Allocator& alloc,
                  bool copyString = false) {
    DNode temp(rhs, alloc, copyString);
    *this = std::move(temp);
    return *this;
  }

  /**
   * @brief move another node to this.
   * @param rhs source node
   */

 private:
  using MSType = StringView;
  using MAType = MapAllocator<std::pair<const MSType, size_t>, Allocator>;
#if defined(SONIC_STATIC_DISPATCH)
  struct Less {
    bool operator()(MSType s1, MSType s2) const {
      size_t n1 = s1.size(), n2 = s2.size();
      const size_t len = std::min(n1, n2);
      int cmp = internal::InlinedMemcmp(s1.data(), s2.data(), len);
      return cmp < 0 || (cmp == 0 && n1 < n2);
    }
  };
  using map_type = std::multimap<MSType, size_t, Less, MAType>;
#else
  using map_type = std::multimap<MSType, size_t, std::less<MSType>, MAType>;
#endif

  struct MetaNode {
    size_t cap;
    map_type* map;

    ~MetaNode() {
      if (map) {
        map->~map_type();
        Allocator::Free(map);
      }
    }
    MetaNode() : cap{0}, map{nullptr} {}
    MetaNode(size_t n) : cap{n}, map{nullptr} {}
    void SetMetaCap(size_t n) { cap = n; }
  };

  // Set APIs
  DNode& setNullImpl() {
    this->destroy();
    new (this) BaseNode(kNull);
    return *this;
  }

  DNode& setBoolImpl(bool b) {
    this->destroy();
    new (this) BaseNode(b);
    return *this;
  }

  DNode& setObjectImpl() {
    this->destroy();
    new (this) BaseNode(kObject);
    setChildren(nullptr);
    return *this;
  }

  DNode& setArrayImpl() {
    this->destroy();
    new (this) BaseNode(kArray);
    setChildren(nullptr);
    return *this;
  }

  DNode& setIntImpl(int i) {
    this->destroy();
    new (this) BaseNode(i);
    return *this;
  }

  DNode& setUintImpl(unsigned int i) {
    this->destroy();
    new (this) BaseNode(i);
    return *this;
  }

  DNode& setInt64Impl(int64_t i) {
    this->destroy();
    new (this) BaseNode(i);
    return *this;
  }

  DNode& setUint64Impl(uint64_t i) {
    this->destroy();
    new (this) BaseNode(i);
    return *this;
  }

  DNode& setDoubleImpl(double d) {
    this->destroy();
    new (this) BaseNode(d);
    return *this;
  }

  DNode& setStringImpl(const char* s, size_t len) {
    this->destroy();
    new (this) BaseNode(s, len);
    return *this;
  }

  DNode& setStringImpl(const char* s, size_t len, Allocator& alloc) {
    this->destroy();
    new (this) BaseNode(s, len, alloc);
    return *this;
  }

  DNode& setRawImpl(StringView s) { return setRawLikeImpl(s, kRaw); }

  DNode& setRawImpl(StringView s, Allocator& alloc) {
    return setRawLikeImpl(s, kRaw, alloc);
  }

  DNode& setStringNumberImpl(StringView s) {
    return setRawLikeImpl(s, kNumStr);
  }

  DNode& setStringNumberImpl(StringView s, Allocator& alloc) {
    return setRawLikeImpl(s, kNumStr, alloc);
  }

  DNode& setRawLikeImpl(StringView s, TypeFlag typ) {
    this->destroy();
    this->raw.p = s.data();
    this->setLength(s.size(), typ);
    return *this;
  }

  DNode& setRawLikeImpl(StringView s, TypeFlag typ, Allocator& alloc) {
    this->destroy();
    size_t len = s.size();
    char* p = static_cast<char*>(alloc.Malloc(len + 1));
    if (p) {
      std::memcpy(p, s.data(), len);
      p[len] = '\0';
      this->raw.p = p;
      // Mark buffer as owned so destroy() will free it for kNeedFree alloc.
      this->setLength(len, static_cast<TypeFlag>(static_cast<uint64_t>(typ) |
                                                 kOwnedStringMask));
    } else {
      this->raw.p = "";
      this->setLength(0, typ);
    }
    return *this;
  }

  DNode& popBackImpl() {
    getArrChildrenFirstUnsafe()[this->Size() - 1].~DNode();
    this->subLength(1);
    return *this;
  }

  DNode& reserveImpl(size_t new_cap, Allocator& alloc) {
    if (new_cap > this->Capacity()) {
      void* mem =
          containerRealloc<DNode>(children(), this->Capacity(), new_cap, alloc);
      if (sonic_likely(mem != nullptr)) setChildren(mem);
    }
    return *this;
  }

  ValueIterator beginImpl() noexcept {
    return ValueIterator(getArrChildrenFirst());
  }

  ConstValueIterator cbeginImpl() const noexcept {
    return ConstValueIterator(getArrChildrenFirst());
  }

  ValueIterator endImpl() noexcept {
    return ValueIterator(getArrChildrenFirst()) + this->Size();
  }

  ConstValueIterator cendImpl() const noexcept {
    return ConstValueIterator(getArrChildrenFirst()) + this->Size();
  }

  DNode& backImpl() const noexcept {
    return *(getArrChildrenFirst() + this->Size() - 1);
  }

  size_t capacityImpl() const noexcept {
    return children() != nullptr ? meta()->cap : 0;
  }

  template <typename ResPtr, typename SelfPtr>
  static bool atJsonPathImplCommon(SelfPtr self, const internal::JsonPath& path,
                                   size_t index, std::vector<ResPtr>& res) {
    static_assert(std::is_pointer<ResPtr>::value,
                  "ResPtr must be a pointer type");
    if (index >= path.size()) {
      res.push_back(reinterpret_cast<ResPtr>(self));
      return true;
    }

    if (path[index].is_wildcard()) {
      // select nothing from the primitive JSON value
      if (!self->IsObject() && !self->IsArray()) {
        return true;
      }
      using CurPtr = std::conditional_t<
          std::is_const<std::remove_pointer_t<ResPtr>>::value, const DNode*,
          DNode*>;
      CurPtr n = reinterpret_cast<CurPtr>(self->getChildrenFirstUnsafe()) +
                 (self->IsObject() ? 1 : 0);
      size_t step = self->IsObject() ? 2 : 1;
      for (size_t i = 0; i < self->Size(); ++i) {
        CurPtr cur = (n + i * step);
        atJsonPathImplCommon<ResPtr>(cur, path, index + 1, res);
      }
      return true;
    }

    if (path[index].is_key()) {
      if (!self->IsObject()) {
        return false;
      }
      auto m = self->FindMember(path[index].key());
      if (m != self->MemberEnd()) {
        auto* child =
            reinterpret_cast<std::remove_pointer_t<ResPtr>*>(&m->value);
        return atJsonPathImplCommon<ResPtr>(child, path, index + 1, res);
      }
      return false;
    }

    if (path[index].is_index()) {
      if (!self->IsArray()) {
        return false;
      }

      // index maybe negative
      int64_t idx = path[index].index();
      if (idx < 0) {
        idx = self->Size() + idx;
      }

      if (idx >= int64_t(self->Size()) || idx < 0) {
        return false;
      }
      auto& child_ref = self->findValueImpl(size_t(idx));
      auto* child =
          reinterpret_cast<std::remove_pointer_t<ResPtr>*>(&child_ref);
      return atJsonPathImplCommon<ResPtr>(child, path, index + 1, res);
    }
    return false;
  }

  DNode& memberReserveImpl(size_t new_cap, Allocator& alloc) {
    if (new_cap > this->Capacity()) {
      void* old_ptr = children();
      size_t old_cap = this->Capacity();
      void* mem =
          containerRealloc<MemberNode>(old_ptr, old_cap, new_cap, alloc);
      if (sonic_likely(mem != nullptr)) {
        setChildren(mem);
        if (old_cap == 0) {
          setMap(nullptr);  // Set map as nullptr when first alloc memory.
        }
      }
    }
    return *this;
  }

  MemberIterator memberBeginImpl() noexcept {
    return MemberIterator(getObjChildrenFirst());
  }

  ConstMemberIterator cmemberBeginImpl() const noexcept {
    return ConstMemberIterator(getObjChildrenFirst());
  }

  MemberIterator memberEndImpl() noexcept {
    return MemberIterator(getObjChildrenFirst()) + this->Size();
  }

  ConstMemberIterator cmemberEndImpl() const noexcept {
    return ConstMemberIterator(getObjChildrenFirst()) + this->Size();
  }

  MemberIterator memberBeginUnsafe() const {
    sonic_assert(this->IsObject());
    return (MemberNode*)getObjChildrenFirstUnsafe();
  }

  MemberIterator memberEndUnsafe() const {
    sonic_assert(this->IsObject());
    return (MemberNode*)getObjChildrenFirstUnsafe() + this->Size();
  }

  template <typename T>
  sonic_force_inline void* containerMalloc(size_t cap, Allocator& alloc) {
    size_t alloc_size = cap * sizeof(T) + sizeof(MetaNode);
    void* mem = alloc.Malloc(alloc_size);
    if (sonic_likely(mem != nullptr)) {
      new (static_cast<MetaNode*>(mem)) MetaNode(cap);
    }
    return mem;
  }

  template <typename T>
  sonic_force_inline void* containerRealloc(void* old_ptr, size_t old_cap,
                                            size_t new_cap, Allocator& alloc) {
    size_t old_size = old_cap * sizeof(T) + sizeof(MetaNode);
    size_t new_size = new_cap * sizeof(T) + sizeof(MetaNode);
    void* mem = alloc.Realloc(old_ptr, old_size, new_size);
    if (sonic_likely(mem != nullptr)) {
      static_cast<MetaNode*>(mem)->SetMetaCap(new_cap);
    }
    return mem;
  }

  sonic_force_inline void* children() const {
    sonic_assert(this->IsContainer());
    return this->a.next.children;
  }

  sonic_force_inline MetaNode* meta() const {
    sonic_assert(this->IsContainer());
    return (MetaNode*)(this->a.next.children);
  }

  sonic_force_inline DNode* getArrChildrenFirst() const {
    sonic_assert(this->IsArray());
    if (nullptr == children()) {
      return nullptr;
    }
    return (DNode*)((char*)this->a.next.children +
                    sizeof(MetaNode) / sizeof(char));
  }

  sonic_force_inline DNode* getArrChildrenFirstUnsafe() const {
    sonic_assert(this->IsArray());
    return (DNode*)((char*)this->a.next.children +
                    sizeof(MetaNode) / sizeof(char));
  }

  sonic_force_inline DNode* getChildrenFirstUnsafe() const {
    return (DNode*)((char*)this->a.next.children +
                    sizeof(MetaNode) / sizeof(char));
  }

  sonic_force_inline DNode* getObjChildrenFirst() const {
    sonic_assert(this->IsObject());
    if (nullptr == children()) {
      return nullptr;
    }
    return (DNode*)((char*)this->a.next.children +
                    sizeof(MetaNode) / sizeof(char));
  }

  sonic_force_inline DNode* getObjChildrenFirstUnsafe() const {
    sonic_assert(this->IsObject());
    return (DNode*)((char*)this->a.next.children +
                    sizeof(MetaNode) / sizeof(char));
  }

  sonic_force_inline void setChildren(void* new_child) {
    sonic_assert(this->IsContainer());
    this->o.next.children = new_child;
    return;
  }

  sonic_force_inline void setCapacity(size_t new_cap) {
    sonic_assert(this->IsContainer());
    sonic_assert(this->o.next.children != nullptr);
    // first node is meta node
    ((MetaNode*)(this->o.next.children))->cap = new_cap;
  }

  sonic_force_inline void setMap(map_type* new_map) {
    sonic_assert(this->IsObject());
    sonic_assert(this->o.next.children != nullptr);
    ((MetaNode*)(this->o.next.children))->map = new_map;
  }

  sonic_force_inline map_type* getMap() const {
    sonic_assert(this->IsObject());
    if (nullptr == children()) return nullptr;
    return ((MetaNode*)(this->o.next.children))->map;
  }

  sonic_force_inline map_type* getMapUnsafe() const {
    sonic_assert(this->IsObject());
    return ((MetaNode*)(this->o.next.children))->map;
  }

  sonic_force_inline MemberIterator findFromMap(StringView key) const {
    auto it = getMap()->find(MSType(key.data(), key.size()));
    if (it != getMap()->end()) {
      return memberBeginUnsafe() + it->second;
    }
    return memberEndUnsafe();
  }

  sonic_force_inline MemberIterator findMemberImpl(StringView key) const {
    if (nullptr != getMap()) {
      return findFromMap(key);
    }
    auto it = this->MemberBegin();
    for (auto e = this->MemberEnd(); it != e; ++it) {
      if (it->name.GetStringView() == key) {
        break;
      }
    }
    return const_cast<MemberIterator>(it);
  }

  sonic_force_inline MemberIterator findMemberImpl(const char* key,
                                                   size_t len) const {
    /**************************************************
     * Only calling internal memcmp when static dispatch.
     * Dynamic dispatch will have indirect call.
     **************************************************/
#if defined(SONIC_STATIC_DISPATCH)
    if (nullptr != getMap()) {
      return findFromMap(StringView(key, len));
    }
    auto it = this->MemberBegin();
    for (auto e = this->MemberEnd(); it != e; ++it) {
      auto name_sv = it->name.GetStringView();
      if (name_sv.size() == len &&
          internal::InlinedMemcmpEq(name_sv.data(), key, len)) {
        break;
      }
    }
    return const_cast<MemberIterator>(it);
#else
    return findMemberImpl(StringView(key, len));
#endif
  }

  sonic_force_inline DNode& findValueImpl(StringView key) const noexcept {
    auto m = findMemberImpl(key);
    if (m != this->MemberEnd()) {
      return m->value;
    }
    static DNode tmp{};
    tmp.SetNull();
    return tmp;
  }

  DNode& findValueImpl(size_t idx) const noexcept {
    return *(getArrChildrenFirst() + idx);
  }

  MemberIterator addMemberImpl(StringView key, DNode& value, Allocator& alloc,
                               bool copyKey) {
    constexpr size_t k_default_obj_cap = 16;
    size_t count = this->Size();
    if (count >= this->Capacity()) {
      if (this->Capacity() == 0) {
        void* mem = containerMalloc<MemberNode>(k_default_obj_cap, alloc);
        if (sonic_unlikely(mem == nullptr)) return this->MemberEnd();
        setChildren(mem);
      } else {
        size_t cap = this->Capacity();
        cap += (cap + 1) / 2;  // grow by factor 1.5
        void* old_ptr = children();
        void* mem =
            containerRealloc<MemberNode>(old_ptr, this->Capacity(), cap, alloc);
        if (sonic_unlikely(mem == nullptr)) return this->MemberEnd();
        setChildren(mem);
      }
    }

    // add member to the last pos
    DNode name;
    if (copyKey) {
      name.SetString(key, alloc);
      if (sonic_unlikely(name.IsNull())) return this->MemberEnd();
    } else {
      name.SetString(key);
    }
    DNode* last = this->getObjChildrenFirst() + count * 2;
    last->rawAssign(name);         // MemberEnd()->name
    (last + 1)->rawAssign(value);  // MemberEnd()->value
    this->addLength(1);

    // maintain map
    if (nullptr != getMap()) {
      // If key exists, it will be still keeped in vector but replaced in map.
      getMap()->emplace(std::make_pair(last->GetStringView(), count));
    }
    return (MemberIterator)last;
  }

  sonic_force_inline bool removeMemberImpl(StringView key) {
    MemberIterator m;
    if (nullptr == children()) {
      goto not_find;
    }
    if (getMapUnsafe()) {
      auto it = getMapUnsafe()->find(MSType(key.data(), key.size()));
      if (it != getMapUnsafe()->end()) {
        m = memberBeginUnsafe() + it->second;
        getMapUnsafe()->erase(it);
        goto find;
      }

      goto not_find;
    } else {
      m = memberBeginUnsafe();
      for (; m != memberEndUnsafe(); ++m)  // {
        if (m->name.GetStringView() == key) goto find;

      goto not_find;
    }
  find : {
    MemberIterator m_tail = memberBeginUnsafe() + (this->Size() - 1);
    // TODO: destroy() then memcpy.
    if (m != m_tail) {
      DNode* m_name = (DNode*)(&(m->name));
      DNode* tail_name = (DNode*)(&(m_tail->name));
      *m_name = std::move(*tail_name);
      m->value = std::move(m_tail->value);
      // maintain map
      map_type* map = getMap();
      if (map) {
        size_t pos = m - memberBeginUnsafe();
        // erase tail
        auto range =
            map->equal_range(m->name.GetStringView());  // already moved.
        for (auto i = range.first; i != range.second; ++i) {
          if (i->second == this->Size() - 1) {
            map->erase(i);
            break;  // only one erase.
          }
        }
        map->emplace(std::make_pair(m->name.GetStringView(), pos));
      }
    } else {
      m->name.~DNode();
      m->value.~DNode();
    }

    this->subLength(1);
    return true;
  }
  not_find:
    return false;
  }

  MemberIterator eraseMemberImpl(MemberIterator first, MemberIterator last) {
    // Destroy map before removing members.
    DestroyMap();
    size_t size = this->Size();
    MemberIterator end = this->MemberEnd();
    if (size_t(last - first) >= size) {
      destroy();
      setChildren(nullptr);
      this->subLength(size);
      return this->MemberEnd();
    }
    for (MemberIterator it = first; it != last; ++it) {
      it->name.~DNode();
      it->value.~DNode();
    }
    if (first != last || last != end) {
      std::memmove(static_cast<void*>(&(*first)), static_cast<void*>(&(*last)),
                   sizeof(MemberNode) * (end - last));
    }
    this->subLength(last - first);
    return first;
  }

  DNode& pushBackImpl(DNode& value, Allocator& alloc) {
    constexpr size_t k_default_array_cap = 16;
    sonic_assert(this->IsArray());
    // reserve capacity
    size_t cap = this->Capacity();
    if (this->Size() >= cap) {
      size_t new_cap = cap ? cap + (cap + 1) / 2 : k_default_array_cap;
      void* old_ptr = this->a.next.children;
      void* new_ptr = containerRealloc<DNode>(old_ptr, cap, new_cap, alloc);
      if (sonic_unlikely(new_ptr == nullptr)) return *this;
      this->a.next.children = new_ptr;
    }
    // add value to the last pos
    DNode& last = *(this->End());
    last.rawAssign(value);
    this->addLength(1);
    return *this;
  }

  ValueIterator eraseImpl(ValueIterator start, ValueIterator end) {
    sonic_assert(this->IsArray());
    sonic_assert(start <= end);
    sonic_assert(start >= this->Begin());
    sonic_assert(end <= this->End());

    ValueIterator pos = this->Begin() + (start - this->Begin());
    for (ValueIterator it = pos; it != end; ++it) it->~DNode();
    std::memmove(static_cast<void*>(pos), end,
                 (this->End() - end) * sizeof(DNode));
    this->subLength(end - start);
    return start;
  }

  template <SerializeFlags serializeFlags = SerializeFlags::kSerializeDefault>
  SonicError serializeImpl(WriteBuffer& wb) const {
    return internal::SerializeImpl<serializeFlags>(this, wb);
  }

  sonic_force_inline DNode* nextImpl() { return this + 1; }

  sonic_force_inline const DNode* cnextImpl() const { return this + 1; }

  // delete DNode's children or copied string
  void destroy() {
    if (!Allocator::kNeedFree) {
      return;
    }

    // Free owned string buffers for Raw / NumStr.
    // Note: We use the extra ownership bit in the 8-bit type info
    // (kOwnedStringMask) while keeping GetType() stable (it masks by
    // kSubTypeMask).
    const uint8_t info = static_cast<uint8_t>(this->sv.len & kInfoMask);
    if ((info & kOwnedStringMask) != 0) {
      if (this->getBasicType() == kRaw || this->GetType() == kNumStr) {
        Allocator::Free((void*)this->sv.p);
        return;
      }
    }

    switch (this->GetType()) {
      case kObject: {
        if (children()) {
          DNode* node = getObjChildrenFirstUnsafe();
          DNode* e = node + this->Size() * 2;
          for (; node < e; node += 2) {
            node->destroy();
            (node + 1)->destroy();
          }
          static_cast<MetaNode*>(children())->~MetaNode();
        }
        Allocator::Free(children());
        break;
      }
      case kArray: {
        if (children()) {
          for (auto it = this->Begin(), e = this->End(); it != e; ++it) {
            it->destroy();
          }
          Allocator::Free(children());
        }
        break;
      }
      case kStringFree:
        Allocator::Free((void*)(this->sv.p));
        break;
      default:
        break;
    }
  }

  sonic_force_inline void rawAssign(DNode& rhs) {
    this->data = rhs.data;
    rhs.setType(kNull);
  }

  DNode& clearImpl() {
    this->destroy();
    this->setLength(0);
    setChildren(nullptr);
    return *this;
  }
  sonic_force_inline uint64_t getTypeAndLen() const { return this->sv.len; }
};

using Node = DNode<SONIC_DEFAULT_ALLOCATOR>;

template <typename Allocator>
struct NodeTraits<DNode<Allocator>> {
  using alloc_type = Allocator;
  using NodeType = DNode<Allocator>;
  using MemberNode = MemberNodeT<NodeType>;
  using MemberIterator = MemberNode*;
  using ConstMemberIterator = const MemberNode*;
  using ValueIterator = NodeType*;
  using ConstValueIterator = const NodeType*;
};

}  // namespace sonic_json
