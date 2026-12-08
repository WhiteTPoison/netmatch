// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// netmatch-validate: checks netmatch/1 messages against the standard, for implementers in any
// language. Each argument is a file holding one message (or "-" for stdin, one message per line).
// Exit status 0 when every message is valid.

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "netmatch/codec.h"
#include "netmatch/version.h"

namespace
{
bool Check(const std::string& name, const std::string& text)
{
  const auto decoded = netmatch::Decode(text);
  if (!decoded)
  {
    std::cout << name << ": INVALID: " << decoded.error << "\n";
    return false;
  }
  std::cout << name << ": ok (" << netmatch::MessageType(*decoded) << ")\n";
  return true;
}
}  // namespace

int main(int argc, char** argv)
{
  if (argc < 2)
  {
    std::cerr << "netmatch-validate " NETMATCH_VERSION_STRING "\n"
              << "usage: netmatch-validate <message.json>... | -\n";
    return 2;
  }
  bool all_ok = true;
  for (int i = 1; i < argc; ++i)
  {
    const std::string arg = argv[i];
    if (arg == "-")
    {
      std::string line;
      int n = 0;
      while (std::getline(std::cin, line))
      {
        ++n;
        if (!line.empty())
          all_ok = Check("stdin:" + std::to_string(n), line) && all_ok;
      }
      continue;
    }
    std::ifstream in(arg, std::ios::binary);
    if (!in)
    {
      std::cout << arg << ": cannot open\n";
      all_ok = false;
      continue;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    all_ok = Check(arg, ss.str()) && all_ok;
  }
  return all_ok ? 0 : 1;
}
