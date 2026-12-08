// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// The client side of a search (README.md, "Client state machine"), independent of transport.
// The host program owns the connection (ENet, a WebSocket, a launcher's pipe): it hands the
// Searcher every text message it receives and sends what the Searcher gives it.
//
//   netmatch::Searcher s([&](const std::string& text) { connection.Send(text); });
//   s.Start(ticket, netmatch::NowMs());
//   ...  on each received message: s.OnMessage(text, netmatch::NowMs());
//   ...  every frame or so:        s.Tick(netmatch::NowMs());
//   if (s.state() == netmatch::SearchState::Matched) Launch(*s.assignment());
//
// After a match: keep feeding messages until the players have met. If this client cannot play the
// match, Decline(); when the match is aborted (by anyone), Requeue() searches again, first in line.
//
// The Searcher is not thread-safe: call it from one thread (or under the caller's lock).

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "netmatch/codec.h"
#include "netmatch/types.h"

namespace netmatch
{
enum class SearchState : std::uint8_t
{
  Idle,
  Submitting,  // ticket.create sent, waiting for ticket.accepted
  Queued,      // accepted, waiting for match.found
  Matched,     // assignment() holds the match
  Cancelling,  // ticket.cancel sent
  Cancelled,
  Failed,      // error() says why
  Declining,   // match.decline sent, waiting for match.aborted
  Aborted,     // the match will not happen (aborted() says why): Requeue()
};
const char* SearchStateName(SearchState state) noexcept;

struct SearcherOptions
{
  TimeMs acceptTimeoutMs = 5000;  // ticket.create -> ticket.accepted
  TimeMs cancelTimeoutMs = 5000;  // ticket.cancel -> ticket.cancelled (then Cancelled anyway)
  TimeMs expiryGraceMs = 5000;    // past the ticket's expiresAtMs before failing locally
};

class Searcher
{
public:
  using SendFn = std::function<void(const std::string& text)>;

  explicit Searcher(SendFn send, SearcherOptions options = {});

  // Starts a search. Fails (returns false, nothing sent) while another search is in flight or when
  // the ticket is invalid (error() says why). An empty ticket.requestId is filled in.
  bool Start(Ticket ticket, TimeMs now);
  // Asks the server to drop the ticket. A match.found that arrives before ticket.cancelled still
  // wins: the server's order decides.
  void Cancel(TimeMs now);
  // Matched: this player will not play the match (reason: decline::kUnsupported, kQuit,
  // kConnectFailed). Every player is told; this searcher goes to Declining, then Aborted.
  bool Decline(const std::string& reason, TimeMs now);
  // Aborted: search again with the same ticket, marked requeue (it goes first). After this
  // client's own decline, the match's other players are added to avoid, so the pool does not put
  // them together again.
  bool Requeue(TimeMs now);
  // Forget everything and return to Idle (no message is sent).
  void Reset();

  // Returns true when the message was for this search (and was consumed).
  bool OnMessage(std::string_view text, TimeMs now);
  bool OnMessage(const Message& message, TimeMs now);
  // The connection to the matchmaker dropped: a search in flight fails with Disconnected.
  void OnDisconnected(TimeMs now);
  void Tick(TimeMs now);

  SearchState state() const noexcept { return m_state; }
  bool IsSearching() const noexcept
  {
    return m_state == SearchState::Submitting || m_state == SearchState::Queued;
  }
  const std::string& requestId() const noexcept { return m_ticket.requestId; }
  const std::string& ticketId() const noexcept { return m_ticket_id; }
  TimeMs expiresAtMs() const noexcept { return m_expires_at; }
  const std::optional<TicketStatus>& lastStatus() const noexcept { return m_status; }
  const std::optional<Assignment>& assignment() const noexcept { return m_assignment; }
  const std::optional<Error>& error() const noexcept { return m_error; }
  const std::optional<MatchAborted>& aborted() const noexcept { return m_aborted; }

private:
  void Send(const Message& message);
  void FailWith(Error error);
  void AbortLocally();

  SendFn m_send;
  SearcherOptions m_options;
  SearchState m_state = SearchState::Idle;
  Ticket m_ticket;
  std::string m_ticket_id;
  TimeMs m_deadline = 0;
  TimeMs m_expires_at = 0;
  bool m_cancel_after_accept = false;
  std::uint64_t m_next_request = 1;
  std::optional<TicketStatus> m_status;
  std::optional<Assignment> m_assignment;
  std::optional<Error> m_error;
  std::optional<MatchAborted> m_aborted;
  bool m_declined = false;
  std::string m_decline_reason;
};
}  // namespace netmatch
