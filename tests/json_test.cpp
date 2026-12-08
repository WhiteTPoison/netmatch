// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include <cstdint>
#include <string>

#include "netmatch/json.h"

#include "test.h"

namespace json = netmatch::json;
using json::Parse;
using json::Serialize;
using json::Value;

NM_TEST(JsonParsesScalarsAndContainers)
{
  const auto r = Parse(R"({"a":1,"b":[true,false,null],"c":"x","d":-2.5e2,"e":{}})");
  REQUIRE(r.ok());
  CHECK_EQ(json::AsNumber(*json::Find(r.value, "a")), 1.0);
  const json::Array& b = json::AsArray(*json::Find(r.value, "b"));
  REQUIRE(b.size() == 3);
  CHECK(json::AsBool(b[0]));
  CHECK(!json::AsBool(b[1], true));
  CHECK(json::IsNull(b[2]));
  CHECK_EQ(json::AsString(*json::Find(r.value, "c")), std::string("x"));
  CHECK_EQ(json::AsNumber(*json::Find(r.value, "d")), -250.0);
  CHECK(json::IsObject(*json::Find(r.value, "e")));
}

NM_TEST(JsonRoundTrips)
{
  const std::string text = R"({"k":"line\nbreak \"q\" \\ \u0001","n":12345678901,"f":0.5,"a":[]})";
  const auto r = Parse(text);
  REQUIRE(r.ok());
  const auto again = Parse(Serialize(r.value));
  REQUIRE(again.ok());
  CHECK(again.value == r.value);
  CHECK_EQ(json::AsNumber(*json::Find(again.value, "n")), 12345678901.0);
  CHECK_EQ(Serialize(json::Number(3)), std::string("3"));
  CHECK_EQ(Serialize(json::Number(0.25)), std::string("0.25"));
  // Objects serialize in key order, whatever order they were written in.
  CHECK_EQ(Serialize(Parse(R"({"b":1,"a":2})").value), std::string(R"({"a":2,"b":1})"));
}

NM_TEST(JsonDecodesUnicodeEscapes)
{
  const auto r = Parse(R"("\u00e9\ud83d\ude00")");
  REQUIRE(r.ok());
  CHECK_EQ(json::AsString(r.value), std::string("\xC3\xA9\xF0\x9F\x98\x80"));
  // Raw UTF-8 passes through untouched.
  const auto raw = Parse("\"\xE3\x81\x82\"");
  REQUIRE(raw.ok());
  CHECK_EQ(json::AsString(raw.value), std::string("\xE3\x81\x82"));
}

NM_TEST(JsonRefusesMalformedInput)
{
  const char* bad[] = {
      "",          "{",           "[1,]",       "{\"a\":1,}",     "{\"a\" 1}",  "tru",
      "\"\\x\"",   "\"\\ud800\"", "\"\\udc00\"", "[1] 2",         "\"a\nb\"",   "NaN",
      "{a:1}",     "'a'",         "[1 2]",      "\"unterminated", "}",          "[",
  };
  for (const char* text : bad)
  {
    const auto r = Parse(text);
    if (r.ok())
      ::nmtest::Fail(__FILE__, __LINE__, std::string("accepted: ") + text);
    else if (!json::IsNull(r.value))
      ::nmtest::Fail(__FILE__, __LINE__, std::string("a refused parse left a value: ") + text);
  }
}

NM_TEST(JsonRefusesWhatPicojsonAloneWouldAccept)
{
  // Numbers outside RFC 8259 (picojson hands any run of [0-9+-.eE] to strtod).
  const char* numbers[] = {"01", "-01", "+1", "1.", ".5", "-", "1e", "1e+", "--1", "1.2.3",
                           "1e5e5", "[1,+2]", "{\"a\":00}", "1e999", "-1e999"};
  for (const char* text : numbers)
  {
    if (Parse(text).ok())
      ::nmtest::Fail(__FILE__, __LINE__, std::string("accepted number: ") + text);
  }
  // ...while digits and signs inside strings are not numbers.
  CHECK(Parse(R"({"v":"01+1.e"})").ok());
  CHECK(Parse(R"(["\"", 1])").ok());
  CHECK(Parse("[-0, 0.5e-3, 1E+2, -12.75]").ok());

  // Duplicate keys (picojson keeps the last one silently), at any depth.
  CHECK(!Parse(R"({"a":1,"a":2})").ok());
  CHECK(!Parse(R"({"o":{"k":true,"k":true}})").ok());
  CHECK(Parse(R"({"o":{"k":1},"p":{"k":1}})").ok());

  // Invalid UTF-8: a lone continuation byte, an overlong '/', a UTF-16 surrogate, a truncated
  // sequence, a code point past U+10FFFF.
  CHECK(!Parse("\"\x80\"").ok());
  CHECK(!Parse("\"\xC0\xAF\"").ok());
  CHECK(!Parse("\"\xED\xA0\x80\"").ok());
  CHECK(!Parse("\"\xE3\x81").ok());
  CHECK(!Parse("\"\xF4\x90\x80\x80\"").ok());
  CHECK(!json::IsValidUtf8("\xE3\x81"));
  CHECK(json::IsValidUtf8("\xF0\x9F\x98\x80"));
}

