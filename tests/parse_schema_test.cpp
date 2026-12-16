/*
 * Copyright 2023 ByteDance Inc.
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

#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "sonic/sonic.h"

namespace {

using namespace sonic_json;

void TestSuccess(const std::string schema, const std::string json,
                 const std::string expect) {
  Document doc;
  doc.Parse(schema);
  if (doc.HasParseError())
    FAIL() << "failed parsing schema: " << schema << std::endl
           << "failed start: " << schema.substr(doc.GetErrorOffset())
           << std::endl;

  doc.ParseSchema(json);

  if (doc.HasParseError())
    FAIL() << "failed parsing json: " << json << std::endl
           << "failed start: " << json.substr(doc.GetErrorOffset())
           << std::endl;

  Document expect_doc;
  expect_doc.Parse(expect);
  if (expect_doc.HasParseError())
    FAIL() << "failed parsing expect: " << expect << std::endl
           << "failed start: " << expect.substr(expect_doc.GetErrorOffset())
           << std::endl;

  EXPECT_TRUE(doc == expect_doc)
      << "doc: " << doc.Dump() << std::endl
      << "expect doc: " << expect_doc.Dump() << std::endl;
}

void TestFailed(const std::string schema, const std::string json) {
  Document doc;
  doc.Parse(schema);
  if (doc.HasParseError())
    FAIL() << "failed parsing schema: " << schema << std::endl;

  doc.ParseSchema(json);

  EXPECT_TRUE(doc.HasParseError())
      << "unexpected parsing json success: " << json << std::endl;
}

TEST(ParseSchema, SuccessBasic) {
  TestSuccess(
      R"({"true": null, "false": null, "null":null, "int": null, "double":null,
        "string": null, "object": null, "array": null
    })",
      R"({"true": true, "false": false, "null": null, "int": 1, "double": 1.0, "string": "string",
        "object": {
            "object": {},
            "array": []
        },
        "array": [{}, [], {"a":1}, [-1]]
    })",
      R"({"true": true, "false": false, "null": null, "int": 1, "double": 1.0, "string": "string",
        "object": {
            "object": {},
            "array": []
        },
        "array": [{}, [], {"a":1}, [-1]]
    })");
  TestSuccess(
      R"({"true": false, "false": true, "null": {}, "int": 2, "double":2.0,
        "string": "", "object": null, "array": []})",
      R"({"true": true, "false": false, "null": null, "int": 1, "double": 1.0, "string": "string",
        "object": {
            "object": {},
            "array": [{}, [], [{}, []], true, null, "str", 1, 1.0]
        },
        "array": [{}, [], [{}, []], true, null, "str", 1, 1.0]
    })",
      R"({"true": true, "false": false, "null": null, "int": 1, "double": 1.0, "string": "string",
        "object": {
            "object": {},
            "array": [{}, [], [{}, []], true, null, "str", 1, 1.0]
        },
        "array": [{}, [], [{}, []], true, null, "str", 1, 1.0]
    })");
  TestSuccess(
      R"({"true": null, "false": null, "null":null, "int": null, "double":null,
        "string": null, "object": null, "array": null})",
      R"([])", R"([])");
  TestSuccess(R"({"obj":{}})", R"({"obj":{"a":1}})", R"({"obj":{"a":1}})");
  TestSuccess(R"({"obj":{"a":2}})", R"({"obj":{"a":1, "b":1}})",
              R"({"obj":{"a":1}})");
  TestSuccess(
      R"({"bool2bool":true, "bool2int":1, "bool2dbl": 1.0, "bool2str": "str",
        "bool2null": null, "bool2obj": {}, "bool2arr": [],
        "int2bool":true, "int2int":1, "int2dbl": 1.0, "int2str": "str",
        "int2null": null, "int2obj": {}, "int2arr": [],
        "dbl2bool":true, "dbl2int":1, "dbl2dbl": 1.0, "dbl2str": "str",
        "dbl2null": null, "dbl2obj": {}, "dbl2arr": [],
        "str2bool":true, "str2int":1, "str2dbl": 1.0, "str2str": "str",
        "str2null": null, "str2obj": {}, "str2arr": [],
        "null2bool":true, "null2int":1, "null2dbl": 1.0, "null2str": "str",
        "null2null": null, "null2obj": {}, "null2arr": [],
        "obj2bool":true, "obj2int":1, "obj2dbl": 1.0, "obj2str": "str",
        "obj2null": null, "obj2obj": {}, "obj2arr": [],
        "arr2bool":true, "arr2int":1, "arr2dbl": 1.0, "arr2str": "str",
        "arr2null": null, "arr2obj": {}, "arr2arr": []
        })",
      R"({
       "bool2bool":false, "bool2int":false, "bool2dbl": false, "bool2str": false,
        "bool2null": false, "bool2obj": false, "bool2arr": false,
        "int2bool":2, "int2int":2, "int2dbl": 2, "int2str": 2,
        "int2null": 2, "int2obj": 2, "int2arr": 2,
        "dbl2bool":3.0, "dbl2int":3.0, "dbl2dbl": 3.0, "dbl2str": 3.0,
        "dbl2null": 3.0, "dbl2obj": 3.0, "dbl2arr": 3.0,
        "str2bool":"string", "str2int":"string", "str2dbl": "string", "str2str": "string",
        "str2null": "string", "str2obj": "string", "str2arr": "string",
        "null2bool":null, "null2int":null, "null2dbl": null, "null2str": null,
        "null2null": null, "null2obj": null, "null2arr": null,
        "obj2bool": {"a":1}, "obj2int":{"a":1}, "obj2dbl": {"a":1}, "obj2str":{"a":1},
        "obj2null": {"a":1}, "obj2obj": {"a":1}, "obj2arr": {"a":1},
        "arr2bool":[1], "arr2int":[1], "arr2dbl": [1], "arr2str": [1],
        "arr2null": [1], "arr2obj": [1], "arr2arr": [1]
    })",
      R"({
       "bool2bool":false, "bool2int":false, "bool2dbl": false, "bool2str": false,
        "bool2null": false, "bool2obj": false, "bool2arr": false,
        "int2bool":2, "int2int":2, "int2dbl": 2, "int2str": 2,
        "int2null": 2, "int2obj": 2, "int2arr": 2,
        "dbl2bool":3.0, "dbl2int":3.0, "dbl2dbl": 3.0, "dbl2str": 3.0,
        "dbl2null": 3.0, "dbl2obj": 3.0, "dbl2arr": 3.0,
        "str2bool":"string", "str2int":"string", "str2dbl": "string", "str2str": "string",
        "str2null": "string", "str2obj": "string", "str2arr": "string",
        "null2bool":null, "null2int":null, "null2dbl": null, "null2str": null,
        "null2null": null, "null2obj": null, "null2arr": null,
        "obj2bool": {"a":1}, "obj2int":{"a":1}, "obj2dbl": {"a":1}, "obj2str":{"a":1},
        "obj2null": {"a":1}, "obj2obj": {"a":1}, "obj2arr": {"a":1},
        "arr2bool":[1], "arr2int":[1], "arr2dbl": [1], "arr2str": [1],
        "arr2null": [1], "arr2obj": [1], "arr2arr": [1]
    })");
}

TEST(ParseSchema, FailedBasic) {
  TestFailed(R"(null)", R"(nul)");
  TestFailed(R"(null)", R"(fals)");
  TestFailed(R"(null)", R"(tru)");
  TestFailed(R"(null)", R"(1.2.3)");
  TestFailed(R"(null)", R"("string)");
  TestFailed(R"(null)", R"({"obj":})");
  TestFailed(R"(null)", R"([null,])");
}

TEST(ParseSchema, ParseOverflowNumAsNumStr) {
  std::string schema = R"({"val": 1})";
  std::string json = R"({"val": 18446744073709551616})";
  Document doc;
  doc.Parse(schema);
  doc.ParseSchema<ParseFlags::kParseOverflowNumAsNumStr>(json);
  EXPECT_FALSE(doc.HasParseError());
  EXPECT_TRUE(doc["val"].IsStringNumber());
  EXPECT_EQ(doc["val"].GetStringView(), "18446744073709551616");
}

TEST(ParseSchema, LeafObjectAndArrayStackBalance) {
  TestSuccess(
      R"({"a":{},"b":{"k1":{},"k2":{},"k3":{}},"c":{}})",
      R"({"a":{"x":1},"b":{"k1":{"p":1},"k2":{"q":2},"k3":{"r":3}},"c":{"y":4}})",
      R"({"a":{"x":1},"b":{"k1":{"p":1},"k2":{"q":2},"k3":{"r":3}},"c":{"y":4}})");
  TestSuccess(R"({"arr":[],"tail":0})",
              R"({"arr":[{"a":1},{"b":{"c":2}}],"tail":9})",
              R"({"arr":[{"a":1},{"b":{"c":2}}],"tail":9})");
  TestSuccess(R"({})", R"([{"x":1},{"y":2}])", R"([{"x":1},{"y":2}])");
}

TEST(ParseSchema, DuplicateKeysDoNotSkipLaterSchemaKeys) {
  TestSuccess(R"({"a": 0, "b": 0})", R"({"a": 1, "a": 2, "b": 3})",
              R"({"a": 2, "b": 3})");
  TestSuccess(R"({"a": 0, "b": 0})", R"({"a": 1, "b": 2, "a": 3})",
              R"({"a": 1, "b": 2})");
  TestSuccess(R"({"a": {"x": 0, "y": 0}, "b": 0})",
              R"({"a": {"x": 1, "x": 2, "y": 3}, "a": {"x": 4}, "b": 5})",
              R"({"a": {"x": 4, "y": 3}, "b": 5})");

  // Schema object with >64 keys degrades cleanly without bitmask shift UB.
  std::string wide_schema = "{";
  std::string wide_json = "{";
  std::string wide_expect = "{";
  for (int i = 0; i < 66; ++i) {
    if (i > 0) {
      wide_schema += ",";
      wide_json += ",";
      wide_expect += ",";
    }
    std::string k = "\"k" + std::to_string(i) + "\"";
    wide_schema += k + ":0";
    wide_json += k + ":" + std::to_string(i + 1);
    wide_expect += k + ":" + std::to_string(i + 1);
  }
  wide_json += ",\"extra\":999}";
  wide_schema += "}";
  wide_expect += "}";
  TestSuccess(wide_schema, wide_json, wide_expect);
}

TEST(ParseSchema, RepeatedParseSchemaWithSimpleAllocatorNoLeakOrUaf) {
  using SimpleDoc = GenericDocument<DNode<SimpleAllocator>>;
  SimpleDoc doc;
  doc.Parse(R"({"a": {}, "b": 0})");
  ASSERT_FALSE(doc.HasParseError());

  doc.ParseSchema(R"({"a": {"msg": "keep_alive_string"}, "b": 1})");
  ASSERT_FALSE(doc.HasParseError());

  doc.ParseSchema(R"({"b": 2})");
  ASSERT_FALSE(doc.HasParseError());

  EXPECT_EQ(doc["a"]["msg"].GetStringView(), "keep_alive_string");
  EXPECT_EQ(doc["b"].GetInt64(), 2);

  SimpleDoc moved(std::move(doc));
  EXPECT_EQ(moved["a"]["msg"].GetStringView(), "keep_alive_string");
  EXPECT_EQ(moved["b"].GetInt64(), 2);

  SimpleDoc overwrite_doc;
  overwrite_doc.Parse(R"({"s": "allocated", "o": {"k": "v"}, "arr": [1, 2]})");
  ASSERT_FALSE(overwrite_doc.HasParseError());
  overwrite_doc.ParseSchema(R"({"s": "replaced"})");
  ASSERT_FALSE(overwrite_doc.HasParseError());
  overwrite_doc.ParseSchema(
      R"({"s": {"nested": 1}, "o": [3, 4], "arr": {"x": 5}})");
  ASSERT_FALSE(overwrite_doc.HasParseError());
  EXPECT_EQ(overwrite_doc["s"]["nested"].GetInt64(), 1);
  EXPECT_EQ(overwrite_doc["o"][0].GetInt64(), 3);
  EXPECT_EQ(overwrite_doc["arr"]["x"].GetInt64(), 5);
}

}  // namespace
