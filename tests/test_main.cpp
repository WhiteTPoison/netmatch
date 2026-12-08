// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include <cstring>

#include "test.h"

namespace nmtest
{
namespace
{
int g_failures = 0;
}

std::vector<Case>& Registry()
{
  static std::vector<Case> cases;
  return cases;
}

void Fail(const char* file, int line, const std::string& message)
{
  ++g_failures;
  std::cerr << "  FAIL " << file << ":" << line << ": " << message << "\n";
}
}  // namespace nmtest

int main(int argc, char** argv)
{
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0;
  int failed_cases = 0;
  for (const nmtest::Case& c : nmtest::Registry())
  {
    if (filter && !std::strstr(c.name, filter))
      continue;
    const int before = nmtest::g_failures;
    c.fn();
    ++ran;
    if (nmtest::g_failures != before)
    {
      ++failed_cases;
      std::cerr << "[FAIL] " << c.name << "\n";
    }
  }
  std::cout << ran << " tests, " << failed_cases << " failed\n";
  return failed_cases == 0 ? 0 : 1;
}
