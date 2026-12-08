// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// udp-mesh/1 (README section 9.2): a UDP rendezvous for players behind NATs. Each player registers
// with the rendezvous server, from the UDP socket it will use for its session, using its per-player
// token; once all have, the server sends everyone a manifest of the public endpoints it saw. From
// there the clients connect to each other themselves: netmatch's part ends with the manifest.
//
// MeshServer is transport-agnostic: the caller owns the UDP socket, feeds received datagrams in,
// and sends what the SendFn asks for. Addresses are "ip:port" strings (IPv6 in brackets).

#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "netmatch/types.h"

namespace netmatch::mesh
{
// ---- wire format: one netmatch/1 JSON message per datagram ----

inline constexpr const char* kRegister = "mesh.register";
inline constexpr const char* kManifest = "mesh.manifest";

struct Register  // client -> rendezvous server, resent every 250 ms until the manifest arrives
{
  std::string matchId;
  std::string playerId;
  std::string token;
  std::string localEndpoint;  // optional "ip:port" on the LAN
};
struct ManifestPlayer
{
  std::string playerId;
  int seat = 0;
  std::string endpoint;  // the public "ip:port" the server saw the register come from
};
struct Manifest  // server -> every client, once all players registered
{
  std::string matchId;
  std::vector<ManifestPlayer> players;  // in seat order
};

std::string EncodeRegister(const Register& message);
Result<Register> DecodeRegister(std::string_view text);
std::string EncodeManifest(const Manifest& message);
Result<Manifest> DecodeManifest(std::string_view text);

// True for a datagram that could be a udp-mesh message (a JSON object), so a client can tell
// rendezvous traffic from its own session packets on a shared socket.
bool IsMeshDatagram(std::string_view datagram) noexcept;

using SendFn = std::function<void(const std::string& toAddress, const std::string& datagram)>;

// ---- server ----

// A player whose manifest was lost registers again and gets it again, but at most this often and
// this many times, so a spoofed source address cannot turn the server into a reflector.
inline constexpr TimeMs kManifestResendIntervalMs = 200;
inline constexpr int kMaxManifestResends = 20;

class MeshServer
{
public:
  explicit MeshServer(SendFn send);

  // Call with each player's assignment as the matcher emits it: registers that player's token.
  void Expect(const Assignment& assignment);
  // Returns true when the datagram was a well-formed register (accepted or not).
  bool OnDatagram(const std::string& from, std::string_view datagram, TimeMs now);
  // Forgets matches whose assignments have expired.
  void Tick(TimeMs now);

  std::size_t MatchCount() const noexcept { return m_matches.size(); }

private:
  struct Player
  {
    int seat = 0;
    std::string token;
    std::string endpoint;  // empty until registered
    TimeMs lastManifestMs = 0;
    int resends = 0;
  };
  struct Match
  {
    int players = 0;
    TimeMs expiresAtMs = 0;
    std::map<std::string, Player> byId;
    bool complete = false;
  };
  void SendManifest(const std::string& matchId, const Match& match, const std::string* onlyTo);

  SendFn m_send;
  std::map<std::string, Match> m_matches;
};
}  // namespace netmatch::mesh
