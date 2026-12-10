/*
 * Copyright 2026 ByteDance Inc.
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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "sonic/sonic.h"

namespace {

using namespace sonic_json;

void CheckFloatVsStrtod(const char* ptr, size_t len, const Document& doc) {
  if (!doc.IsDouble()) return;
  // Trim leading/trailing JSON whitespace
  size_t b = 0;
  size_t e = len;
  while (b < e && (ptr[b] == ' ' || ptr[b] == '\t' || ptr[b] == '\n' ||
                   ptr[b] == '\r')) {
    ++b;
  }
  while (e > b && (ptr[e - 1] == ' ' || ptr[e - 1] == '\t' ||
                   ptr[e - 1] == '\n' || ptr[e - 1] == '\r')) {
    --e;
  }
  if (b >= e) return;
  std::string num(ptr + b, e - b);
  char* end = nullptr;
  double ref = std::strtod(num.c_str(), &end);
  if (end != num.c_str() + num.size() || !std::isfinite(ref)) return;

  double got = doc.GetDouble();
  uint64_t got_bits = 0;
  uint64_t ref_bits = 0;
  std::memcpy(&got_bits, &got, sizeof(got_bits));
  std::memcpy(&ref_bits, &ref, sizeof(ref_bits));
  if (got_bits != ref_bits) {
    std::fprintf(stderr,
                 "FLOAT MISMATCH vs strtod: num=%s sonic=%.17g (0x%llx) "
                 "strtod=%.17g (0x%llx)\n",
                 num.c_str(), got, static_cast<unsigned long long>(got_bits),
                 ref, static_cast<unsigned long long>(ref_bits));
    std::abort();
  }
}

void CheckOnDemandConsistency(const char* ptr, size_t len,
                              const Document& doc) {
  if (doc.IsObject()) {
    size_t checked = 0;
    for (auto it = doc.MemberBegin(); it != doc.MemberEnd() && checked < 4;
         ++it, ++checked) {
      std::string key(it->name.GetStringView().data(),
                      it->name.GetStringView().size());
      JsonPointer jp({key});
      Document od;
      od.ParseOnDemand(ptr, len, jp);
      if (od.HasParseError()) {
        std::fprintf(stderr, "OnDemand failed on valid key '%s' err=%d\n",
                     key.c_str(), static_cast<int>(od.GetParseError()));
        std::abort();
      }
      auto first = doc.FindMember(it->name.GetStringView());
      if (first != doc.MemberEnd() && !(od == first->value)) {
        std::fprintf(stderr, "OnDemand mismatch on key '%s'\n", key.c_str());
        std::abort();
      }
    }
  } else if (doc.IsArray() && doc.Size() > 0) {
    size_t idx = doc.Size() - 1;
    JsonPointer jp({static_cast<int>(idx)});
    Document od;
    od.ParseOnDemand(ptr, len, jp);
    if (od.HasParseError() || !(od == doc[idx])) {
      std::fprintf(stderr, "OnDemand array mismatch idx=%zu err=%d\n", idx,
                   static_cast<int>(od.GetParseError()));
      std::abort();
    }
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* input, size_t size) {
  const char* ptr = reinterpret_cast<const char*>(input);
  Document doc;
  doc.Parse(ptr, size);
  if (doc.HasParseError()) {
    // Also exercise ParseOnDemand on invalid inputs for memory safety.
    JsonPointer jp({"a", "b"});
    Document od;
    od.ParseOnDemand(ptr, size, jp);
    return 0;
  }

  // 1. Reflexivity and CopyFrom equality (covers duplicate keys).
  if (!(doc == doc)) {
    std::fprintf(stderr, "DOM reflexivity failed (doc != doc)\n");
    std::abort();
  }
  Document copy;
  copy.CopyFrom(doc, copy.GetAllocator());
  if (!(copy == doc) || !(doc == copy)) {
    std::fprintf(stderr, "DOM CopyFrom equality failed\n");
    std::abort();
  }

  // 2. Round-trip Parse(Serialize(doc)) == doc.
  WriteBuffer wb;
  doc.Serialize(wb);
  Document reparsed;
  reparsed.Parse(wb.ToString());
  if (reparsed.HasParseError() || !(reparsed == doc)) {
    std::fprintf(stderr, "Round-trip Parse(Serialize(doc)) failed!\n");
    std::abort();
  }

  // 3. Float bit-exact differential check against std::strtod.
  CheckFloatVsStrtod(ptr, size, doc);

  // 4. ParseOnDemand consistency check.
  CheckOnDemandConsistency(ptr, size, doc);
  return 0;
}
