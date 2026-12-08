// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// The data model of the netmatch standard (README.md). These are plain structs; codec.h turns
// them into and out of wire JSON and validates them.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netmatch/json.h"

namespace netmatch
{
// The protocol's major version: the "netmatch" field of every message.
inline constexpr int kProtocolVersion = 1;
// netmatch/1 seats 1 to 4 players per match (README.md, "Limits").
inline constexpr int kMaxPlayers = 4;

// Milliseconds since the Unix epoch (UTC). The library never reads a clock itself: every call that
// needs the time takes it, so behaviour is deterministic and testable.
using TimeMs = std::int64_t;

// Reads the system clock, for callers that have no clock of their own.
TimeMs NowMs();

template <typename T>
struct Result
{
  std::optional<T> value;
  std::string error;

  static Result Ok(T v)
  {
    Result r;
    r.value = std::move(v);
    return r;
  }
  static Result Err(std::string e)
  {
    Result r;
    r.error = std::move(e);
    return r;
  }
  explicit operator bool() const noexcept { return value.has_value(); }
  T& operator*() { return *value; }
  const T& operator*() const { return *value; }
  T* operator->() { return &*value; }
  const T* operator->() const { return &*value; }
};

// ---- Queues ----

enum class QueueKind : std::uint8_t
{
  Direct,  // play one named opponent (or a named lobby): queue.target is their connect code
  Casual,  // strangers, unrated
  Ranked,  // strangers, rated
};
const char* QueueKindName(QueueKind kind) noexcept;
std::optional<QueueKind> ParseQueueKind(std::string_view text) noexcept;

// Teams x team size: "1v1" (2 x 1), "2v2" (2 x 2), "1v1v1" (3 x 1), "1v1v1v1" (4 x 1).
struct Format
{
  int teams = 2;
  int teamSize = 1;

  int Players() const noexcept { return teams * teamSize; }
  std::string ToString() const;
  static std::optional<Format> Parse(std::string_view text);
  friend bool operator==(const Format& a, const Format& b) noexcept
  {
    return a.teams == b.teams && a.teamSize == b.teamSize;
  }
  friend bool operator!=(const Format& a, const Format& b) noexcept { return !(a == b); }
};
inline constexpr Format kOneVsOne{2, 1};
inline constexpr Format kTwoVsTwo{2, 2};

struct Queue
{
  QueueKind kind = QueueKind::Casual;
  Format format = kOneVsOne;
  // Direct only: the canonical connect code of the opponent (1v1) or of the lobby's anchor player.
  std::string target;
  // A named rule set within the queue (e.g. "singles", "doubles-legacy"). Empty: the default.
  std::string ruleset;
};

// ---- What is being played ----

struct GameIdentity
{
  std::string id;       // the game's identifier (a title or product id), e.g. "GAME01"
  int revision = 0;     // the game's revision / release the session plays as
  std::string mod;      // a mod's id, or empty for the unmodified game
  std::string modVersion;

  friend bool operator==(const GameIdentity& a, const GameIdentity& b) noexcept
  {
    return a.id == b.id && a.revision == b.revision && a.mod == b.mod &&
           a.modVersion == b.modVersion;
  }
  friend bool operator!=(const GameIdentity& a, const GameIdentity& b) noexcept { return !(a == b); }
};

struct ClientInfo
{
  std::string name;      // identifies the client program; pick one unlikely to collide
  std::string version;
  std::string platform;  // "windows", "macos", "linux", "android", ...
};

// A session (netcode) protocol a client can play the match over, with the key that must be equal
// on every side (a build / data fingerprint). Players who share an offer exactly can connect over
// it. See README.md, "Naming".
struct SessionOffer
{
  std::string protocol;  // the session protocol's name, chosen by its owner
  int version = 0;
  std::string key;

  friend bool operator==(const SessionOffer& a, const SessionOffer& b) noexcept
  {
    return a.protocol == b.protocol && a.version == b.version && a.key == b.key;
  }
  friend bool operator!=(const SessionOffer& a, const SessionOffer& b) noexcept { return !(a == b); }
};

// ---- Network ----

enum class EndpointKind : std::uint8_t
{
  Host,   // an address on one of the machine's own interfaces (LAN)
  Srflx,  // the public address a server saw (server-reflexive)
  Relay,  // an address on a relay (TURN) the client holds an allocation on
};
const char* EndpointKindName(EndpointKind kind) noexcept;
std::optional<EndpointKind> ParseEndpointKind(std::string_view text) noexcept;

struct Endpoint
{
  EndpointKind kind = EndpointKind::Host;
  std::string address;  // "1.2.3.4:41000" or "[2001:db8::1]:41000"

