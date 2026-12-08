// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/mesh.h"

#include <algorithm>
#include <cmath>

#include "netmatch/json.h"

namespace netmatch::mesh
{
namespace
{
using json::Value;

std::string Str(const Value& obj, std::string_view key)
{
  const Value* v = json::Find(obj, key);
  return v && json::IsString(*v) ? json::AsString(*v) : std::string();
}

Result<Value> ParseObjectOfType(std::string_view text, std::string_view type)
{
  json::ParseOptions options;
  options.max_bytes = 8 * 1024;  // a datagram
  options.max_depth = 8;
  json::ParseResult parsed = json::Parse(text, options);
  if (!parsed.ok())
    return Result<Value>::Err("invalid JSON: " + parsed.error);
  const Value* version = json::Find(parsed.value, "netmatch");
  if (!json::IsObject(parsed.value) || !version || json::AsNumber(*version, -1) != kProtocolVersion ||
      Str(parsed.value, "type") != type)
  {
    return Result<Value>::Err("not a netmatch/1 " + std::string(type) + " message");
  }
  return Result<Value>::Ok(std::move(parsed.value));
}

Value Envelope(const char* type)
{
  Value o = json::EmptyObject();
  json::Set(o, "netmatch", json::Number(kProtocolVersion));
  json::Set(o, "type", Value(type));
  return o;
}

bool ConstantTimeEqual(const std::string& a, const std::string& b)
{
  if (a.size() != b.size())
    return false;
  unsigned char diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i)
    diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}
}  // namespace

std::string EncodeRegister(const Register& r)
{
  Value o = Envelope(kRegister);
  json::Set(o, "matchId", Value(r.matchId));
  json::Set(o, "playerId", Value(r.playerId));
  json::Set(o, "token", Value(r.token));
  if (!r.localEndpoint.empty())
    json::Set(o, "localEndpoint", Value(r.localEndpoint));
  return json::Serialize(o);
}

Result<Register> DecodeRegister(std::string_view text)
{
  auto parsed = ParseObjectOfType(text, kRegister);
  if (!parsed)
    return Result<Register>::Err(parsed.error);
  Register r;
  r.matchId = Str(*parsed, "matchId");
  r.playerId = Str(*parsed, "playerId");
  r.token = Str(*parsed, "token");
  r.localEndpoint = Str(*parsed, "localEndpoint");
  if (r.matchId.empty() || r.playerId.empty() || r.token.empty())
    return Result<Register>::Err("mesh.register: matchId, playerId and token are required");
  if (!r.localEndpoint.empty() && !IsPeerEndpoint(r.localEndpoint))
    r.localEndpoint.clear();  // advisory only
  return Result<Register>::Ok(std::move(r));
}

std::string EncodeManifest(const Manifest& m)
{
  Value o = Envelope(kManifest);
  json::Set(o, "matchId", Value(m.matchId));
  Value players = json::EmptyArray();
  for (const ManifestPlayer& p : m.players)
  {
    Value po = json::EmptyObject();
    json::Set(po, "playerId", Value(p.playerId));
    json::Set(po, "seat", json::Number(p.seat));
    json::Set(po, "endpoint", Value(p.endpoint));
    json::Push(players, std::move(po));
  }
  json::Set(o, "players", std::move(players));
  return json::Serialize(o);
}

Result<Manifest> DecodeManifest(std::string_view text)
{
  auto parsed = ParseObjectOfType(text, kManifest);
  if (!parsed)
    return Result<Manifest>::Err(parsed.error);
  Manifest m;
  m.matchId = Str(*parsed, "matchId");
  const Value* players = json::Find(*parsed, "players");
  if (m.matchId.empty() || !players || !json::IsArray(*players))
    return Result<Manifest>::Err("mesh.manifest: matchId and players are required");
  for (const Value& pv : json::AsArray(*players))
  {
    ManifestPlayer p;
    p.playerId = Str(pv, "playerId");
    const Value* seat = json::Find(pv, "seat");
    p.endpoint = Str(pv, "endpoint");
    if (p.playerId.empty() || !seat || !json::IsNumber(*seat) ||
        std::floor(json::AsNumber(*seat)) != json::AsNumber(*seat) || json::AsNumber(*seat) < 1 ||
        json::AsNumber(*seat) > kMaxPlayers || !IsPeerEndpoint(p.endpoint))
    {
      return Result<Manifest>::Err("mesh.manifest: a player entry is malformed");
    }
    p.seat = static_cast<int>(json::AsNumber(*seat));
    m.players.push_back(std::move(p));
  }
  return Result<Manifest>::Ok(std::move(m));
}

bool IsMeshDatagram(std::string_view datagram) noexcept
{
  return !datagram.empty() && datagram.front() == '{';
}

// ---- server ----

MeshServer::MeshServer(SendFn send) : m_send(std::move(send))
{
}

void MeshServer::Expect(const Assignment& a)
{
  const MatchPlayer* local = a.Local();
  if (!local || a.rendezvous.token.empty())
    return;
  Match& match = m_matches[a.matchId];
  match.players = static_cast<int>(a.players.size());
  match.expiresAtMs = std::max(match.expiresAtMs, a.expiresAtMs);
  Player& p = match.byId[local->id];
  p.seat = local->seat;
  p.token = a.rendezvous.token;
}

void MeshServer::SendManifest(const std::string& matchId, const Match& match,
                              const std::string* onlyTo)
{
  Manifest m;
  m.matchId = matchId;
  for (const auto& [id, p] : match.byId)
    m.players.push_back({id, p.seat, p.endpoint});
  std::sort(m.players.begin(), m.players.end(),
            [](const ManifestPlayer& a, const ManifestPlayer& b) { return a.seat < b.seat; });
  const std::string text = EncodeManifest(m);
  if (onlyTo)
  {
    m_send(*onlyTo, text);
    return;
  }
  for (const auto& [id, p] : match.byId)
    m_send(p.endpoint, text);
}

bool MeshServer::OnDatagram(const std::string& from, std::string_view datagram, TimeMs now)
{
  auto reg = DecodeRegister(datagram);
  if (!reg)
    return false;
  if (!IsPeerEndpoint(from))
    return true;  // nothing may be sent to it, and peers could not reach it
  auto mit = m_matches.find(reg->matchId);
  if (mit == m_matches.end() || mit->second.expiresAtMs <= now)
    return true;
  Match& match = mit->second;
  auto pit = match.byId.find(reg->playerId);
  if (pit == match.byId.end() || !ConstantTimeEqual(pit->second.token, reg->token))
    return true;
  Player& player = pit->second;
  if (match.complete)
  {
    // A repeat: the manifest was lost. Endpoints are fixed once sent, and resends are limited.
    if (player.endpoint == from && player.resends < kMaxManifestResends &&
        now - player.lastManifestMs >= kManifestResendIntervalMs)
    {
      ++player.resends;
      player.lastManifestMs = now;
      SendManifest(mit->first, match, &from);
    }
    return true;
  }
  player.endpoint = from;
  if (static_cast<int>(match.byId.size()) < match.players)
    return true;
  for (const auto& [id, p] : match.byId)
  {
    if (p.endpoint.empty())
      return true;
  }
  match.complete = true;
  for (auto& [id, p] : match.byId)
    p.lastManifestMs = now;
  SendManifest(mit->first, match, nullptr);
  return true;
}

void MeshServer::Tick(TimeMs now)
{
  for (auto it = m_matches.begin(); it != m_matches.end();)
  {
    if (it->second.expiresAtMs <= now)
      it = m_matches.erase(it);
    else
      ++it;
  }
}
}  // namespace netmatch::mesh
