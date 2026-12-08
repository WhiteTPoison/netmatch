// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/searcher.h"

#include <algorithm>

namespace netmatch
{
const char* SearchStateName(SearchState state) noexcept
{
  switch (state)
  {
  case SearchState::Idle:
    return "idle";
  case SearchState::Submitting:
    return "submitting";
  case SearchState::Queued:
    return "queued";
  case SearchState::Matched:
    return "matched";
  case SearchState::Cancelling:
    return "cancelling";
  case SearchState::Cancelled:
    return "cancelled";
  case SearchState::Failed:
    return "failed";
  case SearchState::Declining:
    return "declining";
  case SearchState::Aborted:
    return "aborted";
  }
  return "idle";
}

Searcher::Searcher(SendFn send, SearcherOptions options)
    : m_send(std::move(send)), m_options(options)
{
}

void Searcher::Send(const Message& message)
{
  if (m_send)
    m_send(Encode(message));
}

void Searcher::FailWith(Error error)
{
  if (error.requestId.empty())
    error.requestId = m_ticket.requestId;
  if (error.ticketId.empty())
    error.ticketId = m_ticket_id;
  m_error = std::move(error);
  m_state = SearchState::Failed;
}

void Searcher::Reset()
{
  m_state = SearchState::Idle;
  m_ticket = {};
  m_ticket_id.clear();
  m_deadline = 0;
  m_expires_at = 0;
  m_cancel_after_accept = false;
  m_status.reset();
  m_assignment.reset();
  m_error.reset();
  m_aborted.reset();
  m_declined = false;
  m_decline_reason.clear();
}

bool Searcher::Start(Ticket ticket, TimeMs now)
{
  if (m_state == SearchState::Submitting || m_state == SearchState::Queued ||
      m_state == SearchState::Cancelling)
  {
    return false;
  }
  if (ticket.requestId.empty())
    ticket.requestId = "r" + std::to_string(m_next_request++);
  const std::string invalid = ValidateTicket(ticket);
  Reset();
  m_ticket = std::move(ticket);
  if (!invalid.empty())
  {
    FailWith(Error::Make(ErrorCode::BadRequest, invalid));
    return false;
  }
  m_state = SearchState::Submitting;
  m_deadline = now + m_options.acceptTimeoutMs;
  Send(Message{TicketCreate{m_ticket}});
  return true;
}

void Searcher::Cancel(TimeMs now)
{
  if (m_state == SearchState::Submitting)
  {
    // No ticket id yet: cancel as soon as the server names it.
    m_cancel_after_accept = true;
    return;
  }
  if (m_state != SearchState::Queued)
    return;
  m_state = SearchState::Cancelling;
  m_deadline = now + m_options.cancelTimeoutMs;
  Send(Message{TicketCancel{m_ticket_id}});
}

bool Searcher::Decline(const std::string& reason, TimeMs now)
{
  if (m_state != SearchState::Matched || !m_assignment)
    return false;
  m_declined = true;
  m_decline_reason = reason.empty() ? decline::kQuit : reason;
  m_state = SearchState::Declining;
  m_deadline = now + m_options.cancelTimeoutMs;
  Send(Message{MatchDecline{m_assignment->matchId, m_decline_reason}});
  return true;
}

void Searcher::AbortLocally()
{
  const MatchPlayer* local = m_assignment ? m_assignment->Local() : nullptr;
  m_aborted = MatchAborted{m_assignment ? m_assignment->matchId : std::string(), m_decline_reason,
                           local ? local->id : std::string()};
  m_state = SearchState::Aborted;
}

bool Searcher::Requeue(TimeMs now)
{
  if (m_state != SearchState::Aborted)
    return false;
  Ticket t = m_ticket;
  t.requestId.clear();
  t.requeue = true;
  if (m_declined && m_assignment)
  {
    for (const MatchPlayer& p : m_assignment->players)
    {
      if (p.seat != m_assignment->localSeat &&
          std::find(t.avoid.begin(), t.avoid.end(), p.id) == t.avoid.end() &&
          t.avoid.size() < limits::kAvoid)
      {
        t.avoid.push_back(p.id);
      }
    }
  }
  return Start(std::move(t), now);
}

bool Searcher::OnMessage(std::string_view text, TimeMs now)
{
  Result<Message> decoded = Decode(text);
  if (!decoded)
    return false;  // not ours (or not netmatch): the host may route it elsewhere
  return OnMessage(*decoded, now);
}

bool Searcher::OnMessage(const Message& message, TimeMs now)
{
  if (const auto* accepted = std::get_if<TicketAccepted>(&message))
  {
    if (m_state != SearchState::Submitting || accepted->requestId != m_ticket.requestId)
      return false;
    m_ticket_id = accepted->ticketId;
    m_expires_at = accepted->expiresAtMs;
    m_state = SearchState::Queued;
    if (m_cancel_after_accept)
    {
      m_cancel_after_accept = false;
      Cancel(now);
    }
    return true;
  }
  if (const auto* status = std::get_if<TicketStatus>(&message))
  {
    if (m_ticket_id.empty() || status->ticketId != m_ticket_id)
      return false;
    m_status = *status;
    return true;
  }
  if (const auto* found = std::get_if<MatchFound>(&message))
  {
    if (m_ticket_id.empty() || found->ticketId != m_ticket_id ||
        (m_state != SearchState::Queued && m_state != SearchState::Cancelling))
    {
      return false;
    }
    if (found->match.Local() == nullptr)
    {
      FailWith(Error::Make(ErrorCode::ProtocolError, "The match does not include this player."));
      return true;
    }
    m_assignment = found->match;
    m_state = SearchState::Matched;
    return true;
  }
  if (const auto* cancelled = std::get_if<TicketCancelled>(&message))
  {
    if (m_ticket_id.empty() || cancelled->ticketId != m_ticket_id)
      return false;
    if (m_state == SearchState::Queued || m_state == SearchState::Cancelling)
      m_state = SearchState::Cancelled;
    return true;
  }
  if (const auto* aborted = std::get_if<MatchAborted>(&message))
  {
    if (!m_assignment || aborted->matchId != m_assignment->matchId ||
        (m_state != SearchState::Matched && m_state != SearchState::Declining))
    {
      return false;
    }
    m_aborted = *aborted;
    m_state = SearchState::Aborted;
    return true;
  }
  if (const auto* err = std::get_if<ErrorMessage>(&message))
  {
    const Error& e = err->error;
    const bool for_request = !e.requestId.empty() && e.requestId == m_ticket.requestId &&
                             m_state == SearchState::Submitting;
    const bool for_ticket = !e.ticketId.empty() && e.ticketId == m_ticket_id &&
                            (m_state == SearchState::Queued || m_state == SearchState::Cancelling);
    if (!for_request && !for_ticket)
      return false;
    if (m_state == SearchState::Cancelling)
      m_state = SearchState::Cancelled;  // the ticket is gone either way
    else
      FailWith(e);
    return true;
  }
  return false;
}

void Searcher::OnDisconnected(TimeMs)
{
  if (m_state == SearchState::Submitting || m_state == SearchState::Queued)
    FailWith(Error::Make(ErrorCode::Disconnected, "Lost the connection to the matchmaker."));
  else if (m_state == SearchState::Cancelling)
    m_state = SearchState::Cancelled;
  else if (m_state == SearchState::Declining)
    AbortLocally();  // our decline stands for us; the others time out
}

void Searcher::Tick(TimeMs now)
{
  switch (m_state)
  {
  case SearchState::Submitting:
    if (now >= m_deadline)
      FailWith(Error::Make(ErrorCode::Timeout, "The matchmaker did not answer."));
    break;
  case SearchState::Queued:
    if (m_expires_at > 0 && now >= m_expires_at + m_options.expiryGraceMs)
      FailWith(Error::Make(ErrorCode::Expired, "The search expired."));
    break;
  case SearchState::Cancelling:
    if (now >= m_deadline)
      m_state = SearchState::Cancelled;
    break;
  case SearchState::Declining:
    if (now >= m_deadline)
      AbortLocally();  // no answer: the match is over for this player anyway
    break;
  default:
    break;
  }
}
}  // namespace netmatch
