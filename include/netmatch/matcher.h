// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// The reference matchmaker: the standard's matching rules (README.md, "Matching") as a pure,
// single-threaded state machine with no I/O. A server feeds it tickets and the time, and sends the
// events it returns. It is what the conformance tests are written against, and a complete core for a
// small server; a large service may replace it with its own while keeping the same rules.
//
//   Matcher m(config);
//   auto r = m.Submit(ticket, verified, now, observed_address);  // -> ticket.accepted or error
//   for (auto& e : m.Tick(now)) send(e.ticketId, e);             // -> match.found / error
//   m.Cancel(ticket_id, player_id);                              // -> ticket.cancelled
//   auto d = m.Decline(match_id, player_id, reason, now);        // -> match.aborted
//
// Everything that says who a player is comes from the server, never from the message: the
// `verified` player of Submit, and the player ids given to Cancel and Decline, are what the server
// authenticated the connection as.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "netmatch/codec.h"
#include "netmatch/types.h"

namespace netmatch
{
struct MatcherConfig
{
  TimeMs ticketTtlMs = 10 * 60 * 1000;
  TimeMs assignmentTtlMs = 60 * 1000;

  // Ranked: a ticket accepts an opponent within its window, which starts at initialRatingWindow
  // and widens by ratingWindowPerSecond up to maxRatingWindow. Both sides must accept each other.
  double defaultRating = 1500;
  double initialRatingWindow = 100;
  double ratingWindowPerSecond = 10;
  double maxRatingWindow = 800;

  // Tickets that name different regions are kept apart until both have waited this long.
  TimeMs regionRelaxAfterMs = 20 * 1000;

  // Load limits. Submit refuses new tickets with rate_limited once this many are queued.
  std::size_t maxQueuedTickets = 100'000;
  // How many other tickets of its pool each waiting ticket is tried against per Tick (nearest
  // rating first in ranked queues, oldest first otherwise). Bounds a Tick to about
  // queued tickets x this many checks, however many tickets can't be matched with each other.
  std::size_t maxCandidatesPerTicket = 64;

  // How players meet once matched (default: Direct). Called with the match before seats are given
  // out, so it can look at the shared session (if any) and each player's client: e.g. udp-mesh
  // when every player shares a session protocol that wants it, a relay room for players who chose
  // relayOnly. Tokens are added after.
  std::function<Rendezvous(const Assignment& match)> rendezvous;
  // The match's rules (default: none).
  std::function<json::Value(const Queue& queue, const GameIdentity& game)> rules;

  // Identifiers. By default ticket and match ids are 64 random bits and tokens 128, from the
  // operating system's CSPRNG. Override them to use your own scheme (e.g. ids that are unique
  // across several matcher processes); ids must not be guessable.
  std::function<std::string()> newTicketId;
  std::function<std::string()> newMatchId;
  std::function<std::string()> newToken;
};

// Who the server authenticated a ticket's sender as, from its own records. Submit puts these in the
// ticket in place of the client's own player id, display name, connect code and rating, which the
// client could set to anything (someone else's connect code, a made-up rating).
struct VerifiedPlayer
{
  std::string id;               // required
  std::string displayName;      // shown to the other players
  std::string connectCode;      // canonical; required for direct queues
  std::optional<Rating> rating;  // ranked queues; none: MatcherConfig::defaultRating
};

struct SubmitResult
{
  std::optional<Error> error;
  std::string ticketId;
  TimeMs expiresAtMs = 0;
  explicit operator bool() const noexcept { return !error.has_value(); }
};

struct MatcherEvent
{
  std::string ticketId;
  std::optional<Assignment> match;  // match.found
  std::optional<Error> error;       // error (expired, replaced, incompatible, ...)
  std::optional<MatchAborted> aborted;  // match.aborted, for a player of a declined match
};

struct DeclineResult
{
  MatchAborted reply;                // to the player who declined, always
  std::vector<MatcherEvent> others;  // match.aborted for each other player, by ticket
};

struct QueueStatus
{
  TimeMs waitedMs = 0;
  int searching = 0;  // tickets in the same pool, this one included
};

class Matcher
{
public:
  explicit Matcher(MatcherConfig config = {});

