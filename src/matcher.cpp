// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/matcher.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

#include "netmatch/codec.h"
#include "netmatch/compat.h"
#include "random.h"

namespace netmatch
{
namespace
{
// Index keys. '\n' cannot occur in any of the parts (they are idents or connect codes).
std::string PoolKey(const Ticket& t)
{
  std::string key = QueueKindName(t.queue.kind);
  for (const std::string* part : {&t.queue.ruleset, &t.game.id, &t.game.mod, &t.game.modVersion})
  {
    key.push_back('\n');
    key += *part;
  }
  key.push_back('\n');
  key += t.queue.format.ToString();
  key.push_back('\n');
  key += std::to_string(t.game.revision);
  return key;
}

std::string LobbyKey(const Ticket& t)
{
  return t.queue.format.ToString() + "\n" + t.queue.target;
}

bool IsDirectPair(const Ticket& t)
{
  return t.queue.kind == QueueKind::Direct && t.queue.format.Players() == 2;
}
}  // namespace

Matcher::Matcher(MatcherConfig config) : m_config(std::move(config)) {}

std::string Matcher::NewTicketId()
{
  return m_config.newTicketId ? m_config.newTicketId() : "t" + detail::RandomHex(8);
}

std::string Matcher::NewMatchId()
{
  return m_config.newMatchId ? m_config.newMatchId() : "m" + detail::RandomHex(8);
}

std::string Matcher::NewToken()
{
  return m_config.newToken ? m_config.newToken() : detail::RandomHex(16);
}

void Matcher::Fail(const Entry& e, ErrorCode code, std::string message,
                   std::vector<MatcherEvent>* events)
{
  MatcherEvent ev;
  ev.ticketId = e.ticketId;
  ev.error = Error::Make(code, std::move(message));
  ev.error->ticketId = e.ticketId;
  events->push_back(std::move(ev));
}

void Matcher::Insert(Entry entry)
{
  const std::uint64_t order = entry.order;
  const Ticket& t = entry.ticket;
  if (IsDirectPair(t))
  {
    entry.pool = t.player.connectCode;
    m_direct_pairs.insert(order);
    m_by_code[entry.pool].insert(order);
  }
  else if (t.queue.kind == QueueKind::Direct)
  {
    entry.pool = LobbyKey(t);
    m_lobbies[entry.pool].insert(order);
  }
  else
  {
    entry.pool = PoolKey(t);
    m_pools[entry.pool].insert(order);
  }
  m_by_ticket[entry.ticketId] = order;
  m_by_player[t.player.id] = order;
  m_entries.emplace(order, std::move(entry));
}

void Matcher::Remove(std::uint64_t order)
{
  const auto it = m_entries.find(order);
  if (it == m_entries.end())
    return;
  const Entry& e = it->second;
  const auto erase_from = [order](auto& index, const std::string& key) {
    const auto found = index.find(key);
    if (found == index.end())
      return;
    found->second.erase(order);
    if (found->second.empty())
      index.erase(found);
  };
  if (IsDirectPair(e.ticket))
  {
    m_direct_pairs.erase(order);
    erase_from(m_by_code, e.pool);
  }
  else if (e.ticket.queue.kind == QueueKind::Direct)
  {
    erase_from(m_lobbies, e.pool);
  }
  else
  {
    erase_from(m_pools, e.pool);
  }
  m_by_ticket.erase(e.ticketId);
  const auto player = m_by_player.find(e.ticket.player.id);
  if (player != m_by_player.end() && player->second == order)
    m_by_player.erase(player);
  m_entries.erase(it);
}

void Matcher::RemoveAll(const Finished& finished)
{
  for (const std::uint64_t order : finished)
    Remove(order);
}

SubmitResult Matcher::Submit(Ticket ticket, const VerifiedPlayer& player, TimeMs now,
                             const std::string& observedAddress)
{
  SubmitResult result;
  // The server's records, not the client's claims. The credentials did their job when the server
  // authenticated the connection; the matcher has no use for them.
  ticket.player.id = player.id;
  ticket.player.displayName = player.displayName;
  ticket.player.connectCode = player.connectCode;
  ticket.player.auth = {"none", ""};
  ticket.rating = player.rating;
  const std::string invalid = ValidateTicket(ticket);
  if (!invalid.empty())
  {
    result.error = Error::Make(ErrorCode::BadRequest, invalid);
    result.error->requestId = ticket.requestId;
    return result;
  }
  // One search per account: a new ticket replaces the old one. Replacing never needs room.
  const auto previous = m_by_player.find(ticket.player.id);
  if (previous == m_by_player.end() && m_entries.size() >= m_config.maxQueuedTickets)
  {
    result.error = Error::Make(ErrorCode::RateLimited, "The matchmaker is full. Try again soon.");
    result.error->requestId = ticket.requestId;
    result.error->retryAfterMs = 10'000;
    return result;
  }
  if (previous != m_by_player.end())
  {
    const std::uint64_t order = previous->second;
    Fail(m_entries.at(order), ErrorCode::Replaced,
         "A newer search from this account replaced this one.", &m_pending);
    Remove(order);
  }

  Entry e;
  e.ticketId = NewTicketId();
  e.ticket = std::move(ticket);
  e.submittedMs = now;
  e.expiresAtMs = now + m_config.ticketTtlMs;
  e.observed = IsPeerEndpoint(observedAddress) ? observedAddress : std::string();
  e.order = m_next_order++;
  e.avoid.insert(e.ticket.avoid.begin(), e.ticket.avoid.end());
  result.ticketId = e.ticketId;
  result.expiresAtMs = e.expiresAtMs;
  Insert(std::move(e));
  return result;
}

bool Matcher::Cancel(const std::string& ticketId, const std::string& playerId)
{
  const auto it = m_by_ticket.find(ticketId);
  if (it == m_by_ticket.end())
    return false;
  if (m_entries.at(it->second).ticket.player.id != playerId)
    return false;
  Remove(it->second);
  return true;
}

std::vector<MatcherEvent> Matcher::Tick(TimeMs now)
{
  std::vector<MatcherEvent> events = std::move(m_pending);
  m_pending.clear();

  for (auto it = m_matches.begin(); it != m_matches.end();)
    it = now >= it->second.expiresAtMs ? m_matches.erase(it) : std::next(it);

  Finished finished;
  for (const auto& [order, e] : m_entries)
  {
    if (now >= e.expiresAtMs)
    {
      Fail(e, ErrorCode::Expired, "The search expired.", &events);
      finished.insert(order);
    }
  }
  RemoveAll(finished);
  finished.clear();
  MatchDirect(now, &finished, &events);
  RemoveAll(finished);
  finished.clear();
  MatchQueues(now, &finished, &events);
  RemoveAll(finished);
  return events;
}

DeclineResult Matcher::Decline(const std::string& matchId, const std::string& playerId,
                              const std::string& reason, TimeMs now)
{
  DeclineResult result;
  result.reply.matchId = matchId;
  result.reply.reason = reason.empty() ? decline::kQuit : reason;
  result.reply.playerId = playerId;

  auto it = m_matches.find(matchId);
  if (it == m_matches.end() || now >= it->second.expiresAtMs)
    return result;  // unknown or over: nothing to abort
  LiveMatch& match = it->second;
  const bool member =
      std::any_of(match.players.begin(), match.players.end(),
                  [&](const auto& p) { return p.first == playerId; });
  if (!member || match.aborted)
    return result;  // not this caller's match, or already aborted: tell only the caller

  match.aborted = true;
  for (const auto& [id, ticket] : match.players)
  {
    if (id == playerId)
      continue;
    MatcherEvent ev;
    ev.ticketId = ticket;
    ev.aborted = result.reply;
    result.others.push_back(std::move(ev));
  }
  return result;
}

std::optional<QueueStatus> Matcher::Status(const std::string& ticketId, TimeMs now) const
{
  const auto it = m_by_ticket.find(ticketId);
  if (it == m_by_ticket.end())
    return std::nullopt;
  const Entry& self = m_entries.at(it->second);
  QueueStatus s;
  s.waitedMs = std::max<TimeMs>(0, now - self.submittedMs);
  if (self.ticket.queue.kind == QueueKind::Direct)
  {
    s.searching = 1;
    return s;
  }
  const auto pool = m_pools.find(self.pool);
  s.searching = pool == m_pools.end() ? 1 : static_cast<int>(pool->second.size());
  return s;
}

double Matcher::RatingOf(const Entry& e) const
{
  return e.ticket.rating ? e.ticket.rating->value : m_config.defaultRating;
}

double Matcher::WindowOf(const Entry& e, TimeMs now) const
{
  const double waited_s = static_cast<double>(std::max<TimeMs>(0, now - e.submittedMs)) / 1000.0;
  return std::min(m_config.maxRatingWindow,
                  m_config.initialRatingWindow + m_config.ratingWindowPerSecond * waited_s);
}

bool Matcher::Fits(const std::vector<const Entry*>& group, const std::vector<const Entry*>& unit,
                   TimeMs now) const
{
  // Every ticket here is from one pool (same queue and game); the index guarantees it.
  const Ticket& base = group.front()->ticket;
  for (const Entry* u : unit)
  {
    const Ticket& t = u->ticket;
    for (const Entry* g : group)
    {
      const Ticket& o = g->ticket;
      if (o.player.id == t.player.id)
        return false;
      if (g->avoid.count(t.player.id) || u->avoid.count(o.player.id))
        return false;
      const std::string& ra = o.network.region;
      const std::string& rb = t.network.region;
      if (!ra.empty() && !rb.empty() && ra != rb &&
          (now - g->submittedMs < m_config.regionRelaxAfterMs ||
           now - u->submittedMs < m_config.regionRelaxAfterMs))
      {
        return false;
      }
    }
  }
  if (base.queue.kind == QueueKind::Ranked)
  {
    // The unit's mean rating must lie within the smaller of the group anchor's window and the
    // unit's own (its narrowest member's) of the group's mean rating.
    double group_sum = 0;
    for (const Entry* g : group)
      group_sum += RatingOf(*g);
    double unit_sum = 0;
    double window = WindowOf(*group.front(), now);
    for (const Entry* u : unit)
    {
      unit_sum += RatingOf(*u);
      window = std::min(window, WindowOf(*u, now));
    }
    const double diff = std::fabs(group_sum / static_cast<double>(group.size()) -
                                  unit_sum / static_cast<double>(unit.size()));
    if (diff > window)
      return false;
  }
  return true;
}

void Matcher::MatchDirect(TimeMs now, Finished* finished, std::vector<MatcherEvent>* events)
{
  // 1v1: two tickets that name each other's code. Each ticket looks up only the tickets whose own
  // code is its target (one, since codes are the server's and a player has one ticket).
  for (const std::uint64_t order : m_direct_pairs)
  {
    if (finished->count(order))
      continue;
    Entry& a = m_entries.at(order);
    const auto by_code = m_by_code.find(a.ticket.queue.target);
    if (by_code == m_by_code.end())
      continue;
    for (const std::uint64_t other : by_code->second)
    {
      if (other == order || finished->count(other))
        continue;
      Entry& b = m_entries.at(other);
      if (b.ticket.queue.target != a.ticket.player.connectCode ||
          a.ticket.player.id == b.ticket.player.id)
      {
        continue;
      }
      // Seat 1 is the older ticket.
      Entry& first = a.order < b.order ? a : b;
      Entry& second = a.order < b.order ? b : a;
      if (!SameGame(a.ticket.game, b.ticket.game))
      {
        const char* why = "Your opponent is playing a different game or game version.";
        Fail(first, ErrorCode::Incompatible, why, events);
        Fail(second, ErrorCode::Incompatible, why, events);
        finished->insert(first.order);
        finished->insert(second.order);
      }
      else
      {
        Emit({&first, &second}, {0, 1}, now, finished, events);
      }
      break;
    }
  }

  // Lobbies of three or four: everyone targets the anchor's code; the anchor targets its own.
  for (const auto& [key, orders] : m_lobbies)
  {
    std::vector<Entry*> members;
    for (const std::uint64_t order : orders)
      members.push_back(&m_entries.at(order));
    const std::string& target = members.front()->ticket.queue.target;
    const auto anchor = std::find_if(members.begin(), members.end(), [&](const Entry* e) {
      return e->ticket.player.connectCode == target;
    });
    if (anchor == members.end())
      continue;
    const Format format = (*anchor)->ticket.queue.format;
    const auto need = static_cast<std::size_t>(format.Players());
    if (members.size() < need)
      continue;
    std::vector<Entry*> group{*anchor};
    for (Entry* e : members)
    {
      if (group.size() == need)
        break;
      const bool dup = std::any_of(group.begin(), group.end(), [&](const Entry* g) {
        return g->ticket.player.id == e->ticket.player.id;
      });
      if (!dup)
        group.push_back(e);
    }
    if (group.size() != need)
      continue;
    bool same_game = true;
    for (const Entry* e : group)
      same_game = same_game && SameGame(e->ticket.game, group[0]->ticket.game);
    if (!same_game)
    {
      for (Entry* e : group)
      {
        Fail(*e, ErrorCode::Incompatible,
             "A player in this lobby is playing a different game or game version.", events);
        finished->insert(e->order);
      }
      continue;
    }
    std::vector<int> teams;
    for (std::size_t s = 0; s < group.size(); ++s)
      teams.push_back(static_cast<int>(s) % format.teams);
    Emit(group, teams, now, finished, events);
  }
}

void Matcher::MatchQueues(TimeMs now, Finished* finished, std::vector<MatcherEvent>* events)
{
  for (const auto& [key, pool] : m_pools)
    MatchPool(pool, now, finished, events);
}

void Matcher::MatchPool(const std::set<std::uint64_t>& pool, TimeMs now, Finished* finished,
                        std::vector<MatcherEvent>* events)
{
  struct Unit
  {
    std::vector<Entry*> members;
    std::uint64_t order = 0;
    bool requeue = false;
    double mean = 0;
  };
  std::vector<Unit> units;
  std::map<std::string, std::vector<Entry*>> parties;
  for (const std::uint64_t order : pool)
  {
    Entry& e = m_entries.at(order);
    if (e.ticket.party)
      parties[e.ticket.party->id].push_back(&e);
    else
      units.push_back(Unit{{&e}, e.order, e.ticket.requeue, RatingOf(e)});
  }
  for (auto& [id, members] : parties)
  {
    const auto size = static_cast<std::size_t>(members.front()->ticket.party->size);
    if (members.size() < size)
      continue;  // the rest of the party has not queued yet
    Unit u;
    for (Entry* e : members)
    {
      if (u.members.size() == size)
        break;
      if (e->ticket.party->size == members.front()->ticket.party->size)
        u.members.push_back(e);
    }
    if (u.members.size() != size)
      continue;
    u.order = u.members.front()->order;
    double sum = 0;
    for (const Entry* e : u.members)
    {
      u.requeue = u.requeue || e->ticket.requeue;
      sum += RatingOf(*e);
    }
    u.mean = sum / static_cast<double>(size);
    units.push_back(std::move(u));
  }
  if (units.empty())
    return;
  // Requeued searches first (their last match fell apart), then oldest first.
  std::stable_sort(units.begin(), units.end(), [](const Unit& a, const Unit& b) {
    if (a.requeue != b.requeue)
      return a.requeue;
    return a.order < b.order;
  });

  const Ticket& sample = units.front().members.front()->ticket;
  const Format format = sample.queue.format;
  const auto need = static_cast<std::size_t>(format.Players());
  const bool ranked = sample.queue.kind == QueueKind::Ranked;
  const std::size_t n = units.size();

  // Candidates are walked in a list of the units not yet matched: in priority order, or (ranked)
  // in rating order, outwards from the anchor, nearest first. Either way at most
  // maxCandidatesPerTicket of them per anchor, so a Tick stays linear in the queue.
  std::vector<std::size_t> by_position(n);
  std::iota(by_position.begin(), by_position.end(), std::size_t{0});
  if (ranked)
  {
    std::stable_sort(by_position.begin(), by_position.end(),
                     [&](std::size_t a, std::size_t b) { return units[a].mean < units[b].mean; });
  }
  std::vector<std::size_t> position(n);
  for (std::size_t p = 0; p < n; ++p)
    position[by_position[p]] = p;
  constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
  std::vector<std::size_t> prev(n);
  std::vector<std::size_t> next(n);
  for (std::size_t p = 0; p < n; ++p)
  {
    prev[p] = p == 0 ? kNone : p - 1;
    next[p] = p + 1 == n ? kNone : p + 1;
  }
  const auto unlink = [&](std::size_t p) {
    if (prev[p] != kNone)
      next[prev[p]] = next[p];
    if (next[p] != kNone)
      prev[next[p]] = prev[p];
  };

  for (std::size_t i = 0; i < n; ++i)
  {
    if (finished->count(units[i].members.front()->order))
      continue;
    std::vector<std::size_t> picked{i};
    std::vector<const Entry*> group(units[i].members.begin(), units[i].members.end());
    const auto try_unit = [&](std::size_t j) {
      if (group.size() + units[j].members.size() > need)
        return;
      const std::vector<const Entry*> unit(units[j].members.begin(), units[j].members.end());
      if (!Fits(group, unit, now))
        return;
      picked.push_back(j);
      group.insert(group.end(), unit.begin(), unit.end());
    };

    std::size_t tried = 0;
    if (ranked)
    {
      // A unit can only join if its mean rating is within (players - 1) windows of the anchor's:
      // each joining unit is within one window of the group's mean at the time.
      const double anchor = units[i].mean;
      const double reach =
          static_cast<double>(need - 1) * WindowOf(*units[i].members.front(), now);
      std::size_t left = prev[position[i]];
      std::size_t right = next[position[i]];
      while (group.size() < need && tried < m_config.maxCandidatesPerTicket)
      {
        const double dl = left == kNone ? HUGE_VAL : anchor - units[by_position[left]].mean;
        const double dr = right == kNone ? HUGE_VAL : units[by_position[right]].mean - anchor;
        if (std::min(dl, dr) > reach)
          break;
        std::size_t p;
        if (dl <= dr)
        {
          p = left;
          left = prev[left];
        }
        else
        {
          p = right;
          right = next[right];
        }
        ++tried;
        try_unit(by_position[p]);
      }
    }
    else
    {
      for (std::size_t p = next[position[i]];
           p != kNone && group.size() < need && tried < m_config.maxCandidatesPerTicket;
           p = next[p])
      {
        ++tried;
        try_unit(by_position[p]);
      }
    }
    if (group.size() != need)
      continue;

    // Teams: every unit on one team, each team exactly full, the anchor on team 0, and the
    // smallest spread of rating sums (ranked). Enumerated: at most 4 units over at most 4 teams.
    const std::size_t k = picked.size();
    std::size_t combos = 1;
    for (std::size_t u = 0; u < k; ++u)
      combos *= static_cast<std::size_t>(format.teams);
    std::vector<int> best_team;
    double best_spread = 0;
    for (std::size_t code = 0; code < combos; ++code)
    {
      std::vector<int> team_of(k);
      std::size_t rest = code;
      for (std::size_t u = 0; u < k; ++u)
      {
        team_of[u] = static_cast<int>(rest % static_cast<std::size_t>(format.teams));
        rest /= static_cast<std::size_t>(format.teams);
      }
      if (team_of[0] != 0)
        continue;
      std::vector<int> fill(static_cast<std::size_t>(format.teams), 0);
      std::vector<double> sum(static_cast<std::size_t>(format.teams), 0.0);
      for (std::size_t u = 0; u < k; ++u)
      {
        const auto t = static_cast<std::size_t>(team_of[u]);
        for (const Entry* e : units[picked[u]].members)
        {
          ++fill[t];
          sum[t] += RatingOf(*e);
        }
      }
      if (std::any_of(fill.begin(), fill.end(), [&](int c) { return c != format.teamSize; }))
        continue;
      const auto [lo, hi] = std::minmax_element(sum.begin(), sum.end());
      const double spread = ranked ? *hi - *lo : 0.0;
      if (best_team.empty() || spread < best_spread)
      {
        best_team = team_of;
        best_spread = spread;
      }
    }
    if (best_team.empty())
      continue;

    // Seats: oldest ticket first (seat 1 hosts).
    std::vector<std::pair<Entry*, int>> seated;
    for (std::size_t u = 0; u < k; ++u)
    {
      for (Entry* e : units[picked[u]].members)
        seated.emplace_back(e, best_team[u]);
    }
    std::sort(seated.begin(), seated.end(),
              [](const auto& a, const auto& b) { return a.first->order < b.first->order; });
    std::vector<Entry*> members;
    std::vector<int> teams;
    for (const auto& [e, team] : seated)
    {
      members.push_back(e);
      teams.push_back(team);
    }
    for (const std::size_t u : picked)
      unlink(position[u]);
    Emit(members, teams, now, finished, events);
  }
}

void Matcher::Emit(const std::vector<Entry*>& members, const std::vector<int>& teams, TimeMs now,
                   Finished* finished, std::vector<MatcherEvent>* events)
{
  const Ticket& first = members.front()->ticket;
  std::vector<const Ticket*> tickets;
  for (const Entry* e : members)
    tickets.push_back(&e->ticket);
  Assignment base;
  base.matchId = NewMatchId();
  base.queue = first.queue;
  base.game = first.game;
  base.session = NegotiateTickets(tickets);
  base.hostSeat = 1;
  base.rules = m_config.rules ? m_config.rules(first.queue, first.game) : json::Value();
  if (!json::IsObject(base.rules))
    base.rules = json::Value();
  base.expiresAtMs = now + m_config.assignmentTtlMs;

  const bool ranked = first.queue.kind == QueueKind::Ranked;
  for (std::size_t i = 0; i < members.size(); ++i)
  {
    const Entry& e = *members[i];
    const Ticket& t = e.ticket;
    MatchPlayer p;
    p.seat = static_cast<int>(i) + 1;
    p.team = teams[i];
    p.id = t.player.id;
    p.displayName = t.player.displayName;
    p.connectCode = t.player.connectCode;
    if (ranked)
      p.rating = t.rating ? *t.rating : Rating{"elo", m_config.defaultRating, 0};
    if (!t.network.relayOnly)
    {
      if (!e.observed.empty())
        p.endpoints.push_back(Endpoint{EndpointKind::Srflx, e.observed});
      for (const Endpoint& c : t.network.candidates)
      {
        if (std::find(p.endpoints.begin(), p.endpoints.end(), c) == p.endpoints.end() &&
            p.endpoints.size() < limits::kEndpoints)
        {
          p.endpoints.push_back(c);
        }
      }
    }
    p.profile = t.profile;
    p.client = t.client;
    p.sessions = t.sessions;
    base.players.push_back(std::move(p));
  }
  if (m_config.rendezvous)
    base.rendezvous = m_config.rendezvous(base);
  base.rendezvous.token.clear();

  for (std::size_t i = 0; i < members.size(); ++i)
  {
    const Entry& e = *members[i];
    MatcherEvent ev;
    ev.ticketId = e.ticketId;
    Assignment a = base;
    a.localSeat = static_cast<int>(i) + 1;
    a.queue = e.ticket.queue;  // each player's own view (direct: its own target)
    if (a.rendezvous.kind != RendezvousKind::Direct)
      a.rendezvous.token = NewToken();
    ev.match = std::move(a);
    events->push_back(std::move(ev));
    finished->insert(e.order);
  }

  LiveMatch live;
  live.expiresAtMs = base.expiresAtMs;
  for (const Entry* e : members)
    live.players.emplace_back(e->ticket.player.id, e->ticketId);
  m_matches[base.matchId] = std::move(live);
}
}  // namespace netmatch
