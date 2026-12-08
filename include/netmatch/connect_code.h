// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// Connect codes: the "TAG#123" handles players type to find each other. The standard's canonical
// form is upper-case ASCII, a tag of 1-8 letters or digits, '#', and a number without leading
// zeros ("0" itself is allowed).

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace netmatch
{
// "abc#0012" -> "ABC#12". Accepts surrounding spaces, lower case and zero padding (up to 8 digits
// before stripping). Nothing else.
std::optional<std::string> CanonicalConnectCode(std::string_view code);
bool IsCanonicalConnectCode(std::string_view code);
}  // namespace netmatch
