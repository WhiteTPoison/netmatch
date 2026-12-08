// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/json.h"

#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>

namespace netmatch::json
{
namespace
{
// A piece of the input, safe to put in an error message (which may be logged or sent back):
// printable ASCII only, other bytes as \xHH, at most `max` input bytes.
std::string Quote(std::string_view s, std::size_t max = 32)
{
  static const char kHex[] = "0123456789abcdef";
  std::string out = "\"";
  for (std::size_t i = 0; i < s.size() && i < max; ++i)
  {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\')
    {
      out.push_back(static_cast<char>(c));
    }
    else
    {
      out += "\\x";
      out.push_back(kHex[c >> 4]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  if (s.size() > max)
    out += "...";
  out.push_back('"');
  return out;
}

// picojson's parse context, plus what the protocol needs: refuses duplicate object keys and
// non-finite numbers, and bounds nesting. Depth travels down to child contexts (it does not rely
// on the parse_*_stop callbacks, which older picojson versions do not call).
class StrictContext
{
public:
  StrictContext(Value* out, std::size_t depth, std::size_t max_depth, std::string* error)
      : m_out(out), m_depth(depth), m_max_depth(max_depth), m_error(error)
  {
  }
  StrictContext(const StrictContext&) = delete;
  StrictContext& operator=(const StrictContext&) = delete;

  bool set_null()
  {
    *m_out = Value();
    return true;
  }
  bool set_bool(bool b)
  {
    *m_out = Value(b);
    return true;
  }
#ifdef PICOJSON_USE_INT64
  bool set_int64(std::int64_t i)
  {
    *m_out = Value(i);
    return true;
  }
#endif
  bool set_number(double f)
  {
    if (!std::isfinite(f))
      return Fail("number out of range");
    *m_out = Value(f);
    return true;
  }
  template <typename Iter>
  bool parse_string(picojson::input<Iter>& in)
  {
    *m_out = Value(std::string());
    return picojson::_parse_string(m_out->get<std::string>(), in);
  }
  bool parse_array_start()
  {
    if (m_depth >= m_max_depth)
      return Fail("nesting too deep");
    *m_out = Value(Array{});
    return true;
  }
  template <typename Iter>
  bool parse_array_item(picojson::input<Iter>& in, std::size_t)
  {
    Array& a = m_out->get<Array>();
    a.push_back(Value());
    StrictContext child(&a.back(), m_depth + 1, m_max_depth, m_error);
    return picojson::_parse(child, in);
  }
  bool parse_array_stop(std::size_t) { return true; }
  bool parse_object_start()
  {
    if (m_depth >= m_max_depth)
      return Fail("nesting too deep");
    *m_out = Value(Object{});
    return true;
  }
  template <typename Iter>
  bool parse_object_item(picojson::input<Iter>& in, const std::string& key)
  {
    Object& o = m_out->get<Object>();
    if (o.count(key))
      return Fail("duplicate key " + Quote(key));
    StrictContext child(&o[key], m_depth + 1, m_max_depth, m_error);
    return picojson::_parse(child, in);
  }
  bool parse_object_stop() { return true; }

private:
  bool Fail(std::string why)
  {
    if (m_error->empty())
      *m_error = std::move(why);
    return false;
  }

  Value* m_out;
  std::size_t m_depth;
  std::size_t m_max_depth;
  std::string* m_error;
};

bool IsDigit(char c)
{
  return c >= '0' && c <= '9';
}

// RFC 8259 §6: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
bool IsJsonNumber(std::string_view s)
{
  std::size_t i = 0;
  if (i < s.size() && s[i] == '-')
    ++i;
  if (i >= s.size() || !IsDigit(s[i]))
    return false;
  if (s[i] == '0')
    ++i;
  else
    while (i < s.size() && IsDigit(s[i]))
      ++i;
  if (i < s.size() && s[i] == '.')
  {
    ++i;
    if (i >= s.size() || !IsDigit(s[i]))
      return false;
    while (i < s.size() && IsDigit(s[i]))
      ++i;
  }
  if (i < s.size() && (s[i] == 'e' || s[i] == 'E'))
  {
    ++i;
    if (i < s.size() && (s[i] == '+' || s[i] == '-'))
      ++i;
    if (i >= s.size() || !IsDigit(s[i]))
      return false;
    while (i < s.size() && IsDigit(s[i]))
      ++i;
  }
  return i == s.size();
}

// Every number token outside strings must be an RFC 8259 number. (picojson reads any run of
// [0-9+-.eE] with strtod.) The structure itself is picojson's to check.
bool NumbersAreStrict(std::string_view text, std::string* error)
{
  bool in_string = false;
  for (std::size_t i = 0; i < text.size(); ++i)
  {
    const char c = text[i];
    if (in_string)
    {
      if (c == '\\')
        ++i;  // skip the escaped character
      else if (c == '"')
        in_string = false;
      continue;
    }
    if (c == '"')
    {
      in_string = true;
      continue;
    }
    if (c == '-' || IsDigit(c))
    {
      std::size_t end = i;
      while (end < text.size() && (IsDigit(text[end]) || text[end] == '-' || text[end] == '+' ||
                                   text[end] == '.' || text[end] == 'e' || text[end] == 'E'))
      {
        ++end;
      }
      const std::string_view token = text.substr(i, end - i);
      if (!IsJsonNumber(token))
      {
        *error = "invalid number " + Quote(token);
        return false;
      }
      i = end - 1;
    }
  }
  return true;
}

const std::string kEmptyString;
const Array kEmptyArray;
const Object kEmptyObject;
}  // namespace

bool IsValidUtf8(std::string_view text) noexcept
{
  std::size_t i = 0;
  while (i < text.size())
  {
    const auto c = static_cast<unsigned char>(text[i]);
    std::size_t extra = 0;
    std::uint32_t cp = 0;
    if (c < 0x80)
    {
      ++i;
      continue;
    }
    if (c >= 0xC2 && c <= 0xDF)
    {
      extra = 1;
      cp = c & 0x1F;
    }
    else if (c >= 0xE0 && c <= 0xEF)
    {
      extra = 2;
      cp = c & 0x0F;
    }
    else if (c >= 0xF0 && c <= 0xF4)
    {
      extra = 3;
      cp = c & 0x07;
    }
    else
    {
      return false;
    }
    if (i + extra >= text.size())
      return false;  // truncated sequence
    for (std::size_t k = 1; k <= extra; ++k)
    {
      const auto cc = static_cast<unsigned char>(text[i + k]);
      if ((cc & 0xC0) != 0x80)
        return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    // Overlong forms, surrogates and code points past U+10FFFF.
    if ((extra == 2 && cp < 0x800) || (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
        (cp >= 0xD800 && cp <= 0xDFFF))
    {
      return false;
    }
    i += extra + 1;
  }
  return true;
}

ParseResult Parse(std::string_view text, const ParseOptions& options)
{
  ParseResult r;
  if (text.size() > options.max_bytes)
  {
    r.error = "text is too large";
    return r;
  }
  if (!IsValidUtf8(text))
  {
    r.error = "text is not valid UTF-8";
    return r;
  }
  if (!NumbersAreStrict(text, &r.error))
    return r;

  std::string why;
  StrictContext ctx(&r.value, 0, options.max_depth, &why);
  picojson::input<std::string_view::const_iterator> in(text.begin(), text.end());
  // picojson ignores what set_number returns, so check `why` too.
  if (!picojson::_parse(ctx, in) || !why.empty())
  {
    r.value = Value();
    r.error = why.empty() ? "syntax error at line " + std::to_string(in.line()) : why;
    return r;
  }
  in.skip_ws();
  if (in.getc() != -1)
  {
    r.value = Value();
    r.error = "unexpected text after the JSON value";
  }
  return r;
}

std::string Serialize(const Value& value, bool pretty)
{
  return value.serialize(pretty);
}

bool AsBool(const Value& v, bool fallback) noexcept
{
  return v.is<bool>() ? v.get<bool>() : fallback;
}

double AsNumber(const Value& v, double fallback) noexcept
{
  // get<double>() converts a PICOJSON_USE_INT64 integer in place; copy so `v` stays as it is.
  if (!v.is<double>())
    return fallback;
  Value copy = v;
  return copy.get<double>();
}

const std::string& AsString(const Value& v) noexcept
{
  return v.is<std::string>() ? v.get<std::string>() : kEmptyString;
}

const Array& AsArray(const Value& v) noexcept
{
  return v.is<Array>() ? v.get<Array>() : kEmptyArray;
}

const Object& AsObject(const Value& v) noexcept
{
  return v.is<Object>() ? v.get<Object>() : kEmptyObject;
}

const Value* Find(const Value& v, std::string_view key)
{
  if (!v.is<Object>())
    return nullptr;
  const Object& o = v.get<Object>();
  const auto it = o.find(std::string(key));
  return it == o.end() ? nullptr : &it->second;
}

Value* Find(Value& v, std::string_view key)
{
  if (!v.is<Object>())
    return nullptr;
  Object& o = v.get<Object>();
  const auto it = o.find(std::string(key));
  return it == o.end() ? nullptr : &it->second;
}

void Set(Value& v, std::string_view key, Value member)
{
  if (!v.is<Object>())
    v = Value(Object{});
  v.get<Object>()[std::string(key)] = std::move(member);
}

bool Erase(Value& v, std::string_view key)
{
  return v.is<Object>() && v.get<Object>().erase(std::string(key)) > 0;
}

void Push(Value& v, Value item)
{
  if (!v.is<Array>())
    v = Value(Array{});
  v.get<Array>().push_back(std::move(item));
}
}  // namespace netmatch::json
