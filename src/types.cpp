// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/types.h"

#include <chrono>

namespace netmatch
{
TimeMs NowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

const char* QueueKindName(QueueKind kind) noexcept
{
  switch (kind)
  {
  case QueueKind::Direct:
    return "direct";
  case QueueKind::Casual:
    return "casual";
  case QueueKind::Ranked:
    return "ranked";
  }
  return "casual";
}

std::optional<QueueKind> ParseQueueKind(std::string_view text) noexcept
{
  if (text == "direct")
    return QueueKind::Direct;
  if (text == "casual")
    return QueueKind::Casual;
  if (text == "ranked")
    return QueueKind::Ranked;
  return std::nullopt;
}

std::string Format::ToString() const
{
  std::string out;
  for (int i = 0; i < teams; ++i)
  {
    if (i)
      out.push_back('v');
    out += std::to_string(teamSize);
  }
  return out;
}

std::optional<Format> Format::Parse(std::string_view text)
{
  Format f{0, 0};
  std::size_t pos = 0;
  while (true)
  {
    if (pos >= text.size() || text[pos] < '1' || text[pos] > '9')
      return std::nullopt;
    const int size = text[pos] - '0';
    ++pos;
    if (f.teams == 0)
      f.teamSize = size;
    else if (size != f.teamSize)
      return std::nullopt;  // uneven teams are not a format of this version
    ++f.teams;
    if (pos == text.size())
      break;
    if (text[pos] != 'v')
      return std::nullopt;
    ++pos;
  }
  if (f.teams < 2 || f.Players() > kMaxPlayers)
    return std::nullopt;
  return f;
}

const char* EndpointKindName(EndpointKind kind) noexcept
{
  switch (kind)
  {
  case EndpointKind::Host:
    return "host";
  case EndpointKind::Srflx:
    return "srflx";
  case EndpointKind::Relay:
    return "relay";
  }
  return "host";
}

std::optional<EndpointKind> ParseEndpointKind(std::string_view text) noexcept
{
  if (text == "host")
    return EndpointKind::Host;
  if (text == "srflx")
    return EndpointKind::Srflx;
  if (text == "relay")
    return EndpointKind::Relay;
  return std::nullopt;
}

const char* RendezvousKindName(RendezvousKind kind) noexcept
{
  switch (kind)
  {
  case RendezvousKind::Direct:
    return "direct";
  case RendezvousKind::UdpMesh:
    return "udp-mesh";
  case RendezvousKind::Room:
    return "room";
  }
  return "direct";
}

std::optional<RendezvousKind> ParseRendezvousKind(std::string_view text) noexcept
{
  if (text == "direct")
    return RendezvousKind::Direct;
  if (text == "udp-mesh")
    return RendezvousKind::UdpMesh;
  if (text == "room")
    return RendezvousKind::Room;
  return std::nullopt;
}

namespace
{
bool IsIpv4Literal(std::string_view s)
{
  int parts = 0;
  std::size_t i = 0;
  while (true)
  {
    const std::size_t start = i;
    int value = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9')
    {
      value = value * 10 + (s[i] - '0');
      if (value > 255 || i - start >= 3)
        return false;
      ++i;
    }
    const std::size_t len = i - start;
    if (len == 0 || (len > 1 && s[start] == '0'))
      return false;
    ++parts;
    if (i == s.size())
      break;
    if (s[i] != '.' || parts == 4)
      return false;
    ++i;
  }
  return parts == 4;
}

bool IsHex(char c)
{
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool IsIpv6Literal(std::string_view s)
{
  if (s.size() < 2 || s.size() > 45)
    return false;
  // Groups of 1-4 hex digits separated by ':', at most one "::", optionally ending in an IPv4.
  int groups = 0;
  bool compressed = false;
  std::size_t i = 0;
  if (s.substr(0, 2) == "::")
  {
    compressed = true;
    i = 2;
    if (i == s.size())
      return true;
  }
  else if (s[0] == ':')
  {
    return false;
  }
  while (i < s.size())
  {
    const std::size_t start = i;
    while (i < s.size() && IsHex(s[i]))
      ++i;
    if (i < s.size() && s[i] == '.')
    {
      // Embedded IPv4 tail, worth two groups.
      if (!IsIpv4Literal(s.substr(start)))
        return false;
      groups += 2;
      i = s.size();
      break;
    }
    const std::size_t len = i - start;
    if (len == 0 || len > 4)
      return false;
    ++groups;
    if (i == s.size())
      break;
    if (s[i] != ':')
      return false;
    ++i;
    if (i < s.size() && s[i] == ':')
    {
      if (compressed)
        return false;
      compressed = true;
      ++i;
      if (i == s.size())
        break;
    }
    else if (i == s.size())
    {
      return false;  // trailing single ':'
    }
  }
  return compressed ? groups < 8 : groups == 8;
}

bool IsHostName(std::string_view s)
{
  if (s.empty() || s.size() > 253)
    return false;
  std::size_t label = 0;
  for (std::size_t i = 0; i < s.size(); ++i)
  {
    const char c = s[i];
    if (c == '.')
    {
      if (label == 0 || s[i - 1] == '-')
        return false;
      label = 0;
      continue;
    }
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    if (!alnum && !(c == '-' && label > 0))
      return false;
    if (++label > 63)
      return false;
  }
  return label > 0 && s.back() != '-';
}

// The 4 bytes of a valid IPv4 literal.
void Ipv4Bytes(std::string_view s, std::uint8_t out[4])
{
  int part = 0;
  unsigned value = 0;
  for (const char c : s)
  {
    if (c == '.')
    {
      out[part++] = static_cast<std::uint8_t>(value);
      value = 0;
    }
    else
    {
      value = value * 10 + static_cast<unsigned>(c - '0');
    }
  }
  out[part] = static_cast<std::uint8_t>(value);
}

unsigned HexValue(char c)
{
  if (c >= '0' && c <= '9')
    return static_cast<unsigned>(c - '0');
  if (c >= 'a' && c <= 'f')
    return static_cast<unsigned>(c - 'a' + 10);
  return static_cast<unsigned>(c - 'A' + 10);
}

// The 16 bytes of a valid IPv6 literal (IsIpv6Literal has accepted it).
void Ipv6Bytes(std::string_view s, std::uint8_t out[16])
{
  // Read the groups before and after "::" separately, then place them.
  std::uint16_t head[8] = {};
  std::uint16_t tail[8] = {};
  int nhead = 0;
  int ntail = 0;
  bool after = false;
  std::size_t i = 0;
  if (s.substr(0, 2) == "::")
  {
    after = true;
    i = 2;
  }
  while (i < s.size())
  {
    std::size_t end = i;
    while (end < s.size() && IsHex(s[end]))
      ++end;
    std::uint16_t* groups = after ? tail : head;
    int& n = after ? ntail : nhead;
    if (end < s.size() && s[end] == '.')
    {
      std::uint8_t v4[4];
      Ipv4Bytes(s.substr(i), v4);
      groups[n++] = static_cast<std::uint16_t>((v4[0] << 8) | v4[1]);
      groups[n++] = static_cast<std::uint16_t>((v4[2] << 8) | v4[3]);
      break;
    }
    unsigned g = 0;
    for (std::size_t k = i; k < end; ++k)
      g = (g << 4) | HexValue(s[k]);
    groups[n++] = static_cast<std::uint16_t>(g);
    i = end;
    if (i < s.size())
      ++i;  // ':'
    if (i < s.size() && s[i] == ':')
    {
      after = true;
      ++i;
    }
  }
  std::uint16_t all[8] = {};
  for (int k = 0; k < nhead; ++k)
    all[k] = head[k];
  for (int k = 0; k < ntail; ++k)
    all[8 - ntail + k] = tail[k];
  for (int k = 0; k < 8; ++k)
  {
    out[2 * k] = static_cast<std::uint8_t>(all[k] >> 8);
    out[2 * k + 1] = static_cast<std::uint8_t>(all[k] & 0xFF);
  }
}

bool IsPeerIpv4(const std::uint8_t a[4])
{
  if (a[0] == 0 || a[0] == 127)  // this network, loopback
    return false;
  if (a[0] == 169 && a[1] == 254)  // link-local
    return false;
  if (a[0] >= 224)  // multicast, reserved, broadcast
    return false;
  return true;
}

bool IsPeerIpv6(const std::uint8_t a[16])
{
  bool zero12 = true;
  for (int k = 0; k < 12; ++k)
    zero12 = zero12 && a[k] == 0;
  if (zero12)  // ::, ::1 and the deprecated IPv4-compatible ::a.b.c.d
    return false;
  bool zero10 = true;
  for (int k = 0; k < 10; ++k)
    zero10 = zero10 && a[k] == 0;
  if (zero10 && a[10] == 0xFF && a[11] == 0xFF)  // IPv4-mapped: judge the IPv4 address
    return IsPeerIpv4(a + 12);
  if (a[0] == 0xFF)  // multicast
    return false;
  if (a[0] == 0xFE && (a[1] & 0xC0) == 0x80)  // link-local fe80::/10
    return false;
  return true;
}

std::optional<std::uint16_t> ParsePort(std::string_view s)
{
  if (s.empty() || s.size() > 5)
    return std::nullopt;
  std::uint32_t v = 0;
  for (const char c : s)
  {
    if (c < '0' || c > '9')
      return std::nullopt;
    v = v * 10 + static_cast<std::uint32_t>(c - '0');
  }
  if (v == 0 || v > 65535 || (s.size() > 1 && s[0] == '0'))
    return std::nullopt;
  return static_cast<std::uint16_t>(v);
}
}  // namespace

std::optional<HostPort> ParseHostPort(std::string_view text)
{
  HostPort hp;
  std::string_view host;
  std::string_view port;
  if (!text.empty() && text[0] == '[')
  {
    const std::size_t close = text.find(']');
    if (close == std::string_view::npos || close + 1 >= text.size() || text[close + 1] != ':')
      return std::nullopt;
    host = text.substr(1, close - 1);
    port = text.substr(close + 2);
    if (!IsIpv6Literal(host))
      return std::nullopt;
    hp.ipv6 = true;
  }
  else
  {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0)
      return std::nullopt;
    host = text.substr(0, colon);
    port = text.substr(colon + 1);
    if (host.find(':') != std::string_view::npos)
      return std::nullopt;  // IPv6 needs brackets
    if (IsIpv4Literal(host))
      hp.ipv4 = true;
    else if (!IsHostName(host))
      return std::nullopt;
  }
  const auto p = ParsePort(port);
  if (!p)
    return std::nullopt;
  hp.host = std::string(host);
  hp.port = *p;
  return hp;
}

bool IsIpEndpoint(std::string_view text)
{
  const auto hp = ParseHostPort(text);
  return hp && (hp->ipv4 || hp->ipv6);
}

bool IsPeerEndpoint(std::string_view text)
{
  const auto hp = ParseHostPort(text);
  if (!hp)
    return false;
  if (hp->ipv4)
  {
    std::uint8_t a[4];
    Ipv4Bytes(hp->host, a);
    return IsPeerIpv4(a);
  }
  if (hp->ipv6)
  {
    std::uint8_t a[16];
    Ipv6Bytes(hp->host, a);
    return IsPeerIpv6(a);
  }
  return false;
}

const MatchPlayer* Assignment::BySeat(int seat) const noexcept
{
  for (const MatchPlayer& p : players)
  {
    if (p.seat == seat)
      return &p;
  }
  return nullptr;
}

const char* ErrorCodeName(ErrorCode code) noexcept
{
  switch (code)
  {
  case ErrorCode::Unknown:
    return "unknown";
  case ErrorCode::BadRequest:
    return "bad_request";
  case ErrorCode::Unauthorized:
    return "unauthorized";
  case ErrorCode::Banned:
    return "banned";
  case ErrorCode::OutdatedClient:
    return "outdated_client";
  case ErrorCode::UnsupportedQueue:
    return "unsupported_queue";
  case ErrorCode::Incompatible:
    return "incompatible";
  case ErrorCode::NotFound:
    return "not_found";
  case ErrorCode::Expired:
    return "expired";
  case ErrorCode::Replaced:
    return "replaced";
  case ErrorCode::RateLimited:
    return "rate_limited";
  case ErrorCode::MatchAborted:
    return "match_aborted";
  case ErrorCode::ServerError:
    return "server_error";
  case ErrorCode::Timeout:
    return "timeout";
  case ErrorCode::Disconnected:
    return "disconnected";
  case ErrorCode::ProtocolError:
    return "protocol_error";
  }
  return "unknown";
}

ErrorCode ParseErrorCode(std::string_view text) noexcept
{
  for (int i = static_cast<int>(ErrorCode::BadRequest);
       i <= static_cast<int>(ErrorCode::ProtocolError); ++i)
  {
    const auto code = static_cast<ErrorCode>(i);
    if (text == ErrorCodeName(code))
      return code;
  }
  return ErrorCode::Unknown;
}

Error Error::Make(ErrorCode code, std::string message)
{
  Error e;
  e.code = code;
  e.message = std::move(message);
  return e;
}

std::string Error::Code() const
{
  if (code == ErrorCode::Unknown && !codeText.empty())
    return codeText;
  return ErrorCodeName(code);
}
}  // namespace netmatch
