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

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "sonic/dom/dynamicnode.h"
#include "sonic/dom/generic_document.h"

namespace {

using namespace sonic_json;

void TestParseSigned(int64_t num, const std::string& input) {
  Document doc;
  doc.Parse(input.data(), input.size());
  EXPECT_FALSE(doc.HasParseError()) << input;
  EXPECT_TRUE(doc.IsInt64()) << input;
  EXPECT_EQ(num, doc.GetInt64()) << input;
}

void TestParseUnsigned(uint64_t num, const std::string& input) {
  Document doc;
  doc.Parse(input.data(), input.size());
  EXPECT_FALSE(doc.HasParseError()) << input;
  EXPECT_TRUE(doc.IsUint64()) << input;
  EXPECT_EQ(num, doc.GetUint64()) << input;
}

void TestParseDouble(double num, const std::string& input) {
  {
    Document doc;
    doc.Parse(input.data(), input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    EXPECT_TRUE(doc.IsDouble()) << input;
    EXPECT_DOUBLE_EQ(num, doc.GetDouble()) << input;
  }
  // test native atof
  { EXPECT_DOUBLE_EQ(num, internal::AtofNative(input.data(), input.size())); }
}

void testStringNumberNode(const std::string& expect, Node& node) {
  EXPECT_TRUE(node.IsStringNumber()) << expect;
  EXPECT_EQ(expect, node.GetStringView()) << expect;
  EXPECT_EQ(expect, node.Dump()) << expect;
}

void TestStringNumber(const std::string& expect, const std::string& input) {
  auto doc_ptr = std::make_unique<Document>();
  doc_ptr->Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                        input.size());
  EXPECT_FALSE(doc_ptr->HasParseError()) << input;
  testStringNumberNode(expect, *doc_ptr);

  // test copy
  MemoryPoolAllocator<> a;
  Node copied(*doc_ptr, a);
  doc_ptr.reset();
  testStringNumberNode(expect, copied);

  // test set
  Node n;
  n.SetStringNumber(input);
  testStringNumberNode(expect, n);

  // test set with copy
  n.SetStringNumber(std::string(input), a);
  testStringNumberNode(expect, n);
}

void TestParseError(const std::string& input, size_t off, SonicError err) {
  Document doc;
  doc.Parse(input.data(), input.size());
  EXPECT_TRUE(doc.HasParseError()) << input;
  EXPECT_EQ(doc.GetParseError(), err) << input;
  // TODO: test offset
  (void)(off);
}

void TestParseInf(size_t off, const std::string& input) {
  TestParseError(input, off, kParseErrorInfinity);
}

void TestParseInval(size_t off, const std::string& input) {
  TestParseError(input, off, kParseErrorInvalidChar);
}

TEST(ParserTest, ParseNumber) {
  TestParseUnsigned(0ULL, "0");
  TestParseUnsigned(123ULL, "123");
  TestParseUnsigned(9223372036854775807ULL,
                    "9223372036854775807");  // LLONG_MAX
  TestParseUnsigned(18446744073709551615ULL,
                    "18446744073709551615");  // ULLONG_MAX

  TestParseSigned(-1LL, "-1");
  TestParseSigned(-123LL, "-123");
  TestParseSigned(-9223372036854775808ULL,
                  "-9223372036854775808");  // LLONG_MIN

  TestParseDouble(-0.0, "-0.0");
  TestParseDouble(0.0, "0.0");
  TestParseDouble(0.1, "0.1");
  TestParseDouble(0.01, "0.01");
  TestParseDouble(-0.001, "-0.001");
  TestParseDouble(1e-6, "0.000001");
  TestParseDouble(-1.0, "-1.0");
  TestParseDouble(1.0, "1.00");
  TestParseDouble(-1.0, "-1.000");
  TestParseDouble(-1.1, "-1.1");
  TestParseDouble(10.1, "10.1");
  TestParseDouble(1000.0001, "1000.0001");
  TestParseDouble(-123e0, "-123e0");
  TestParseDouble(-0.0e+0, "-0.0e+0");
  TestParseDouble(1.23e-99, "1.23e-99");
  TestParseDouble(5.70899e+45, "5.70899e+45");
  TestParseDouble(1.01412e+31, "1.01412e+31");
  TestParseDouble(35184372088832.00390625, "35184372088832.00390625");
  TestParseDouble(72057594037927935E0, "72057594037927935E0");
  TestParseDouble(0.12345678901234567, "0.12345678901234567");
  TestParseDouble(
      18446744073709551616.0,
      "18446744073709551616");  // ULLONG_MAX + 1, should overflow into double
  TestParseDouble(
      -9223372036854775809.0,
      "-9223372036854775809");  // LLONG_MIN - 1, should overflow into double
  TestParseDouble(0.0, "123e-100000");
  TestParseDouble(1234567890123456789012345.0, "1234567890123456789012345");
  TestParseDouble(-1234567890123456789012345.0, "-1234567890123456789012345");
  TestParseDouble(-1234567890123456789012345.0, "-1234567890123456789012345");
}

TEST(ParserTest, ContainerUnsignedIntegers) {
  Document doc;
  doc.Parse(R"({"a":0,"b":9,"c":10,"d":99,"e":100,"f":-1,"g":1.5,"h":42 })");
  ASSERT_FALSE(doc.HasParseError());
  EXPECT_EQ(doc["a"].GetUint64(), 0u);
  EXPECT_EQ(doc["b"].GetUint64(), 9u);
  EXPECT_EQ(doc["c"].GetUint64(), 10u);
  EXPECT_EQ(doc["d"].GetUint64(), 99u);
  EXPECT_EQ(doc["e"].GetUint64(), 100u);
  EXPECT_EQ(doc["f"].GetInt64(), -1);
  EXPECT_DOUBLE_EQ(doc["g"].GetDouble(), 1.5);
  EXPECT_EQ(doc["h"].GetUint64(), 42u);

  doc.Parse(
      "[1000000000000000,9999999999999999,100000000000000,"
      "10000000000000000,1000000000000000.5,1234567890123456]");
  ASSERT_FALSE(doc.HasParseError());
  ASSERT_EQ(doc.Size(), 6u);
  EXPECT_EQ(doc[0].GetUint64(), 1000000000000000ULL);
  EXPECT_EQ(doc[1].GetUint64(), 9999999999999999ULL);
  EXPECT_EQ(doc[2].GetUint64(), 100000000000000ULL);
  EXPECT_EQ(doc[3].GetUint64(), 10000000000000000ULL);
  EXPECT_DOUBLE_EQ(doc[4].GetDouble(), 1000000000000000.5);
  EXPECT_EQ(doc[5].GetUint64(), 1234567890123456ULL);

  for (const char* invalid :
       {R"({"a":01})", "[0123456789012345]", "[100000000000000a]",
        "[1234567890123456", R"({"a":99)"}) {
    doc.Parse(invalid);
    EXPECT_EQ(doc.GetParseError(), kParseErrorInvalidChar) << invalid;
  }
}

TEST(ParserTest, ContainerUnsignedIntegersAsRaw) {
  Document doc;
  doc.Parse<ParseFlags::kParseIntegerAsRaw>(
      R"({"short":42,"array":[1234567890123456]})");
  ASSERT_FALSE(doc.HasParseError());
  ASSERT_TRUE(doc["short"].IsRaw());
  EXPECT_EQ(doc["short"].GetRaw(), "42");
  ASSERT_TRUE(doc["array"][0].IsRaw());
  EXPECT_EQ(doc["array"][0].GetRaw(), "1234567890123456");
}

TEST(ParserTest, ParseIntegerAsRaw) {
  {
    Document doc;
    doc.Parse<ParseFlags::kParseIntegerAsRaw>("0", 1);
    ASSERT_FALSE(doc.HasParseError());
    EXPECT_TRUE(doc.IsRaw());
    EXPECT_EQ(doc.GetRaw(), "0");
  }
  {
    Document doc;
    doc.Parse<ParseFlags::kParseIntegerAsRaw>("-0", 2);
    ASSERT_FALSE(doc.HasParseError());
    EXPECT_TRUE(doc.IsRaw());
    EXPECT_EQ(doc.GetRaw(), "-0");
  }
  {
    Document doc;
    doc.Parse<ParseFlags::kParseIntegerAsRaw>("123", 3);
    ASSERT_FALSE(doc.HasParseError());
    EXPECT_TRUE(doc.IsRaw());
    EXPECT_EQ(doc.GetRaw(), "123");
  }
  {
    Document doc;
    doc.Parse<ParseFlags::kParseIntegerAsRaw>("-123", 4);
    ASSERT_FALSE(doc.HasParseError());
    EXPECT_TRUE(doc.IsRaw());
    EXPECT_EQ(doc.GetRaw(), "-123");
  }
  {
    // Scientific notation is not treated as integer.
    Document doc;
    doc.Parse<ParseFlags::kParseIntegerAsRaw>("0e+1", 4);
    ASSERT_FALSE(doc.HasParseError());
    EXPECT_TRUE(doc.IsDouble());
    EXPECT_DOUBLE_EQ(doc.GetDouble(), 0.0);
  }
}

TEST(ParserTest, AllowUnescapedControlChars) {
  std::string s = "\"";
  s.push_back('\t');
  s += "\"";

  {
    Document doc;
    doc.Parse(s.data(), s.size());
    EXPECT_TRUE(doc.HasParseError());
  }

  {
    Document doc;
    doc.Parse<ParseFlags::kParseAllowUnescapedControlChars>(s.data(), s.size());
    ASSERT_FALSE(doc.HasParseError());
    ASSERT_TRUE(doc.IsString());
    auto sv = doc.GetStringView();
    ASSERT_EQ(sv.size(), 1U);
    EXPECT_EQ(sv[0], '\t');
  }
}

void ParseFloatInFiles() {
  std::vector<std::string> files = {"./testdata/num/float-1.txt",
                                    "./testdata/num/float-8.txt"};

  for (auto& f : files) {
    std::ifstream is(f);
    if (is.is_open()) {
      std::string number;
      while (std::getline(is, number)) {
        if (number.size() > 0 && number[0] != '#' && number[0] != '\n' &&
            number[0] != '\t' && number[0] != '\b') {
          double df = std::atof(number.c_str());
          TestParseDouble(df, number.c_str());
        }
      }
    } else {
      std::cout << "Error open files: " << f << std::endl;
    }
    is.close();
  }
}

TEST(ParserTest, ParseTestData) { ParseFloatInFiles(); }

TEST(ParserTest, ParseFloatExponent) {
  // zeros
  TestParseDouble(0, "0e0");
  TestParseDouble(0, "0e+0");
  TestParseDouble(0, "0e-0");
  TestParseDouble(0, "-0e0");
  TestParseDouble(0, "-0e+0");
  TestParseDouble(0, "0.0e0");
  TestParseDouble(0, "0.0e0123");
  TestParseDouble(0, "-0.00e+0456");
  TestParseDouble(0, "-0e+456");

  // zero exponents
  TestParseDouble(1, "1e0");
  TestParseDouble(12, "12e-00");

  // basic
  TestParseDouble(-1.2, "-12e-1");
  TestParseDouble(123, "12.3e+1");
  TestParseDouble(1e23, "1e23");
  TestParseDouble(1e-6, "1e-6");
  TestParseDouble(-2e-6, "-2e-6");
  TestParseDouble(-2e10, "-2.0E+10");
  TestParseDouble(1.2345e41, "12345E37");
  TestParseDouble(-1.2345e41, "-12345E37");
  TestParseDouble(-1.2345e100, "-1.2345E100");
  TestParseDouble(-1.2345e-100, "-1.2345E-100");
}

TEST(ParserTest, LargeExponent) {
  TestParseDouble(0, "0e+12345678");
  TestParseDouble(0, "-0e+12345678");

  TestParseDouble(0, "1e-12345678");
  TestParseDouble(0, "-1e-12345678");

  TestParseDouble(1.7976931348623157e308, "1.7976931348623157e+308");
  TestParseDouble(-1.7976931348623157e308, "-1.7976931348623157e+308");
  TestParseDouble(4.630813248087435e+307, "4.630813248087435e+307");
}

TEST(ParserTest, LongMantissa) {
  TestParseDouble(22.22222222222222,
                  ("22.22" + std::string(4000, '2')).c_str());
  TestParseDouble(22.22222222222222, "22.22222222222222");
  TestParseDouble(22.22222222222223, "22.22222222222223");
}

TEST(ParserTest, RoundUp) {
  TestParseDouble(1, "1.00000000000000011102230246251565404236316680908203125");
  TestParseDouble(1, "1.00000000000000011102230246251565404236316680908203124");

  TestParseDouble(1.0000000000000002,
                  "1.00000000000000011102230246251565404236316680908203126");
  TestParseDouble(1.0000000000000002,
                  ("1.00000000000000011102230246251565404236316680908203125" +
                   std::string(10000, '0') + "1")
                      .c_str());

  TestParseDouble(1.0000000000000004,
                  "1.00000000000000033306690738754696212708950042724609375");

  TestParseDouble(1.0905441441816093e+30, "1090544144181609348671888949248");
  TestParseDouble(1.0905441441816094e+30, "1090544144181609348835077142190");
}

void TestParseDoubleBits(double num, const std::string& input) {
  {
    Document doc;
    doc.Parse(input.data(), input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    EXPECT_TRUE(doc.IsDouble()) << input;
    uint64_t expect_bits, actual_bits;
    static_assert(sizeof(double) == sizeof(uint64_t));
    memcpy(&expect_bits, &num, sizeof(double));
    double a = doc.GetDouble();
    memcpy(&actual_bits, &a, sizeof(double));
    EXPECT_EQ(expect_bits, actual_bits) << input;
  }
  {
    uint64_t expect_bits, actual_bits;
    memcpy(&expect_bits, &num, sizeof(double));
    double a = internal::AtofNative(input.data(), input.size());
    memcpy(&actual_bits, &a, sizeof(double));
    EXPECT_EQ(expect_bits, actual_bits) << input;
  }
}

TEST(ParserTest, LongMantissaWithExponent) {
  // Integers longer than 19 digits are truncated to 19 digits on the slow
  // path. When an explicit exponent follows, the truncated mantissa must not
  // be treated as exact by the fast path; otherwise the result is off by
  // 1 ULP. EXPECT_DOUBLE_EQ tolerates a 4-ULP difference, so compare bits.
  TestParseDoubleBits(-3.2707769411490447e+19, "-32707769411490445312e0");
  TestParseDoubleBits(1.9794616963580959e+20, "19794616963580957495e+1");
  TestParseDoubleBits(2.6453884816999669e+36,
                      "264538848169996678698051993472e+7");
  TestParseDoubleBits(
      8.3368019727581649e+58,
      "833680197275816431386138346101649404102522117776285986458397e-1");
  TestParseDoubleBits(-2.637588794821583e+26, "-26375887948215827999E+7");
  TestParseDoubleBits(
      1.2147161201801101e+61,
      "121471612018011001563790188522981306789313383875185792679411e+2");
  TestParseDoubleBits(
      -5.0707170799712052e-250,
      "-507071707997120489163576838330990277669096644300656345458938E-309");
}

TEST(ParserTest, ParseInvalidNumber) {
  TestParseInf(7, "1e+9999");
  TestParseInf(26, "-1234567890123456789e+9999");
  TestParseInf(26, "-1234567890123456789e+9999.");

  TestParseInval(0, "+");
  TestParseInval(0, "+0");  // +0 is not allowed in JSON RFC
  TestParseInval(0, "e");
  TestParseInval(0, "E");
  TestParseInval(0, ".");
  TestParseInval(1, "-");
  TestParseInval(1, "00");
  TestParseInval(1, "01");
  TestParseInval(2, "-01");
  TestParseInval(2, "0.");
  TestParseInval(1, "0-");
  TestParseInval(2, "0e");
  TestParseInval(3, "0e-");
  TestParseInval(5, "0.0e+");
  TestParseInval(4, "1.0e");
  TestParseInval(6, "-1.0e+");
  TestParseInval(6, "-1.0e-");
  TestParseInval(8, "-1234567x");
  TestParseInval(9, "-123456.7x");
  TestParseInval(8, "-1234567.");
  TestParseInval(
      8, "1234567 123");  // Only support parse single JSON value one time
}

TEST(ParserTest, ParseStringNumber) {
  TestStringNumber("-9223372036854775809", "-9223372036854775809");
  TestStringNumber("18446744073709551616", "18446744073709551616");
  TestStringNumber("1e309", "1e309");
  TestStringNumber("-1e309", "-1e309");
}

TEST(ParserTest, ParseOverflowNumAsNumStr_NormalFloatStaysDouble) {
  {
    Document doc;
    std::string input = "1.5";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsDouble()) << input;
    EXPECT_DOUBLE_EQ(1.5, doc.GetDouble()) << input;
  }

  {
    Document doc;
    std::string input = "1.0";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsDouble()) << input;
    EXPECT_DOUBLE_EQ(1.0, doc.GetDouble()) << input;
  }

