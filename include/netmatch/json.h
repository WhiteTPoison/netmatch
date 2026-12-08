// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// netmatch's JSON is picojson (https://github.com/kazuho/picojson). netmatch links the host's
// picojson when the build has one (a `picojson` or `picojson::picojson` CMake target), else the
// copy in third_party/. Either way, netmatch works with or without PICOJSON_USE_INT64.
//
// What this header adds on top of picojson:
// - Parse: picojson's parser, made as strict as the protocol needs (README section 4): valid UTF-8,
//   RFC 8259 numbers only (no "01", "+1", "1." or overflow to infinity), duplicate object keys
//   refused, bounded nesting and size.
// - Accessors that never throw: picojson's get<T>() asserts (throws) on a type mismatch.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

#include <picojson.h>

namespace netmatch::json
{
using Value = picojson::value;
using Array = picojson::array;
using Object = picojson::object;
using Member = Object::value_type;

struct ParseOptions
{
  std::size_t max_depth = 64;
  std::size_t max_bytes = 1u << 20;
};

struct ParseResult
{
  Value value;
  std::string error;  // empty on success
  bool ok() const noexcept { return error.empty(); }
};

ParseResult Parse(std::string_view text, const ParseOptions& options = {});
// Compact unless `pretty`. Object members come out in key order (picojson's objects are maps).
std::string Serialize(const Value& value, bool pretty = false);
bool IsValidUtf8(std::string_view text) noexcept;

// ---- non-throwing access ----

inline bool IsNull(const Value& v) noexcept { return v.is<picojson::null>(); }
inline bool IsBool(const Value& v) noexcept { return v.is<bool>(); }
// True for every number, whether picojson stored it as a double or (PICOJSON_USE_INT64) an int64.
inline bool IsNumber(const Value& v) noexcept { return v.is<double>(); }
inline bool IsString(const Value& v) noexcept { return v.is<std::string>(); }
inline bool IsArray(const Value& v) noexcept { return v.is<Array>(); }
inline bool IsObject(const Value& v) noexcept { return v.is<Object>(); }

bool AsBool(const Value& v, bool fallback = false) noexcept;
double AsNumber(const Value& v, double fallback = 0) noexcept;
// An empty string / array / object when `v` is not one.
const std::string& AsString(const Value& v) noexcept;
const Array& AsArray(const Value& v) noexcept;
const Object& AsObject(const Value& v) noexcept;

// The member `key` of an object, or nullptr (also when `v` is not an object).
const Value* Find(const Value& v, std::string_view key);
Value* Find(Value& v, std::string_view key);
inline bool Contains(const Value& v, std::string_view key) { return Find(v, key) != nullptr; }

// Sets `key` (making `v` an object first if it is not one).
void Set(Value& v, std::string_view key, Value member);
bool Erase(Value& v, std::string_view key);
// Appends (making `v` an array first if it is not one).
void Push(Value& v, Value item);

// A number value. picojson's constructors are ambiguous for integer types, so build numbers here.
template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
inline Value Number(T n)
{
  return Value(static_cast<double>(n));
}
inline Value String(std::string_view s)
{
  return Value(std::string(s));
}
inline Value EmptyObject()
{
  return Value(Object{});
}
inline Value EmptyArray()
{
  return Value(Array{});
}
}  // namespace netmatch::json
