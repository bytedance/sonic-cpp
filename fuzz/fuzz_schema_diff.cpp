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

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "sonic/sonic.h"

namespace {

using namespace sonic_json;

struct ByteCursor {
  const uint8_t* data;
  size_t size;
  size_t pos;

  uint8_t Next() {
    if (pos >= size) return 0;
    return data[pos++];
  }
  bool Empty() const { return pos >= size; }
};

struct JsonVal {
  enum Kind { Null, Bool, Int, Str, Arr, Obj } kind;
  bool b;
  int64_t i;
  std::string s;
  std::vector<JsonVal> arr;
  std::vector<std::pair<std::string, JsonVal>> obj;

  JsonVal() : kind(Null), b(false), i(0) {}

  std::string Dump() const {
    switch (kind) {
      case Null:
        return "null";
      case Bool:
        return b ? "true" : "false";
      case Int:
        return std::to_string(i);
      case Str:
        return "\"" + s + "\"";
      case Arr: {
        std::string out = "[";
        for (size_t k = 0; k < arr.size(); ++k) {
          if (k > 0) out += ",";
          out += arr[k].Dump();
        }
        return out + "]";
      }
      case Obj: {
        std::string out = "{";
        for (size_t k = 0; k < obj.size(); ++k) {
          if (k > 0) out += ",";
          out += "\"" + obj[k].first + "\":" + obj[k].second.Dump();
        }
        return out + "}";
      }
    }
    return "null";
  }
};

JsonVal ApplySchemaOracle(const JsonVal& schema, const JsonVal& input) {
  if (schema.kind == JsonVal::Obj && !schema.obj.empty() &&
      input.kind == JsonVal::Obj) {
    JsonVal res = schema;
    std::set<size_t> matched_indices;
    for (size_t j = 0; j < input.obj.size(); ++j) {
      if (schema.obj.size() <= 64 &&
          matched_indices.size() >= schema.obj.size()) {
        break;
      }
      for (size_t k = 0; k < res.obj.size(); ++k) {
        if (res.obj[k].first == input.obj[j].first) {
          matched_indices.insert(k);
          res.obj[k].second =
              ApplySchemaOracle(res.obj[k].second, input.obj[j].second);
          break;
        }
      }
    }
    return res;
  }
  return input;
}

JsonVal GenJson(ByteCursor& cur, int depth, bool allow_dup_keys) {
  static const char* kKeys[] = {"a", "b", "c", "d", "e"};
  JsonVal v;
  if (cur.Empty()) return v;
  int max_c = (depth <= 0) ? 4 : 6;
  uint8_t c = cur.Next() % static_cast<uint8_t>(max_c);
  switch (c) {
    case 0:
      v.kind = JsonVal::Null;
      break;
    case 1:
      v.kind = JsonVal::Bool;
      v.b = (cur.Next() & 1) != 0;
      break;
    case 2:
      v.kind = JsonVal::Int;
      v.i = static_cast<int64_t>(cur.Next() % 32) - 10;
      break;
    case 3:
      v.kind = JsonVal::Str;
      v.s.assign(1, static_cast<char>('x' + (cur.Next() % 4)));
      break;
    case 4: {
      v.kind = JsonVal::Arr;
      size_t n = cur.Next() % 4;
      for (size_t k = 0; k < n && !cur.Empty(); ++k) {
        v.arr.push_back(GenJson(cur, depth - 1, allow_dup_keys));
      }
      break;
    }
    case 5: {
      v.kind = JsonVal::Obj;
      size_t n = cur.Next() % 5;
      std::set<std::string> used;
      for (size_t k = 0; k < n && !cur.Empty(); ++k) {
        std::string key = kKeys[cur.Next() % 5];
        if (!allow_dup_keys && used.count(key) > 0) continue;
        used.insert(key);
        v.obj.push_back(
            std::make_pair(key, GenJson(cur, depth - 1, allow_dup_keys)));
      }
      break;
    }
  }
  return v;
}

JsonVal GenInputForSchema(ByteCursor& cur, const JsonVal& schema, int depth,
                          bool allow_dup_keys) {
  if (schema.kind == JsonVal::Obj && !schema.obj.empty() && !cur.Empty() &&
      (cur.Next() % 5 != 0)) {
    JsonVal v;
    v.kind = JsonVal::Obj;
    std::vector<std::string> pool;
    for (size_t k = 0; k < schema.obj.size(); ++k) {
      pool.push_back(schema.obj[k].first);
    }
    pool.push_back("z");
    size_t n = cur.Next() % (pool.size() + 2);
    std::set<std::string> used;
    for (size_t k = 0; k < n && !cur.Empty(); ++k) {
      std::string key = pool[cur.Next() % pool.size()];
      if (!allow_dup_keys && used.count(key) > 0) continue;
      used.insert(key);
      const JsonVal* sub = nullptr;
      for (size_t j = 0; j < schema.obj.size(); ++j) {
        if (schema.obj[j].first == key) {
          sub = &schema.obj[j].second;
          break;
        }
      }
      if (sub != nullptr) {
        v.obj.push_back(std::make_pair(
            key, GenInputForSchema(cur, *sub, depth - 1, allow_dup_keys)));
      } else {
        v.obj.push_back(std::make_pair(
            key, GenJson(cur, depth > 0 ? depth - 1 : 0, allow_dup_keys)));
      }
    }
    return v;
  }
  return GenJson(cur, depth > 0 ? depth : 0, allow_dup_keys);
}

template <typename DocType>
void RunStructuredDifferential(ByteCursor& cur, bool allow_dup, bool twice) {
  JsonVal schema = GenJson(cur, 3, false);
  JsonVal input1 = GenInputForSchema(cur, schema, 3, allow_dup);
  JsonVal expect = ApplySchemaOracle(schema, input1);

  std::string s_str = schema.Dump();
  std::string j1_str = input1.Dump();

  DocType doc;
  doc.Parse(s_str);
  if (doc.HasParseError()) std::abort();

  doc.ParseSchema(j1_str);
  if (doc.HasParseError()) {
    std::fprintf(stderr, "ParseSchema error=%d schema=%s json=%s\n",
                 static_cast<int>(doc.GetParseError()), s_str.c_str(),
                 j1_str.c_str());
    std::abort();
  }

  if (twice && !cur.Empty()) {
    JsonVal input2 = GenInputForSchema(cur, expect, 2, allow_dup);
    expect = ApplySchemaOracle(expect, input2);
    std::string j2_str = input2.Dump();
    doc.ParseSchema(j2_str);
    if (doc.HasParseError()) {
      std::fprintf(stderr, "2nd ParseSchema error=%d json=%s\n",
                   static_cast<int>(doc.GetParseError()), j2_str.c_str());
      std::abort();
    }
  }

  DocType expect_doc;
  expect_doc.Parse(expect.Dump());
  if (expect_doc.HasParseError() || !(doc == expect_doc)) {
    WriteBuffer w_act;
    WriteBuffer w_exp;
    doc.Serialize(w_act);
    expect_doc.Serialize(w_exp);
    std::fprintf(stderr,
                 "ParseSchema differential mismatch!\n"
                 "  schema: %s\n  input1: %s\n  actual: %s\n  expect: %s\n",
                 s_str.c_str(), j1_str.c_str(), w_act.ToString(),
                 w_exp.ToString());
    std::abort();
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 3) return 0;
  uint8_t mode = data[0];
  ByteCursor cur{data + 1, size - 1, 0};

  if ((mode & 3) == 0) {
    // Raw malformed/arbitrary bytes into ParseSchema (memory safety)
    static const char* kRawSchemas[] = {
        R"({"a":{},"b":{"k1":0,"k2":{}},"c":[]})", R"({})", R"([])", R"(null)"};
    Document doc;
    doc.Parse(kRawSchemas[(mode >> 2) & 3]);
    doc.ParseSchema(reinterpret_cast<const char*>(data + 1), size - 1);
    if (!doc.HasParseError()) {
      WriteBuffer wb;
      doc.Serialize(wb);
    }
    return 0;
  }

  bool allow_dup = (mode & 4) != 0;
  bool twice = (mode & 8) != 0;
  if ((mode & 16) != 0) {
    RunStructuredDifferential<GenericDocument<DNode<SimpleAllocator>>>(
        cur, allow_dup, twice);
  } else {
    RunStructuredDifferential<Document>(cur, allow_dup, twice);
  }
  return 0;
}