  {
    Document doc;
    std::string input = "0.1";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsDouble()) << input;
    EXPECT_DOUBLE_EQ(0.1, doc.GetDouble()) << input;
  }

  {
    Document doc;
    std::string input = "1e2";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsDouble()) << input;
    EXPECT_DOUBLE_EQ(100.0, doc.GetDouble()) << input;
  }
}

TEST(ParserTest, ParseOverflowNumAsNumStr_InRangeIntegerKeepsType) {
  {
    Document doc;
    std::string input = "42";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsInt64()) << input;
    EXPECT_EQ(42, doc.GetInt64()) << input;
  }

  {
    Document doc;
    std::string input = "-42";
    doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(),
                                                     input.size());
    EXPECT_FALSE(doc.HasParseError()) << input;
    ASSERT_TRUE(doc.IsInt64()) << input;
    EXPECT_EQ(-42, doc.GetInt64()) << input;
  }
}

TEST(ParserTest, ParseNumAsStrUsesLegacyPolicy) {
  const std::vector<std::string> string_numbers = {
      "1.5", "1e10", "18446744073709551616", "1e400"};

  for (const auto& input : string_numbers) {
    SCOPED_TRACE(input);
    Document doc;
    doc.Parse<ParseFlags::kParseFloatAndOverflowNumAsNumStr>(input.data(),
                                                             input.size());
    ASSERT_FALSE(doc.HasParseError());
    ASSERT_TRUE(doc.IsStringNumber());
    EXPECT_EQ(doc.GetStringView(), input);
    EXPECT_EQ(doc.Dump(), input);
  }

  {
    Document doc;
    doc.Parse<ParseFlags::kParseFloatAndOverflowNumAsNumStr>("42");
    ASSERT_FALSE(doc.HasParseError());
    ASSERT_TRUE(doc.IsUint64());
    EXPECT_EQ(doc.GetUint64(), 42U);
  }

  {
    Document doc;
    doc.Parse<ParseFlags::kParseFloatAndOverflowNumAsNumStr>("-42");
    ASSERT_FALSE(doc.HasParseError());
    ASSERT_TRUE(doc.IsInt64());
    EXPECT_EQ(doc.GetInt64(), -42);
  }
}