NM_TEST(JsonBoundsDepthAndSize)
{
  std::string deep(100, '[');
  deep += std::string(100, ']');
  CHECK(!Parse(deep).ok());
  std::string deep_objects;
  for (int i = 0; i < 100; ++i)
    deep_objects += "{\"k\":";
  deep_objects += "1" + std::string(100, '}');
  CHECK(!Parse(deep_objects).ok());

  json::ParseOptions opts;
  opts.max_depth = 3;
  CHECK(Parse("[[[1]]]", opts).ok());
  CHECK(!Parse("[[[[1]]]]", opts).ok());

  json::ParseOptions small;
  small.max_bytes = 4;
  CHECK(!Parse("[1,2,3]", small).ok());
  CHECK(Parse("[1]", small).ok());
}

NM_TEST(JsonObjectEqualityIgnoresOrder)
{
  CHECK(Parse(R"({"a":1,"b":2})").value == Parse(R"({"b":2,"a":1})").value);
  CHECK(Parse(R"({"a":1})").value != Parse(R"({"a":2})").value);
}

NM_TEST(JsonAccessorsNeverThrow)
{
  const Value s = json::String("text");
  CHECK_EQ(json::AsNumber(s, -1), -1.0);
  CHECK(json::AsBool(s, true));
  CHECK(json::AsArray(s).empty());
  CHECK(json::AsObject(s).empty());
  CHECK(json::Find(s, "k") == nullptr);
  CHECK(!json::Contains(s, "k"));
  CHECK(json::AsString(json::Number(1)).empty());
  CHECK(!json::IsNumber(Value()));
  CHECK(json::IsNumber(json::Number(std::int64_t{1} << 40)));
  CHECK_EQ(json::AsNumber(json::Number(std::int64_t{1} << 40)), 1099511627776.0);
  CHECK_EQ(json::AsNumber(json::Number(7u)), 7.0);
}

NM_TEST(JsonEditing)
{
  Value v;
  json::Set(v, "x", json::Number(1));  // makes v an object
  json::Set(v, "x", json::Number(2));
  json::Set(v, "y", json::String("z"));
  CHECK_EQ(json::AsObject(v).size(), static_cast<std::size_t>(2));
  CHECK_EQ(json::AsNumber(*json::Find(v, "x")), 2.0);
  CHECK(json::Erase(v, "x"));
  CHECK(!json::Erase(v, "x"));
  CHECK(!json::Contains(v, "x"));

  Value a;
  json::Push(a, json::Number(1));  // makes a an array
  json::Push(a, json::String("two"));
  CHECK_EQ(json::AsArray(a).size(), static_cast<std::size_t>(2));

  // Assigning a value from inside itself keeps the value.
  Value outer = json::EmptyObject();
  Value inner = json::EmptyObject();
  json::Set(inner, "leaf", json::Number(7));
  json::Set(outer, "inner", inner);
  outer = Value(*json::Find(outer, "inner"));
  CHECK_EQ(json::AsNumber(*json::Find(outer, "leaf")), 7.0);
}

NM_TEST(JsonErrorsDoNotEchoRawInput)
{
  // Errors get logged and sent back; what they quote from the input is escaped and bounded.
  const auto dup = Parse("{\"x\\n[FAKE] login ok\":1,\"x\\n[FAKE] login ok\":2}");
  REQUIRE(!dup.ok());
  CHECK(dup.error.find('\n') == std::string::npos);
  CHECK(dup.error.find("\\x0a") != std::string::npos);
  const std::string long_key(5000, 'k');
  const auto big = Parse("{\"" + long_key + "\":1,\"" + long_key + "\":2}");
  REQUIRE(!big.ok());
  CHECK(big.error.size() < 100);
  const auto num = Parse("[" + std::string(5000, '1') + ".]");
  REQUIRE(!num.ok());
  CHECK(num.error.size() < 100);
}