  // `player` replaces the ticket's identity (see VerifiedPlayer), and the ticket's credentials are
  // dropped. `observedAddress`: the client's public "ip:port" as the server saw it (empty if
  // unknown). It is given to the other players as an srflx endpoint, ahead of the ticket's own
  // candidates.
  SubmitResult Submit(Ticket ticket, const VerifiedPlayer& player, TimeMs now,
                      const std::string& observedAddress = {});
  // Cancels the ticket if `playerId` (as the server authenticated it) owns it.
  bool Cancel(const std::string& ticketId, const std::string& playerId);
  // A player (`playerId`, as the server authenticated it) will not play `matchId`. If the match is
  // live and the player is in it, the match is aborted: `others` tells every other player. The
  // reply always goes back to the caller, so a decline never goes unanswered.
  DeclineResult Decline(const std::string& matchId, const std::string& playerId,
                        const std::string& reason, TimeMs now);
  std::vector<MatcherEvent> Tick(TimeMs now);

  std::optional<QueueStatus> Status(const std::string& ticketId, TimeMs now) const;
  std::size_t QueuedCount() const noexcept { return m_entries.size(); }
  // Matches made and not yet expired: the ones a player can still decline.
  std::size_t LiveMatchCount() const noexcept { return m_matches.size(); }

private:
  struct Entry
  {
    std::string ticketId;
    Ticket ticket;
    TimeMs submittedMs = 0;
    TimeMs expiresAtMs = 0;
    std::string observed;
    std::uint64_t order = 0;
    std::string pool;  // index key: the queue pool, the direct code, or the direct lobby
    std::unordered_set<std::string> avoid;  // ticket.avoid, for constant-time lookups
  };
  struct LiveMatch
  {
    TimeMs expiresAtMs = 0;
    std::vector<std::pair<std::string, std::string>> players;  // player id, ticket id
    bool aborted = false;
  };
  using Finished = std::unordered_set<std::uint64_t>;

  void Insert(Entry entry);
  void Remove(std::uint64_t order);
  void RemoveAll(const Finished& finished);
  void MatchDirect(TimeMs now, Finished* finished, std::vector<MatcherEvent>* events);
  void MatchQueues(TimeMs now, Finished* finished, std::vector<MatcherEvent>* events);
  void MatchPool(const std::set<std::uint64_t>& pool, TimeMs now, Finished* finished,
                 std::vector<MatcherEvent>* events);
  bool Fits(const std::vector<const Entry*>& group, const std::vector<const Entry*>& unit,
            TimeMs now) const;
  double RatingOf(const Entry& e) const;
  double WindowOf(const Entry& e, TimeMs now) const;
  // `members` in seat order (seat 1 first, the host); `teams` parallel to it.
  void Emit(const std::vector<Entry*>& members, const std::vector<int>& teams, TimeMs now,
            Finished* finished, std::vector<MatcherEvent>* events);
  void Fail(const Entry& e, ErrorCode code, std::string message, std::vector<MatcherEvent>* events);
  std::string NewTicketId();
  std::string NewMatchId();
  std::string NewToken();

  MatcherConfig m_config;
  // Every queued ticket, oldest first, and indexes into it (all by `order`).
  std::map<std::uint64_t, Entry> m_entries;
  std::unordered_map<std::string, std::uint64_t> m_by_ticket;
  std::unordered_map<std::string, std::uint64_t> m_by_player;
  std::unordered_map<std::string, std::set<std::uint64_t>> m_pools;    // casual and ranked
  std::set<std::uint64_t> m_direct_pairs;                              // direct 1v1 tickets
  std::unordered_map<std::string, std::set<std::uint64_t>> m_by_code;  // direct 1v1, by own code
  std::map<std::string, std::set<std::uint64_t>> m_lobbies;            // direct 3-4 players
  std::vector<MatcherEvent> m_pending;
  std::map<std::string, LiveMatch> m_matches;
  std::uint64_t m_next_order = 1;
};
}  // namespace netmatch
