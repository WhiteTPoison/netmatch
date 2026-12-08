// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// Conformance vectors (README section 15): every file under valid/ must decode, and re-encode to
// the same JSON; every file under invalid/ must be refused. Other implementations of the standard
// run the same files.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "netmatch/codec.h"
#include "test.h"

using namespace netmatch;

namespace
{
std::vector<std::filesystem::path> Files(const char* sub)
{
  std::vector<std::filesystem::path> out;
  const std::filesystem::path dir = std::filesystem::path(NETMATCH_VECTORS_DIR) / sub;
  if (!std::filesystem::exists(dir))
    return out;
  for (const auto& entry : std::filesystem::directory_iterator(dir))
  {
    if (entry.path().extension() == ".json")
      out.push_back(entry.path());
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string Read(const std::filesystem::path& path)
{
  std::ifstream in(path, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}
}  // namespace

NM_TEST(VectorsValidDecodeAndRoundTrip)
{
  const auto files = Files("valid");
  CHECK(files.size() >= 8);
  for (const auto& path : files)
  {
    const std::string text = Read(path);
    const auto decoded = Decode(text);
    if (!decoded)
    {
      ::nmtest::Fail(__FILE__, __LINE__, path.filename().string() + ": " + decoded.error);
      continue;
    }
    // Re-encoding gives the same document (vectors carry no unknown members and no nulls).
    const json::Value original = json::Parse(text).value;
    const json::Value reencoded = ToJson(*decoded);
    if (original != reencoded)
    {
      ::nmtest::Fail(__FILE__, __LINE__,
                     path.filename().string() + " re-encodes differently:\n" +
                         json::Serialize(reencoded, true));
    }
  }
}

NM_TEST(VectorsInvalidAreRefused)
{
  const auto files = Files("invalid");
  CHECK(files.size() >= 8);
  for (const auto& path : files)
  {
    const auto decoded = Decode(Read(path));
    if (decoded)
      ::nmtest::Fail(__FILE__, __LINE__, path.filename().string() + " was accepted");
  }
}
