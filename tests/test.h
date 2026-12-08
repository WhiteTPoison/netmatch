// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// A tiny self-contained test harness, so the library's tests need nothing but a compiler.

#pragma once

#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace nmtest
{
struct Case
{
  const char* name;
  void (*fn)();
};

std::vector<Case>& Registry();
void Fail(const char* file, int line, const std::string& message);

struct Registrar
{
  Registrar(const char* name, void (*fn)()) { Registry().push_back({name, fn}); }
};

template <typename T, typename = void>
struct Streamable : std::false_type
{
};
template <typename T>
struct Streamable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>>
    : std::true_type
{
};

template <typename T>
std::string Show(const T& v)
{
  if constexpr (Streamable<T>::value)
  {
    std::ostringstream os;
    os << v;
    return os.str();
  }
  else
  {
    return "<value>";
  }
}
}  // namespace nmtest

#define NM_TEST(name)                                                                              \
  static void name();                                                                              \
  static ::nmtest::Registrar name##_registrar(#name, &name);                                       \
  static void name()

#define CHECK(cond)                                                                                \
  do                                                                                               \
  {                                                                                                \
    if (!(cond))                                                                                   \
      ::nmtest::Fail(__FILE__, __LINE__, "CHECK(" #cond ")");                                      \
  } while (0)

#define REQUIRE(cond)                                                                              \
  do                                                                                               \
  {                                                                                                \
    if (!(cond))                                                                                   \
    {                                                                                              \
      ::nmtest::Fail(__FILE__, __LINE__, "REQUIRE(" #cond ")");                                    \
      return;                                                                                      \
    }                                                                                              \
  } while (0)

#define CHECK_EQ(a, b)                                                                             \
  do                                                                                               \
  {                                                                                                \
    /* Copies, not references: `a` may be a member of a temporary (e.g. *optional()). */         \
    const auto nm_a_ = (a);                                                                        \
    const auto nm_b_ = (b);                                                                        \
    if (!(nm_a_ == nm_b_))                                                                         \
    {                                                                                              \
      ::nmtest::Fail(__FILE__, __LINE__,                                                           \
                     "CHECK_EQ(" #a ", " #b "): " + ::nmtest::Show(nm_a_) + " vs " +               \
                         ::nmtest::Show(nm_b_));                                                   \
    }                                                                                              \
  } while (0)
