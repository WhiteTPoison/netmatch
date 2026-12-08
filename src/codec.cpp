// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/codec.h"

#include <cmath>
#include <set>

#include "netmatch/connect_code.h"

namespace netmatch
{
namespace
{
using json::Value;

constexpr std::int64_t kMaxSafeInt = 9007199254740991;  // 2^53 - 1

struct Ctx
{
  std::string error;
  bool Fail(const std::string& path, std::string_view message)
  {
    if (error.empty())
    {
      error = path;
      error += ": ";
      error += message;
    }
    return false;
  }
  bool ok() const { return error.empty(); }
};

std::string Path(std::string_view base, std::string_view key)
{
  std::string p(base);
  if (!p.empty())
    p.push_back('.');
  p.append(key);
  return p;
}

std::string Index(std::string_view base, std::size_t i)
{
  return std::string(base) + "[" + std::to_string(i) + "]";
}

enum class Text
{
  Free,       // UTF-8 without control, bidi-override or line-separator characters
  Ident,      // A-Z a-z 0-9 . _ : + -  (ids, names, versions, keys: nothing a shell or a path
              // gives meaning to, since clients may pass them on to other programs)
  Printable,  // printable ASCII without spaces, 0x21-0x7E (credentials, URLs, connect codes)
};

bool IsIdentChar(unsigned char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
         c == '_' || c == ':' || c == '+' || c == '-';
}

// Code points that are legal UTF-8 but can make shown text lie about itself: C1 controls, the
// bidi embedding / override / isolate controls, LRM / RLM, and the line / paragraph separators.
bool HasDeceptiveCodePoint(std::string_view s)
{
  for (std::size_t i = 0; i + 1 < s.size(); ++i)
  {
    const auto b0 = static_cast<unsigned char>(s[i]);
    const auto b1 = static_cast<unsigned char>(s[i + 1]);
    if (b0 == 0xC2 && b1 >= 0x80 && b1 <= 0x9F)  // U+0080-U+009F
      return true;
    if (b0 == 0xE2 && i + 2 < s.size())
    {
      const auto b2 = static_cast<unsigned char>(s[i + 2]);
      if (b1 == 0x80 && ((b2 >= 0x8E && b2 <= 0x8F) || (b2 >= 0xA8 && b2 <= 0xAE)))
        return true;  // U+200E-U+200F, U+2028-U+202E
      if (b1 == 0x81 && b2 >= 0xA6 && b2 <= 0xA9)
        return true;  // U+2066-U+2069
    }
  }
  return false;
}

bool CheckText(std::string_view s, Text rule)
{
  for (const char ch : s)
  {
    const auto c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c == 0x7F)
      return false;
    if (rule == Text::Ident && !IsIdentChar(c))
      return false;
    if (rule == Text::Printable && (c == 0x20 || c > 0x7E))
      return false;
  }
  if (rule != Text::Free)
    return true;
  return json::IsValidUtf8(s) && !HasDeceptiveCodePoint(s);
}

bool IsProtocolName(std::string_view s)
{
  if (s.empty() || s.size() > limits::kShortText)
    return false;
  for (const char c : s)
  {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
      return false;
  }
  return true;
}

const Value* Member(const Value& obj, std::string_view key)
{
  const Value* v = json::Find(obj, key);
  return v && !json::IsNull(*v) ? v : nullptr;  // null means absent
}

bool ReadString(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
                std::string* out, bool required, std::size_t max, Text rule)
{
  const std::string p = Path(path, key);
  const Value* v = Member(obj, key);
  out->clear();
  if (!v)
    return required ? c.Fail(p, "is required") : true;
  if (!json::IsString(*v))
    return c.Fail(p, "must be a string");
  const std::string& s = json::AsString(*v);
  if (required && s.empty())
    return c.Fail(p, "must not be empty");
  if (s.size() > max)
    return c.Fail(p, "is too long");
  if (!CheckText(s, rule))
    return c.Fail(p, "contains characters that are not allowed");
  *out = s;
  return true;
}

bool ReadInt(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
             std::int64_t* out, bool required, std::int64_t lo, std::int64_t hi)
{
  const std::string p = Path(path, key);
  const Value* v = Member(obj, key);
  if (!v)
    return required ? c.Fail(p, "is required") : true;
  if (!json::IsNumber(*v) || std::floor(json::AsNumber(*v)) != json::AsNumber(*v))
    return c.Fail(p, "must be an integer");
  const double d = json::AsNumber(*v);
  if (d < static_cast<double>(lo) || d > static_cast<double>(hi))
    return c.Fail(p, "is out of range");
  *out = static_cast<std::int64_t>(d);
  return true;
}

template <typename T>
bool ReadIntAs(Ctx& c, const Value& obj, std::string_view key, const std::string& path, T* out,
               bool required, std::int64_t lo, std::int64_t hi)
{
  std::int64_t v = static_cast<std::int64_t>(*out);
  if (!ReadInt(c, obj, key, path, &v, required, lo, hi))
    return false;
  *out = static_cast<T>(v);
  return true;
}

bool ReadNumber(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
                double* out, bool required, double lo, double hi)
{
  const std::string p = Path(path, key);
  const Value* v = Member(obj, key);
  if (!v)
    return required ? c.Fail(p, "is required") : true;
  if (!json::IsNumber(*v))
    return c.Fail(p, "must be a number");
  const double d = json::AsNumber(*v);
  if (!(d >= lo && d <= hi))
    return c.Fail(p, "is out of range");
  *out = d;
  return true;
}

bool ReadBool(Ctx& c, const Value& obj, std::string_view key, const std::string& path, bool* out)
{
  const Value* v = Member(obj, key);
  if (!v)
    return true;
  if (!json::IsBool(*v))
    return c.Fail(Path(path, key), "must be a boolean");
  *out = json::AsBool(*v);
  return true;
}

// An optional object member kept as raw JSON (profile, ext, rules).
bool ReadBlob(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
              json::Object* out, std::size_t max_bytes)
{
  const Value* v = Member(obj, key);
  out->clear();
  if (!v)
    return true;
  if (!json::IsObject(*v))
    return c.Fail(Path(path, key), "must be an object");
  if (json::Serialize(*v).size() > max_bytes)
    return c.Fail(Path(path, key), "is too large");
  *out = json::AsObject(*v);
  return true;
}

const Value* ReadObject(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
                        bool required)
{
  const Value* v = Member(obj, key);
  if (!v)
  {
    if (required)
      c.Fail(Path(path, key), "is required");
    return nullptr;
  }
  if (!json::IsObject(*v))
  {
    c.Fail(Path(path, key), "must be an object");
    return nullptr;
  }
  return v;
}

const json::Array* ReadArray(Ctx& c, const Value& obj, std::string_view key,
                             const std::string& path, bool required, std::size_t min,
                             std::size_t max)
{
  static const json::Array kEmpty;
  const Value* v = Member(obj, key);
  if (!v)
  {
    if (required || min > 0)
    {
      c.Fail(Path(path, key), "is required");
      return nullptr;
    }
    return &kEmpty;
  }
  if (!json::IsArray(*v))
  {
    c.Fail(Path(path, key), "must be an array");
    return nullptr;
  }
  const json::Array& a = json::AsArray(*v);
  if (a.size() < min)
  {
    c.Fail(Path(path, key), min == 1 ? "must not be empty" : "has too few entries");
    return nullptr;
  }
  if (a.size() > max)
  {
    c.Fail(Path(path, key), "has too many entries");
    return nullptr;
  }
  return &a;
}

bool ReadConnectCode(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
                     std::string* out, bool required)
{
  if (!ReadString(c, obj, key, path, out, required, 32, Text::Printable))
    return false;
  if (!out->empty() && !IsCanonicalConnectCode(*out))
    return c.Fail(Path(path, key), "must be a canonical connect code (e.g. \"ABC#123\")");
  return true;
}

// ---- Parts ----

bool ParseQueue(Ctx& c, const Value& v, const std::string& path, Queue* q)
{
  std::string kind;
  if (!ReadString(c, v, "kind", path, &kind, true, 16, Text::Ident))
    return false;
  const auto k = ParseQueueKind(kind);
  if (!k)
    return c.Fail(Path(path, "kind"), "is not a known queue kind");
  q->kind = *k;

  std::string format;
  if (!ReadString(c, v, "format", path, &format, true, 16, Text::Ident))
    return false;
  const auto f = Format::Parse(format);
  if (!f)
    return c.Fail(Path(path, "format"), "is not a valid format");
  q->format = *f;

  if (!ReadConnectCode(c, v, "target", path, &q->target, q->kind == QueueKind::Direct))
    return false;
  if (q->kind != QueueKind::Direct && !q->target.empty())
    return c.Fail(Path(path, "target"), "is only allowed in direct queues");
  return ReadString(c, v, "ruleset", path, &q->ruleset, false, limits::kShortText, Text::Ident);
}

bool ParseGame(Ctx& c, const Value& v, const std::string& path, GameIdentity* g)
{
  if (!ReadString(c, v, "id", path, &g->id, true, 16, Text::Ident) ||
      !ReadIntAs(c, v, "revision", path, &g->revision, false, 0, 65535) ||
      !ReadString(c, v, "mod", path, &g->mod, false, limits::kShortText, Text::Ident) ||
      !ReadString(c, v, "modVersion", path, &g->modVersion, false, limits::kShortText,
                  Text::Ident))
  {
    return false;
  }
  if (g->mod.empty() && !g->modVersion.empty())
    return c.Fail(Path(path, "modVersion"), "needs game.mod");
  return true;
}

bool ParseClient(Ctx& c, const Value& v, const std::string& path, ClientInfo* ci)
{
  return ReadString(c, v, "name", path, &ci->name, true, limits::kShortText, Text::Ident) &&
         ReadString(c, v, "version", path, &ci->version, true, limits::kShortText, Text::Ident) &&
         ReadString(c, v, "platform", path, &ci->platform, false, 32, Text::Ident);
}

bool ParseOffer(Ctx& c, const Value& v, const std::string& path, SessionOffer* o)
{
  if (!json::IsObject(v))
    return c.Fail(path, "must be an object");
  if (!ReadString(c, v, "protocol", path, &o->protocol, true, limits::kShortText, Text::Ident))
    return false;
  if (!IsProtocolName(o->protocol))
    return c.Fail(Path(path, "protocol"), "must be lower-case letters, digits, '-' or '.'");
  return ReadIntAs(c, v, "version", path, &o->version, true, 0, 0x7FFFFFFF) &&
         ReadString(c, v, "key", path, &o->key, false, limits::kSessionKey, Text::Ident);
}

bool ParseOffers(Ctx& c, const Value& v, const std::string& path, bool required,
                 std::vector<SessionOffer>* out)
{
  out->clear();
  if (!required && !Member(v, "sessions"))
    return true;
  const json::Array* sessions = ReadArray(c, v, "sessions", path, required, 1, limits::kSessions);
  if (!sessions)
    return false;
  for (std::size_t i = 0; i < sessions->size(); ++i)
  {
    SessionOffer o;
    const std::string sp = Index(Path(path, "sessions"), i);
    if (!ParseOffer(c, (*sessions)[i], sp, &o))
      return false;
    for (const SessionOffer& prev : *out)
    {
      if (prev == o)
        return c.Fail(sp, "repeats an earlier offer");
    }
    out->push_back(std::move(o));
  }
  return true;
}

bool ParseRating(Ctx& c, const Value& v, const std::string& path, Rating* r)
{
  return ReadString(c, v, "system", path, &r->system, true, 32, Text::Ident) &&
         ReadNumber(c, v, "value", path, &r->value, true, -1e9, 1e9) &&
         ReadNumber(c, v, "deviation", path, &r->deviation, false, 0, 1e9);
}

bool ParseEndpoints(Ctx& c, const Value& obj, std::string_view key, const std::string& path,
                    std::vector<Endpoint>* out)
{
  out->clear();
  const json::Array* a = ReadArray(c, obj, key, path, false, 0, limits::kEndpoints);
  if (!a)
    return false;
  const std::string base = Path(path, key);
  for (std::size_t i = 0; i < a->size(); ++i)
  {
    const Value& e = (*a)[i];
    const std::string p = Index(base, i);
    if (!json::IsObject(e))
      return c.Fail(p, "must be an object");
    Endpoint ep;
    std::string kind;
    if (!ReadString(c, e, "kind", p, &kind, true, 16, Text::Ident))
      return false;
    const auto k = ParseEndpointKind(kind);
    if (!k)
      return c.Fail(Path(p, "kind"), "is not a known endpoint kind");
    ep.kind = *k;
    if (!ReadString(c, e, "address", p, &ep.address, true, 64, Text::Printable))
      return false;
    if (!IsIpEndpoint(ep.address))
      return c.Fail(Path(p, "address"), "must be an IP address with a port");
    if (!IsPeerEndpoint(ep.address))
    {
      return c.Fail(Path(p, "address"),
                    "must be a unicast address of another machine (no loopback, unspecified, "
                    "link-local, multicast or broadcast)");
    }
    out->push_back(std::move(ep));
  }
  return true;
}

bool ParseNetwork(Ctx& c, const Value& v, const std::string& path, NetworkInfo* n)
{
  if (!ParseEndpoints(c, v, "candidates", path, &n->candidates) ||
      !ReadString(c, v, "region", path, &n->region, false, 32, Text::Ident) ||
      !ReadBool(c, v, "relayOnly", path, &n->relayOnly))
  {
    return false;
  }
  n->pingsMs.clear();
  if (const Value* pings = ReadObject(c, v, "pingsMs", path, false))
  {
    const std::string p = Path(path, "pingsMs");
    if (json::AsObject(*pings).size() > limits::kPings)
      return c.Fail(p, "has too many entries");
    for (const json::Member& m : json::AsObject(*pings))
    {
      if (m.first.empty() || m.first.size() > 32 || !CheckText(m.first, Text::Ident))
        return c.Fail(p, "has an invalid region name");
      std::int64_t ms = 0;
      if (!ReadInt(c, *pings, m.first, p, &ms, true, 0, 60000))
        return false;
      n->pingsMs.emplace_back(m.first, static_cast<int>(ms));
    }
  }
  return c.ok();
}

bool ParsePlayerIdentity(Ctx& c, const Value& v, const std::string& path, PlayerIdentity* p)
{
  if (!ReadString(c, v, "id", path, &p->id, true, limits::kId, Text::Ident) ||
      !ReadString(c, v, "displayName", path, &p->displayName, false, limits::kDisplayName,
                  Text::Free) ||
      !ReadConnectCode(c, v, "connectCode", path, &p->connectCode, false))
  {
    return false;
  }
  const Value* auth = ReadObject(c, v, "auth", path, true);
  if (!auth)
    return false;
  const std::string ap = Path(path, "auth");
  if (!ReadString(c, *auth, "scheme", ap, &p->auth.scheme, true, 32, Text::Ident))
    return false;
  return ReadString(c, *auth, "token", ap, &p->auth.token, p->auth.scheme != "none",
                    limits::kToken, Text::Printable);
}

bool ParseTicketBody(Ctx& c, const Value& v, const std::string& path, Ticket* t)
{
  if (!ReadString(c, v, "requestId", path, &t->requestId, true, limits::kId, Text::Ident))
    return false;

  const Value* player = ReadObject(c, v, "player", path, true);
  if (!player || !ParsePlayerIdentity(c, *player, Path(path, "player"), &t->player))
    return false;
  const Value* queue = ReadObject(c, v, "queue", path, true);
  if (!queue || !ParseQueue(c, *queue, Path(path, "queue"), &t->queue))
    return false;

  t->party.reset();
  if (const Value* party = ReadObject(c, v, "party", path, false))
  {
    Party pt;
    const std::string pp = Path(path, "party");
    if (!ReadString(c, *party, "id", pp, &pt.id, true, limits::kId, Text::Ident) ||
        !ReadIntAs(c, *party, "size", pp, &pt.size, true, 2, kMaxPlayers))
    {
      return false;
    }
    t->party = std::move(pt);
  }
  else if (!c.error.empty())
  {
    return false;
  }

  const Value* game = ReadObject(c, v, "game", path, true);
  if (!game || !ParseGame(c, *game, Path(path, "game"), &t->game))
    return false;
  const Value* client = ReadObject(c, v, "client", path, true);
  if (!client || !ParseClient(c, *client, Path(path, "client"), &t->client))
    return false;

  if (!ParseOffers(c, v, path, true, &t->sessions))
    return false;

  t->rating.reset();
  if (const Value* rating = ReadObject(c, v, "rating", path, false))
  {
    Rating r;
    if (!ParseRating(c, *rating, Path(path, "rating"), &r))
      return false;
    t->rating = std::move(r);
  }
  else if (!c.error.empty())
  {
    return false;
  }

  t->network = {};
  if (const Value* network = ReadObject(c, v, "network", path, false))
  {
    if (!ParseNetwork(c, *network, Path(path, "network"), &t->network))
      return false;
  }
  else if (!c.error.empty())
  {
    return false;
  }

  const json::Array* avoid = ReadArray(c, v, "avoid", path, false, 0, limits::kAvoid);
  if (!avoid)
    return false;
  t->avoid.clear();
  for (std::size_t i = 0; i < avoid->size(); ++i)
  {
    const Value& a = (*avoid)[i];
    const std::string ap = Index(Path(path, "avoid"), i);
    if (!json::IsString(a) || json::AsString(a).empty() || json::AsString(a).size() > limits::kId ||
        !CheckText(json::AsString(a), Text::Ident))
    {
      return c.Fail(ap, "must be a player id");
    }
    t->avoid.push_back(json::AsString(a));
  }

  t->requeue = false;
  if (!ReadBool(c, v, "requeue", path, &t->requeue) ||
      !ReadBlob(c, v, "profile", path, &t->profile, limits::kProfileBytes) ||
      !ReadBlob(c, v, "ext", path, &t->ext, limits::kBlobBytes))
  {
    return false;
  }

  // Rules across members.
  if (t->queue.kind == QueueKind::Direct)
  {
    if (t->player.connectCode.empty())
      return c.Fail(Path(path, "player.connectCode"), "is required in direct queues");
    if (t->party)
      return c.Fail(Path(path, "party"), "is not allowed in direct queues");
    if (t->queue.format.Players() == 2 && t->queue.target == t->player.connectCode)
      return c.Fail(Path(path, "queue.target"), "cannot be the player's own code in 1v1");
  }
  if (t->party && t->party->size > t->queue.format.teamSize)
    return c.Fail(Path(path, "party.size"), "is larger than a team of this format");
  return true;
}

bool ParseMatchPlayer(Ctx& c, const Value& v, const std::string& path, MatchPlayer* p)
{
  if (!json::IsObject(v))
    return c.Fail(path, "must be an object");
  if (!ReadIntAs(c, v, "seat", path, &p->seat, true, 1, kMaxPlayers) ||
      !ReadIntAs(c, v, "team", path, &p->team, true, 0, kMaxPlayers - 1) ||
      !ReadString(c, v, "id", path, &p->id, true, limits::kId, Text::Ident) ||
      !ReadString(c, v, "displayName", path, &p->displayName, false, limits::kDisplayName,
                  Text::Free) ||
      !ReadConnectCode(c, v, "connectCode", path, &p->connectCode, false) ||
      !ParseEndpoints(c, v, "endpoints", path, &p->endpoints) ||
      !ReadBlob(c, v, "profile", path, &p->profile, limits::kProfileBytes) ||
      !ParseOffers(c, v, path, false, &p->sessions))
  {
    return false;
  }
  p->client = ClientInfo{};
  if (const Value* client = ReadObject(c, v, "client", path, false))
  {
    if (!ParseClient(c, *client, Path(path, "client"), &p->client))
      return false;
  }
  else if (!c.error.empty())
  {
    return false;
  }
  p->rating.reset();
  if (const Value* rating = ReadObject(c, v, "rating", path, false))
  {
    Rating r;
    if (!ParseRating(c, *rating, Path(path, "rating"), &r))
      return false;
    p->rating = std::move(r);
  }
  return c.ok();
}

bool ParseRendezvous(Ctx& c, const Value& v, const std::string& path, Rendezvous* r)
{
  std::string kind;
  if (!ReadString(c, v, "kind", path, &kind, true, 16, Text::Ident))
    return false;
  const auto k = ParseRendezvousKind(kind);
  if (!k)
    return c.Fail(Path(path, "kind"), "is not a known rendezvous kind");
  r->kind = *k;
  const bool mesh = r->kind == RendezvousKind::UdpMesh;
  const bool room = r->kind == RendezvousKind::Room;
  if (!ReadString(c, v, "address", path, &r->address, mesh, 300, Text::Printable) ||
      !ReadString(c, v, "token", path, &r->token, mesh, limits::kToken, Text::Printable) ||
      !ReadString(c, v, "room", path, &r->room, room, limits::kId, Text::Ident) ||
      !ReadString(c, v, "url", path, &r->url, false, limits::kUrl, Text::Printable))
  {
    return false;
  }
  if (!r->address.empty() && !ParseHostPort(r->address))
    return c.Fail(Path(path, "address"), "must be host:port");
  if (!r->url.empty() && r->url.rfind("wss://", 0) != 0 && r->url.rfind("https://", 0) != 0)
    return c.Fail(Path(path, "url"), "must be a wss:// or https:// URL");
  return true;
}

bool ParseAssignmentBody(Ctx& c, const Value& v, const std::string& path, Assignment* a)
{
  if (!ReadString(c, v, "id", path, &a->matchId, true, limits::kId, Text::Ident))
    return false;
  const Value* queue = ReadObject(c, v, "queue", path, true);
  if (!queue || !ParseQueue(c, *queue, Path(path, "queue"), &a->queue))
    return false;
  const Value* game = ReadObject(c, v, "game", path, true);
  if (!game || !ParseGame(c, *game, Path(path, "game"), &a->game))
    return false;
  a->session.reset();
  if (const Value* session = ReadObject(c, v, "session", path, false))
  {
    SessionOffer o;
    if (!ParseOffer(c, *session, Path(path, "session"), &o))
      return false;
    a->session = std::move(o);
  }
  else if (!c.error.empty())
  {
    return false;
  }
  if (!ReadIntAs(c, v, "localSeat", path, &a->localSeat, true, 1, kMaxPlayers) ||
      !ReadIntAs(c, v, "hostSeat", path, &a->hostSeat, true, 1, kMaxPlayers) ||
      !ReadInt(c, v, "expiresAtMs", path, &a->expiresAtMs, true, 0, kMaxSafeInt))
  {
    return false;
  }

  const json::Array* players = ReadArray(c, v, "players", path, true, 1, kMaxPlayers);
  if (!players)
    return false;
  a->players.clear();
  for (std::size_t i = 0; i < players->size(); ++i)
  {
    MatchPlayer p;
    if (!ParseMatchPlayer(c, (*players)[i], Index(Path(path, "players"), i), &p))
      return false;
    a->players.push_back(std::move(p));
  }

  const Value* rendezvous = ReadObject(c, v, "rendezvous", path, true);
  if (!rendezvous || !ParseRendezvous(c, *rendezvous, Path(path, "rendezvous"), &a->rendezvous))
    return false;

  a->rules = Value();
  if (const Value* rules = Member(v, "rules"))
  {
    if (!json::IsObject(*rules))
      return c.Fail(Path(path, "rules"), "must be an object");
    if (json::Serialize(*rules).size() > limits::kBlobBytes)
      return c.Fail(Path(path, "rules"), "is too large");
    a->rules = *rules;
  }
  if (!ReadBlob(c, v, "ext", path, &a->ext, limits::kBlobBytes))
    return false;

  // Rules across members.
  const int n = static_cast<int>(a->players.size());
  const std::string pp = Path(path, "players");
  if (n != a->queue.format.Players())
    return c.Fail(pp, "must hold exactly the format's number of players");
  std::set<int> seats;
  std::set<std::string> ids;
  std::vector<int> team_sizes(static_cast<std::size_t>(a->queue.format.teams), 0);
  for (const MatchPlayer& p : a->players)
  {
    if (p.seat > n || !seats.insert(p.seat).second)
      return c.Fail(pp, "seats must be unique and numbered 1 to the number of players");
    if (!ids.insert(p.id).second)
      return c.Fail(pp, "player ids must be unique");
    if (p.team >= a->queue.format.teams)
      return c.Fail(pp, "a team number is outside the format");
    ++team_sizes[static_cast<std::size_t>(p.team)];
  }
  for (const int size : team_sizes)
  {
    if (size != a->queue.format.teamSize)
      return c.Fail(pp, "teams must each hold the format's team size");
  }
  if (!a->BySeat(a->localSeat))
    return c.Fail(Path(path, "localSeat"), "is not a seat of the match");
  if (!a->BySeat(a->hostSeat))
    return c.Fail(Path(path, "hostSeat"), "is not a seat of the match");
  return true;
}

// ---- Writers ----

void PutString(Value& o, std::string_view key, const std::string& s)
{
  if (!s.empty())
    json::Set(o, key, Value(s));
}

Value QueueToJson(const Queue& q)
{
  Value o = json::EmptyObject();
  json::Set(o, "kind", Value(QueueKindName(q.kind)));
  json::Set(o, "format", Value(q.format.ToString()));
  PutString(o, "target", q.target);
  PutString(o, "ruleset", q.ruleset);
  return o;
}

Value GameToJson(const GameIdentity& g)
{
  Value o = json::EmptyObject();
  json::Set(o, "id", Value(g.id));
  json::Set(o, "revision", json::Number(g.revision));
  PutString(o, "mod", g.mod);
  PutString(o, "modVersion", g.modVersion);
  return o;
}

Value ClientToJson(const ClientInfo& ci)
{
  Value client = json::EmptyObject();
  json::Set(client, "name", Value(ci.name));
  json::Set(client, "version", Value(ci.version));
  PutString(client, "platform", ci.platform);
  return client;
}

Value OfferToJson(const SessionOffer& s)
{
  Value o = json::EmptyObject();
  json::Set(o, "protocol", Value(s.protocol));
  json::Set(o, "version", json::Number(s.version));
  PutString(o, "key", s.key);
  return o;
}

Value RatingToJson(const Rating& r)
{
  Value o = json::EmptyObject();
  json::Set(o, "system", Value(r.system));
  json::Set(o, "value", Value(r.value));
  if (r.deviation != 0)
    json::Set(o, "deviation", Value(r.deviation));
  return o;
}

Value EndpointsToJson(const std::vector<Endpoint>& endpoints)
{
  Value a = json::EmptyArray();
  for (const Endpoint& e : endpoints)
  {
    Value o = json::EmptyObject();
    json::Set(o, "kind", Value(EndpointKindName(e.kind)));
    json::Set(o, "address", Value(e.address));
    json::Push(a, std::move(o));
  }
  return a;
}

void PutTicketBody(Value& o, const Ticket& t)
{
  json::Set(o, "requestId", Value(t.requestId));

  Value player = json::EmptyObject();
  json::Set(player, "id", Value(t.player.id));
  PutString(player, "displayName", t.player.displayName);
  PutString(player, "connectCode", t.player.connectCode);
  Value auth = json::EmptyObject();
  json::Set(auth, "scheme", Value(t.player.auth.scheme));
  PutString(auth, "token", t.player.auth.token);
  json::Set(player, "auth", std::move(auth));
  json::Set(o, "player", std::move(player));

  json::Set(o, "queue", QueueToJson(t.queue));
  if (t.party)
  {
    Value party = json::EmptyObject();
    json::Set(party, "id", Value(t.party->id));
    json::Set(party, "size", json::Number(t.party->size));
    json::Set(o, "party", std::move(party));
  }
  json::Set(o, "game", GameToJson(t.game));

  json::Set(o, "client", ClientToJson(t.client));

  Value sessions = json::EmptyArray();
  for (const SessionOffer& s : t.sessions)
    json::Push(sessions, OfferToJson(s));
  json::Set(o, "sessions", std::move(sessions));

  if (t.rating)
    json::Set(o, "rating", RatingToJson(*t.rating));

  const NetworkInfo& n = t.network;
  if (!n.candidates.empty() || !n.region.empty() || !n.pingsMs.empty() || n.relayOnly)
  {
    Value network = json::EmptyObject();
    if (!n.candidates.empty())
      json::Set(network, "candidates", EndpointsToJson(n.candidates));
    PutString(network, "region", n.region);
    if (!n.pingsMs.empty())
    {
      Value pings = json::EmptyObject();
      for (const auto& [region, ms] : n.pingsMs)
        json::Set(pings, region, json::Number(ms));
      json::Set(network, "pingsMs", std::move(pings));
    }
    if (n.relayOnly)
      json::Set(network, "relayOnly", Value(true));
    json::Set(o, "network", std::move(network));
  }

  if (!t.avoid.empty())
  {
    Value avoid = json::EmptyArray();
    for (const std::string& id : t.avoid)
      json::Push(avoid, Value(id));
    json::Set(o, "avoid", std::move(avoid));
  }
  if (t.requeue)
    json::Set(o, "requeue", Value(true));
  if (!t.profile.empty())
    json::Set(o, "profile", Value(t.profile));
  if (!t.ext.empty())
    json::Set(o, "ext", Value(t.ext));
}

Value AssignmentBodyToJson(const Assignment& a)
{
  Value o = json::EmptyObject();
  json::Set(o, "id", Value(a.matchId));
  json::Set(o, "queue", QueueToJson(a.queue));
  json::Set(o, "game", GameToJson(a.game));
  if (a.session)
    json::Set(o, "session", OfferToJson(*a.session));
  json::Set(o, "localSeat", json::Number(a.localSeat));
  json::Set(o, "hostSeat", json::Number(a.hostSeat));

  Value players = json::EmptyArray();
  for (const MatchPlayer& p : a.players)
  {
    Value po = json::EmptyObject();
    json::Set(po, "seat", json::Number(p.seat));
    json::Set(po, "team", json::Number(p.team));
    json::Set(po, "id", Value(p.id));
    PutString(po, "displayName", p.displayName);
    PutString(po, "connectCode", p.connectCode);
    if (p.rating)
      json::Set(po, "rating", RatingToJson(*p.rating));
    if (!p.endpoints.empty())
      json::Set(po, "endpoints", EndpointsToJson(p.endpoints));
    if (!p.profile.empty())
      json::Set(po, "profile", Value(p.profile));
    if (!p.client.name.empty())
      json::Set(po, "client", ClientToJson(p.client));
    if (!p.sessions.empty())
    {
      Value sessions = json::EmptyArray();
      for (const SessionOffer& so : p.sessions)
        json::Push(sessions, OfferToJson(so));
      json::Set(po, "sessions", std::move(sessions));
    }
    json::Push(players, std::move(po));
  }
  json::Set(o, "players", std::move(players));

  Value rv = json::EmptyObject();
  json::Set(rv, "kind", Value(RendezvousKindName(a.rendezvous.kind)));
  PutString(rv, "address", a.rendezvous.address);
  PutString(rv, "token", a.rendezvous.token);
  PutString(rv, "room", a.rendezvous.room);
  PutString(rv, "url", a.rendezvous.url);
  json::Set(o, "rendezvous", std::move(rv));

  if (json::IsObject(a.rules))
    json::Set(o, "rules", a.rules);
  json::Set(o, "expiresAtMs", Value(static_cast<double>(a.expiresAtMs)));
  if (!a.ext.empty())
    json::Set(o, "ext", Value(a.ext));
  return o;
}

Value Envelope(const char* type)
{
  Value o = json::EmptyObject();
  json::Set(o, "netmatch", json::Number(kProtocolVersion));
  json::Set(o, "type", Value(type));
  return o;
}

bool ReadTicketId(Ctx& c, const Value& v, std::string* out)
{
  return ReadString(c, v, "ticketId", "", out, true, limits::kId, Text::Ident);
}

bool EndsWith(const std::string& s, std::string_view suffix)
{
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool IsSecretName(const std::string& name)
{
  std::string lower;
  lower.reserve(name.size());
  for (const char c : name)
    lower.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
  for (const char* word : {"token", "password", "secret"})
  {
    if (EndsWith(lower, word))
      return true;
  }
  return EndsWith(lower, "_key") || EndsWith(name, "Key");
}

void RedactInPlace(Value& v)
{
  if (json::IsObject(v))
  {
    for (json::Member& m : v.get<json::Object>())
    {
      if (IsSecretName(m.first))
      {
        m.second = Value("<redacted>");
      }
      else
      {
        RedactInPlace(m.second);
      }
    }
  }
  else if (json::IsArray(v))
  {
    for (Value& e : v.get<json::Array>())
      RedactInPlace(e);
  }
}
}  // namespace

const char* MessageType(const Message& message) noexcept
{
  switch (message.index())
  {
  case 0:
    return msg::kTicketCreate;
  case 1:
    return msg::kTicketCancel;
  case 2:
    return msg::kTicketAccepted;
  case 3:
    return msg::kTicketStatus;
  case 4:
    return msg::kMatchFound;
  case 5:
    return msg::kTicketCancelled;
  case 6:
    return msg::kError;
  case 7:
    return msg::kMatchDecline;
  default:
    return msg::kMatchAborted;
  }
}

bool IsNetmatchMessage(const json::Value& value) noexcept
{
  return json::IsObject(value) && json::Contains(value, "netmatch");
}

Result<Message> DecodeValue(const json::Value& v)
{
  using R = Result<Message>;
  if (!json::IsObject(v))
    return R::Err("message must be a JSON object");
  const Value* version = json::Find(v, "netmatch");
  if (!version)
    return R::Err("netmatch: is required");
  if (!json::IsNumber(*version) || std::floor(json::AsNumber(*version)) != json::AsNumber(*version) ||
      json::AsNumber(*version) < 1)
  {
    return R::Err("netmatch: must be a positive integer");
  }
  if (json::AsNumber(*version) != kProtocolVersion)
  {
    return R::Err("netmatch: unsupported protocol version " +
                  json::Serialize(*version));
  }

  Ctx c;
  std::string type;
  if (!ReadString(c, v, "type", "", &type, true, 32, Text::Ident))
    return R::Err(c.error);

  if (type == msg::kTicketCreate)
  {
    TicketCreate m;
    if (!ParseTicketBody(c, v, "", &m.ticket))
      return R::Err(c.error);
    return R::Ok(std::move(m));
  }
  if (type == msg::kTicketCancel)
  {
    TicketCancel m;
    if (!ReadTicketId(c, v, &m.ticketId))
      return R::Err(c.error);
    return R::Ok(std::move(m));
  }
  if (type == msg::kTicketAccepted)
  {
    TicketAccepted m;
    if (!ReadString(c, v, "requestId", "", &m.requestId, true, limits::kId, Text::Ident) ||
        !ReadTicketId(c, v, &m.ticketId) ||
        !ReadInt(c, v, "expiresAtMs", "", &m.expiresAtMs, true, 0, kMaxSafeInt))
    {
      return R::Err(c.error);
    }
    return R::Ok(std::move(m));
  }
  if (type == msg::kTicketStatus)
  {
    TicketStatus m;
    std::int64_t searching = -1;
    if (!ReadTicketId(c, v, &m.ticketId) ||
        !ReadInt(c, v, "waitedMs", "", &m.waitedMs, true, 0, kMaxSafeInt) ||
        !ReadInt(c, v, "searching", "", &searching, false, 0, 1000000000))
    {
      return R::Err(c.error);
    }
    if (searching >= 0)
      m.searching = static_cast<int>(searching);
    return R::Ok(std::move(m));
  }
  if (type == msg::kMatchFound)
  {
    MatchFound m;
    if (!ReadTicketId(c, v, &m.ticketId))
      return R::Err(c.error);
    const Value* match = ReadObject(c, v, "match", "", true);
    if (!match || !ParseAssignmentBody(c, *match, "match", &m.match))
      return R::Err(c.error);
    return R::Ok(std::move(m));
  }
  if (type == msg::kTicketCancelled)
  {
    TicketCancelled m;
    if (!ReadTicketId(c, v, &m.ticketId))
      return R::Err(c.error);
    return R::Ok(std::move(m));
  }
  if (type == msg::kError)
  {
    ErrorMessage m;
    Error& e = m.error;
    if (!ReadString(c, v, "code", "", &e.codeText, true, 32, Text::Ident) ||
        !ReadString(c, v, "message", "", &e.message, false, limits::kMessageText, Text::Free) ||
        !ReadString(c, v, "latestVersion", "", &e.latestVersion, false, limits::kShortText,
                    Text::Ident) ||
        !ReadString(c, v, "requestId", "", &e.requestId, false, limits::kId, Text::Ident) ||
        !ReadString(c, v, "ticketId", "", &e.ticketId, false, limits::kId, Text::Ident))
    {
      return R::Err(c.error);
    }
    std::int64_t retry = -1;
    if (!ReadInt(c, v, "retryAfterMs", "", &retry, false, 0, kMaxSafeInt))
      return R::Err(c.error);
    if (retry >= 0)
      e.retryAfterMs = retry;
    e.code = ParseErrorCode(e.codeText);
    if (e.code != ErrorCode::Unknown)
      e.codeText.clear();
    return R::Ok(std::move(m));
  }
  if (type == msg::kMatchDecline)
  {
    MatchDecline m;
    if (!ReadString(c, v, "matchId", "", &m.matchId, true, limits::kId, Text::Ident) ||
        !ReadString(c, v, "reason", "", &m.reason, true, 32, Text::Ident))
    {
      return R::Err(c.error);
    }
    return R::Ok(std::move(m));
  }
  if (type == msg::kMatchAborted)
  {
    MatchAborted m;
    if (!ReadString(c, v, "matchId", "", &m.matchId, true, limits::kId, Text::Ident) ||
        !ReadString(c, v, "reason", "", &m.reason, true, 32, Text::Ident) ||
        !ReadString(c, v, "playerId", "", &m.playerId, false, limits::kId, Text::Ident))
    {
      return R::Err(c.error);
    }
    return R::Ok(std::move(m));
  }
  return R::Err("type: unknown message type \"" + type + "\"");
}

Result<Message> Decode(std::string_view text)
{
  if (text.size() > limits::kMessageBytes)
    return Result<Message>::Err("message is too large");
  json::ParseResult parsed = json::Parse(text);
  if (!parsed.ok())
    return Result<Message>::Err("invalid JSON: " + parsed.error);
  return DecodeValue(parsed.value);
}

json::Value ToJson(const Message& message)
{
  Value o = Envelope(MessageType(message));
  if (const auto* m = std::get_if<TicketCreate>(&message))
  {
    PutTicketBody(o, m->ticket);
  }
  else if (const auto* m1 = std::get_if<TicketCancel>(&message))
  {
    json::Set(o, "ticketId", Value(m1->ticketId));
  }
  else if (const auto* m2 = std::get_if<TicketAccepted>(&message))
  {
    json::Set(o, "requestId", Value(m2->requestId));
    json::Set(o, "ticketId", Value(m2->ticketId));
    json::Set(o, "expiresAtMs", Value(static_cast<double>(m2->expiresAtMs)));
  }
  else if (const auto* m3 = std::get_if<TicketStatus>(&message))
  {
    json::Set(o, "ticketId", Value(m3->ticketId));
    json::Set(o, "waitedMs", Value(static_cast<double>(m3->waitedMs)));
    if (m3->searching)
      json::Set(o, "searching", json::Number(*m3->searching));
  }
  else if (const auto* m4 = std::get_if<MatchFound>(&message))
  {
    json::Set(o, "ticketId", Value(m4->ticketId));
    json::Set(o, "match", AssignmentBodyToJson(m4->match));
  }
  else if (const auto* m5 = std::get_if<TicketCancelled>(&message))
  {
    json::Set(o, "ticketId", Value(m5->ticketId));
  }
  else if (const auto* m6 = std::get_if<ErrorMessage>(&message))
  {
    const Error& e = m6->error;
    json::Set(o, "code", Value(e.Code()));
    PutString(o, "message", e.message);
    if (e.retryAfterMs)
      json::Set(o, "retryAfterMs", Value(static_cast<double>(*e.retryAfterMs)));
    PutString(o, "latestVersion", e.latestVersion);
    PutString(o, "requestId", e.requestId);
    PutString(o, "ticketId", e.ticketId);
  }
  else if (const auto* m7 = std::get_if<MatchDecline>(&message))
  {
    json::Set(o, "matchId", Value(m7->matchId));
    json::Set(o, "reason", Value(m7->reason));
  }
  else if (const auto* m8 = std::get_if<MatchAborted>(&message))
  {
    json::Set(o, "matchId", Value(m8->matchId));
    json::Set(o, "reason", Value(m8->reason));
    PutString(o, "playerId", m8->playerId);
  }
  return o;
}

std::string Encode(const Message& message)
{
  return json::Serialize(ToJson(message));
}

std::string Validate(const Message& message)
{
  const std::string text = Encode(message);
  if (text.size() > limits::kMessageBytes)
    return "message is too large";
  return DecodeValue(ToJson(message)).error;
}

std::string ValidateTicket(const Ticket& ticket)
{
  return Validate(Message{TicketCreate{ticket}});
}

std::string ValidateAssignment(const Assignment& assignment)
{
  return AssignmentFromJson(AssignmentToJson(assignment)).error;
}

json::Value TicketToJson(const Ticket& ticket)
{
  Value o = json::EmptyObject();
  PutTicketBody(o, ticket);
  return o;
}

Result<Ticket> TicketFromJson(const json::Value& value)
{
  if (!json::IsObject(value))
    return Result<Ticket>::Err("ticket must be a JSON object");
  Ctx c;
  Ticket t;
  if (!ParseTicketBody(c, value, "", &t))
    return Result<Ticket>::Err(c.error);
  return Result<Ticket>::Ok(std::move(t));
}

json::Value AssignmentToJson(const Assignment& assignment)
{
  return AssignmentBodyToJson(assignment);
}

Result<Assignment> AssignmentFromJson(const json::Value& value)
{
  if (!json::IsObject(value))
    return Result<Assignment>::Err("match must be a JSON object");
  Ctx c;
  Assignment a;
  if (!ParseAssignmentBody(c, value, "", &a))
    return Result<Assignment>::Err(c.error);
  return Result<Assignment>::Ok(std::move(a));
}

std::string RedactForLog(std::string_view json_text)
{
  json::ParseResult parsed = json::Parse(json_text);
  if (!parsed.ok())
    return "<unparseable>";
  RedactInPlace(parsed.value);
  return json::Serialize(parsed.value);
}
}  // namespace netmatch
