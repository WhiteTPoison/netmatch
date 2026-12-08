// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "random.h"

#include <cerrno>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include <stdlib.h>  // arc4random_buf
#else
#include <fcntl.h>
#include <unistd.h>
#if defined(__has_include)
#if __has_include(<sys/random.h>)
#include <sys/random.h>
#define NETMATCH_HAVE_GETRANDOM 1
#endif
#endif
#endif

namespace netmatch::detail
{
void SecureRandom(void* out, std::size_t size)
{
  auto* p = static_cast<unsigned char*>(out);
#if defined(_WIN32)
  while (size > 0)
  {
    const ULONG chunk = size > 0x10000000 ? 0x10000000 : static_cast<ULONG>(size);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, p, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
      throw std::system_error(std::make_error_code(std::errc::io_error), "BCryptGenRandom");
    p += chunk;
    size -= chunk;
  }
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
  arc4random_buf(p, size);
#else
#if defined(NETMATCH_HAVE_GETRANDOM)
  while (size > 0)
  {
    const ssize_t n = getrandom(p, size, 0);
    if (n < 0)
    {
      if (errno == EINTR)
        continue;
      if (errno == ENOSYS)
        break;  // old kernel: use /dev/urandom below
      throw std::system_error(errno, std::generic_category(), "getrandom");
    }
    p += n;
    size -= static_cast<std::size_t>(n);
  }
  if (size == 0)
    return;
#endif
  const int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    throw std::system_error(errno, std::generic_category(), "/dev/urandom");
  while (size > 0)
  {
    const ssize_t n = read(fd, p, size);
    if (n <= 0)
    {
      if (n < 0 && errno == EINTR)
        continue;
      const int err = n < 0 ? errno : EIO;
      close(fd);
      throw std::system_error(err, std::generic_category(), "/dev/urandom");
    }
    p += n;
    size -= static_cast<std::size_t>(n);
  }
  close(fd);
#endif
}

std::string RandomHex(std::size_t bytes)
{
  static const char kDigits[] = "0123456789abcdef";
  std::vector<unsigned char> raw(bytes);
  SecureRandom(raw.data(), raw.size());
  std::string out;
  out.reserve(bytes * 2);
  for (const unsigned char b : raw)
  {
    out.push_back(kDigits[b >> 4]);
    out.push_back(kDigits[b & 0x0F]);
  }
  return out;
}
}  // namespace netmatch::detail
