// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/searcher.h"

#include <map>

#include "fixtures.h"
#include "netmatch/matcher.h"
#include "test.h"

using namespace netmatch;

namespace
{
// A matchmaker "server" in-process: it answers what the searchers send, over Matcher.
struct LoopbackServer
{
  Matcher matcher;
  std::vector<std::pair<std::string, Searcher*>> tickets;  // ticket id -> searcher
  std::map<const Searcher*, std::string> who;  // the "authenticated" player of each connection

  void Receive(Searcher* from, const std::string& text, TimeMs now)
  {
    auto decoded = Decode(text);
    if (!decoded)
      return;
    if (const auto* create = std::get_if<TicketCreate>(&*decoded))
    {
      // A real server authenticates the connection; here the first ticket's claim is believed.
      who.emplace(from, create->ticket.player.id);
      const auto r = matcher.Submit(create->ticket, nmtest::VerifiedFrom(create->ticket), now);
      if (!r)
      {
        from->OnMessage(Encode(Message{ErrorMessage{*r.error}}), now);
        return;
      }
      tickets.emplace_back(r.ticketId, from);
      from->OnMessage(
          Encode(Message{TicketAccepted{create->ticket.requestId, r.ticketId, r.expiresAtMs}}),
          now);
    }
    else if (const auto* cancel = std::get_if<TicketCancel>(&*decoded))
    {
      matcher.Cancel(cancel->ticketId, who[from]);
      from->OnMessage(Encode(Message{TicketCancelled{cancel->ticketId}}), now);
    }
    else if (const auto* decline = std::get_if<MatchDecline>(&*decoded))
    {
      const DeclineResult d = matcher.Decline(decline->matchId, who[from], decline->reason, now);
      for (const MatcherEvent& e : d.others)
        Deliver(e, now);
      from->OnMessage(Encode(Message{d.reply}), now);
    }
  }

  void Deliver(const MatcherEvent& e, TimeMs now)
  {
    for (auto& [id, s] : tickets)
    {
      if (id != e.ticketId)
        continue;
      if (e.match)
        s->OnMessage(Encode(Message{MatchFound{e.ticketId, *e.match}}), now);
      else if (e.aborted)
        s->OnMessage(Encode(Message{*e.aborted}), now);
      else
        s->OnMessage(Encode(Message{ErrorMessage{*e.error}}), now);
    }
  }

  void Tick(TimeMs now)
  {
    for (const MatcherEvent& e : matcher.Tick(now))
      Deliver(e, now);
  }
};
}  // namespace

NM_TEST(SearcherFindsAMatchThroughAServer)
{
  LoopbackServer server;
  Searcher* pa = nullptr;
  Searcher* pb = nullptr;
  Searcher a([&](const std::string& t) { server.Receive(pa, t, 0); });
  Searcher b([&](const std::string& t) { server.Receive(pb, t, 0); });
  pa = &a;
  pb = &b;
  REQUIRE(a.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  CHECK(a.state() == SearchState::Queued);
  REQUIRE(b.Start(nmtest::MakeTicket("b", QueueKind::Casual), 0));
  server.Tick(1);
  CHECK(a.state() == SearchState::Matched);
  CHECK(b.state() == SearchState::Matched);
  CHECK_EQ(a.assignment()->matchId, b.assignment()->matchId);
  CHECK(a.assignment()->IsHost());
}

NM_TEST(SearcherTimesOutWithoutAnAnswer)
{
  std::vector<std::string> sent;
  Searcher s([&](const std::string& t) { sent.push_back(t); });
  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  CHECK_EQ(sent.size(), static_cast<std::size_t>(1));
  CHECK(!s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 1));  // busy
  s.Tick(4999);
  CHECK(s.state() == SearchState::Submitting);
  s.Tick(5000);
  CHECK(s.state() == SearchState::Failed);
  CHECK(s.error()->code == ErrorCode::Timeout);
}

NM_TEST(SearcherCancelsBeforeAndAfterAcceptance)
{
  std::vector<std::string> sent;
  Searcher s([&](const std::string& t) { sent.push_back(t); });
  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  s.Cancel(1);  // before the server named the ticket
  CHECK(s.state() == SearchState::Submitting);
  CHECK(s.OnMessage(Encode(Message{TicketAccepted{s.requestId(), "t1", 100000}}), 2));
  CHECK(s.state() == SearchState::Cancelling);
  REQUIRE(sent.size() == 2);
  CHECK(std::holds_alternative<TicketCancel>(*Decode(sent[1])));
  CHECK(s.OnMessage(Encode(Message{TicketCancelled{"t1"}}), 3));
  CHECK(s.state() == SearchState::Cancelled);
}

NM_TEST(SearcherIgnoresOtherTrafficAndReportsServerErrors)
{
  Searcher s([](const std::string&) {});
  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  CHECK(!s.OnMessage(R"({"type":"create-ticket-resp"})", 1));
  CHECK(!s.OnMessage(Encode(Message{TicketAccepted{"someone-else", "t9", 1}}), 1));
  Error e = Error::Make(ErrorCode::OutdatedClient, "Update");
  e.requestId = s.requestId();
  e.latestVersion = "9.9.9";
  CHECK(s.OnMessage(Encode(Message{ErrorMessage{e}}), 2));
  CHECK(s.state() == SearchState::Failed);
  CHECK_EQ(s.error()->latestVersion, std::string("9.9.9"));
}