TEST(ParserTest, ParseStringNumber_ZeroExponentStaysDouble) {
  Document doc;
  std::string input = "0e+123";
  doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(), input.size());
  EXPECT_FALSE(doc.HasParseError()) << input;
  EXPECT_TRUE(doc.IsDouble()) << input;
  EXPECT_DOUBLE_EQ(0.0, doc.GetDouble()) << input;
}

TEST(ParserTest, ParseStringNumber_Uint64KeepsType) {
  Document doc;
  std::string input = "18446744073709551615";  // ULLONG_MAX
  doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(), input.size());
  EXPECT_FALSE(doc.HasParseError()) << input;
  EXPECT_TRUE(doc.IsUint64()) << input;
  EXPECT_EQ(18446744073709551615ULL, doc.GetUint64()) << input;
  EXPECT_EQ(input, doc.Dump()) << input;
}

TEST(ParserTest, ParseStringNumber_Uint64OverflowBecomesNumStr) {
  Document doc;
  std::string input = "18446744073709551616";  // ULLONG_MAX + 1
  doc.Parse<ParseFlags::kParseOverflowNumAsNumStr>(input.data(), input.size());
  EXPECT_FALSE(doc.HasParseError()) << input;
  EXPECT_TRUE(doc.IsStringNumber()) << input;
  EXPECT_EQ(input, doc.GetStringView()) << input;
  EXPECT_EQ(input, doc.Dump()) << input;
}