  friend bool operator==(const Endpoint& a, const Endpoint& b) noexcept
  {
    return a.kind == b.kind && a.address == b.address;
  }
};

struct HostPort
{
  std::string host;  // without brackets
  std::uint16_t port = 0;
  bool ipv4 = false;  // host is an IPv4 literal
  bool ipv6 = false;  // host is an IPv6 literal
};
// "1.2.3.4:5", "[::1]:5" or "name.example:5". Port 1-65535.
std::optional<HostPort> ParseHostPort(std::string_view text);
// An IP literal with a port (no host names).
bool IsIpEndpoint(std::string_view text);
// An IP endpoint another player may be sent to: an IP literal with a port whose address is a
// unicast address of some other machine. Refuses loopback, unspecified (0.0.0.0/8, ::), link-local
// (169.254/16, fe80::/10), multicast (224/4, ff00::/8), reserved and broadcast (240/4), and
// IPv4-compatible / IPv4-mapped IPv6 forms of those. Private LAN ranges are allowed (players on one
// network connect over them). Every endpoint in a netmatch message must pass this.
bool IsPeerEndpoint(std::string_view text);

struct NetworkInfo
{
  std::vector<Endpoint> candidates;
  std::string region;  // the client's own guess, e.g. "na-east"; the matchmaker may override
  std::vector<std::pair<std::string, int>> pingsMs;  // measured round trips to regions
  bool relayOnly = false;  // the player asked not to reveal its addresses to peers
};

// ---- People ----

struct Rating
{
  std::string system = "elo";
  double value = 0;
  double deviation = 0;
};

struct Auth
{
  // How the matchmaker authenticates the player: "bearer" (a session or service token), "none"
  // (development servers only), or any scheme a matchmaker and its clients agree on.
  std::string scheme;
  std::string token;  // secret: never log it (see RedactForLog in codec.h)
};

struct PlayerIdentity
{
  std::string id;           // the account's stable id on the matchmaker
  std::string displayName;
  std::string connectCode;  // canonical, e.g. "ABC#123"; empty when the account has none
  Auth auth;
};

// Players who queue together and must be on one team.
struct Party
{
  std::string id;
  int size = 1;
};

// ---- Messages' payloads ----

struct Ticket
{
  std::string requestId;  // chosen by the client; echoed by the server's reply
  PlayerIdentity player;
  Queue queue;
  std::optional<Party> party;
  GameIdentity game;
  ClientInfo client;
  std::vector<SessionOffer> sessions;  // most preferred first
  std::optional<Rating> rating;        // a hint; the matchmaker's own rating wins
  NetworkInfo network;
  std::vector<std::string> avoid;      // player ids not to be matched with
  bool requeue = false;                // a search restarted after a match fell apart
  json::Object profile;                // forwarded verbatim to the other players of the match
  json::Object ext;                    // vendor data for the matchmaker only, keyed by vendor
};

struct MatchPlayer
{
  int seat = 0;  // 1-based: the in-game port
  int team = 0;  // 0-based
  std::string id;
  std::string displayName;
  std::string connectCode;
  std::optional<Rating> rating;
  std::vector<Endpoint> endpoints;  // best first
  json::Object profile;             // the player's ticket profile
  // What this player runs and can speak, from its ticket. Players of different clients are matched
  // together; these tell each client what it is connecting to.
  ClientInfo client;
  std::vector<SessionOffer> sessions;
};

enum class RendezvousKind : std::uint8_t
{
  Direct,   // connect to the players' endpoints yourselves (e.g. UDP hole punching)
  UdpMesh,  // register with a UDP rendezvous server, which sends every endpoint (udp-mesh/1)
  Room,     // join a relay room by code (and URL)
};
const char* RendezvousKindName(RendezvousKind kind) noexcept;
std::optional<RendezvousKind> ParseRendezvousKind(std::string_view text) noexcept;

struct Rendezvous
{
  RendezvousKind kind = RendezvousKind::Direct;
  std::string address;  // udp-mesh: "host:port" of the rendezvous server
  std::string token;    // udp-mesh / room: this player's credential (secret)
  std::string room;     // room: the room code
  std::string url;      // room: where the room lives (wss:// or https://), optional
};

struct Assignment
{
  std::string matchId;
  Queue queue;
  GameIdentity game;
  // The offer every player shares, chosen by the matchmaker; absent when the players' clients have
  // none in common (a mixed-client match: the clients settle the connection themselves).
  std::optional<SessionOffer> session;
  int localSeat = 0;     // the seat of the player this assignment was sent to
  int hostSeat = 1;      // the seat that hosts / coordinates the session
  std::vector<MatchPlayer> players;
  Rendezvous rendezvous;
  json::Value rules;     // the match's rules (object) or null; see README.md, "Rules"
  TimeMs expiresAtMs = 0;  // connect before this, or treat the match as abandoned
  json::Object ext;

  const MatchPlayer* BySeat(int seat) const noexcept;
  const MatchPlayer* Local() const noexcept { return BySeat(localSeat); }
  const MatchPlayer* Host() const noexcept { return BySeat(hostSeat); }
  bool IsHost() const noexcept { return localSeat == hostSeat; }
};

// ---- Errors ----

enum class ErrorCode : std::uint8_t
{
  Unknown,           // a code this build does not know (see Error::codeText)
  BadRequest,        // the message is malformed or breaks a rule of the spec
  Unauthorized,      // missing or wrong credentials
  Banned,
  OutdatedClient,    // the client must update (Error::latestVersion)
  UnsupportedQueue,  // the server does not run this queue / format / game
  Incompatible,      // a direct opponent was found but plays a different game
  NotFound,          // a direct target code does not exist
  Expired,           // the ticket lived past its expiry
  Replaced,          // a newer ticket from the same player replaced this one
  RateLimited,       // try again after Error::retryAfterMs
  MatchAborted,      // a matched player left before the match began; search again
  ServerError,
  // Local to a client: never sent by a server.
  Timeout,
  Disconnected,
  ProtocolError,
};
const char* ErrorCodeName(ErrorCode code) noexcept;
ErrorCode ParseErrorCode(std::string_view text) noexcept;

struct Error
{
  ErrorCode code = ErrorCode::ServerError;
  std::string codeText;  // the wire code; set for Unknown, else may be empty
  std::string message;   // for people; at most 120 characters is shown in game
  std::optional<TimeMs> retryAfterMs;
  std::string latestVersion;
  std::string requestId;
  std::string ticketId;

  static Error Make(ErrorCode code, std::string message);
  std::string Code() const;  // the wire code
};
}  // namespace netmatch
