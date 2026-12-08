// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/connect_code.h"

namespace netmatch
{
std::optional<std::string> CanonicalConnectCode(std::string_view code)
{
  while (!code.empty() && code.front() == ' ')
    code.remove_prefix(1);
  while (!code.empty() && code.back() == ' ')
    code.remove_suffix(1);

  const std::size_t hash = code.find('#');
  if (hash == std::string_view::npos)
    return std::nullopt;
  const std::string_view tag = code.substr(0, hash);
  std::string_view number = code.substr(hash + 1);
  if (tag.empty() || tag.size() > 8 || number.empty() || number.size() > 8)
    return std::nullopt;

  std::string out;
  out.reserve(code.size());
  for (char c : tag)
  {
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
    if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
      return std::nullopt;
    out.push_back(c);
  }
  for (const char c : number)
  {
    if (c < '0' || c > '9')
      return std::nullopt;
  }
  while (number.size() > 1 && number.front() == '0')
    number.remove_prefix(1);
  out.push_back('#');
  out.append(number);
  return out;
}

bool IsCanonicalConnectCode(std::string_view code)
{
  const auto canonical = CanonicalConnectCode(code);
  return canonical && *canonical == code;
}
}  // namespace netmatch