TEST(ParserTest, LongMantissaAndExponentExactRounding) {
  auto check_bits = [](const std::string& num) {
    Document doc;
    doc.Parse(num);
    ASSERT_FALSE(doc.HasParseError()) << "failed to parse: " << num;
    ASSERT_TRUE(doc.IsDouble()) << "expected double for: " << num;

    char* end = nullptr;
    double ref = std::strtod(num.c_str(), &end);
    ASSERT_EQ(end, num.c_str() + num.size());

    double got = doc.GetDouble();
    uint64_t got_bits = 0;
    uint64_t ref_bits = 0;
    std::memcpy(&got_bits, &got, sizeof(got_bits));
    std::memcpy(&ref_bits, &ref, sizeof(ref_bits));
    EXPECT_EQ(got_bits, ref_bits) << "num=" << num;
  };

  // >19 integer digits followed by exponent without a decimal point:
  // truncated non-zero digits must mark trunc=1 to avoid 1-ULP error.
  check_bits("4513571237121303801707e54");
  check_bits("-4513571237121303801707e54");
  check_bits("-1511651952061554715487e-134");
  check_bits("-780878886302881463213626e243");
  check_bits("-883658796496391954266e-164");
  check_bits("-89313660545615348694359e209");

  // >DECIMAL_MAX_DNUM (800) integer digits must preserve decimal point offset.
  check_bits("1" + std::string(800, '0') + "e-800");
  check_bits("1" + std::string(1000, '0') + "e-1000");
  check_bits("1" + std::string(1000, '0') + ".0e-1000");
  check_bits("0." + std::string(1000, '0') + "1e1000");

  // Long all-zero fractional parts must not pass mantissa=0 to clz().
  check_bits("0.0000000000000000000000000");
  check_bits("-0.0000000000000000000000000");
  check_bits("0." + std::string(100, '0'));
}

}  // namespace