NM_TEST(SearcherFailsOnDisconnectAndExpiry)
{
  Searcher s([](const std::string&) {});
  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  s.OnMessage(Encode(Message{TicketAccepted{s.requestId(), "t1", 1000}}), 1);
  s.Tick(5999);
  CHECK(s.state() == SearchState::Queued);
  s.Tick(6000);
  CHECK(s.error()->code == ErrorCode::Expired);

  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 7000));
  s.OnDisconnected(7001);
  CHECK(s.error()->code == ErrorCode::Disconnected);
}

NM_TEST(SearcherRefusesAnInvalidTicket)
{
  int sends = 0;
  Searcher s([&](const std::string&) { ++sends; });
  Ticket t = nmtest::MakeTicket("a", QueueKind::Direct);  // no target
  CHECK(!s.Start(t, 0));
  CHECK_EQ(sends, 0);
  CHECK(s.error()->code == ErrorCode::BadRequest);
}

NM_TEST(SearcherDeclinesAMixedMatchAndRequeues)
{
  LoopbackServer server;
  Searcher* pa = nullptr;
  Searcher* pb = nullptr;
  Searcher* pc = nullptr;
  Searcher a([&](const std::string& t) { server.Receive(pa, t, 10); });
  Searcher b([&](const std::string& t) { server.Receive(pb, t, 10); });
  Searcher c([&](const std::string& t) { server.Receive(pc, t, 10); });
  pa = &a;
  pb = &b;
  pc = &c;
  REQUIRE(a.Start(nmtest::MakeTicket("a", QueueKind::Casual, nmtest::OfferA()), 0));
  REQUIRE(b.Start(nmtest::MakeTicket("b", QueueKind::Casual, nmtest::OfferB()), 0));
  server.Tick(1);
  REQUIRE(a.state() == SearchState::Matched);
  REQUIRE(!a.assignment()->session.has_value());  // proto-a and proto-b: no shared session

  // A's client cannot play a client-b player: it declines, and both hear at once.
  REQUIRE(a.Decline(decline::kUnsupported, 10));
  CHECK(a.state() == SearchState::Aborted);
  CHECK(b.state() == SearchState::Aborted);
  REQUIRE(b.aborted().has_value());
  CHECK_EQ(b.aborted()->playerId, std::string("a"));
  CHECK_EQ(b.aborted()->reason, std::string("unsupported"));
  CHECK_EQ(server.matcher.LiveMatchCount(), static_cast<std::size_t>(1));

  // Both search again, first in line. A avoids B, so they are not paired again...
  REQUIRE(a.Requeue(20));
  REQUIRE(b.Requeue(20));
  server.Tick(21);
  CHECK(a.state() == SearchState::Queued);
  CHECK(b.state() == SearchState::Queued);
  // ...and A meets the next player instead.
  REQUIRE(c.Start(nmtest::MakeTicket("c", QueueKind::Casual, nmtest::OfferA()), 30));
  server.Tick(31);
  REQUIRE(a.state() == SearchState::Matched);
  CHECK_EQ(a.assignment()->BySeat(2)->id, std::string("c"));
  CHECK(b.state() == SearchState::Queued);
}

NM_TEST(SearcherDeclineWithoutAnswerStillEnds)
{
  std::vector<std::string> sent;
  Searcher s([&](const std::string& t) { sent.push_back(t); });
  REQUIRE(s.Start(nmtest::MakeTicket("a", QueueKind::Casual), 0));
  s.OnMessage(Message{TicketAccepted{s.requestId(), "t1", 60000}}, 1);
  Assignment match;
  match.matchId = "m1";
  match.localSeat = 1;
  match.players.resize(2);
  match.players[0].seat = 1;
  match.players[0].id = "a";
  match.players[1].seat = 2;
  match.players[1].id = "b";
  REQUIRE(s.OnMessage(Message{MatchFound{"t1", match}}, 2));
  REQUIRE(s.Decline(decline::kConnectFailed, 3));
  const auto decline = Decode(sent.back());
  REQUIRE(decline && std::holds_alternative<MatchDecline>(*decline));
  CHECK_EQ(std::get<MatchDecline>(*decline).matchId, std::string("m1"));
  s.Tick(3 + 5000);
  CHECK(s.state() == SearchState::Aborted);
  CHECK_EQ(s.aborted()->reason, std::string("connect_failed"));
  // A match.aborted for another match is not this one's.
  CHECK(!s.OnMessage(Message{MatchAborted{"m2", "quit", "x"}}, 6000));
  REQUIRE(s.Requeue(6000));
  CHECK(s.state() == SearchState::Submitting);
  const auto again = Decode(sent.back());
  REQUIRE(again && std::holds_alternative<TicketCreate>(*again));
  const Ticket& t = std::get<TicketCreate>(*again).ticket;
  CHECK(t.requeue);
  CHECK(t.avoid == std::vector<std::string>{"b"});
}
