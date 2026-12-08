// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// Random bytes from the operating system's CSPRNG, for rendezvous tokens and ids. Internal.

#pragma once

#include <cstddef>
#include <string>

namespace netmatch::detail
{
// Fills `out` with `size` random bytes. Throws std::system_error if the OS source fails (it does
// not in practice); never falls back to a weaker generator.
void SecureRandom(void* out, std::size_t size);

// `bytes` random bytes as lower-case hex.
std::string RandomHex(std::size_t bytes);
}  // namespace netmatch::detail
