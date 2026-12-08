// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/matcher.h"

#include <algorithm>
#include <chrono>

#include "fixtures.h"
#include "netmatch/codec.h"
#include "netmatch/compat.h"
#include "test.h"

using namespace netmatch;

namespace
{
const MatcherEvent* For(const std::vector<MatcherEvent>& events, const std::string& ticket)
{
  for (const MatcherEvent& e : events)
  {
    if (e.ticketId == ticket)
      return &e;
  }
  return nullptr;
}

Ticket Direct(const std::string& id, const std::string& target)
{
  Ticket t = nmtest::MakeTicket(id, QueueKind::Direct);
  t.queue.target = target;
  return t;
}
}  // namespace

NM_TEST(MatcherPairsDirectOpponentsByCode)
{
  Matcher m;
  const auto a = nmtest::SubmitTrusted(m, Direct("a", "PB#1"), 1000, "198.51.100.1:41000");
  const auto b = nmtest::SubmitTrusted(m, Direct("b", "PA#1"), 2000, "198.51.100.2:41000");
  REQUIRE(a && b);
  const auto events = m.Tick(2000);
  REQUIRE(events.size() == 2);
  const MatcherEvent* ea = For(events, a.ticketId);
  const MatcherEvent* eb = For(events, b.ticketId);
  REQUIRE(ea && ea->match && eb && eb->match);
  CHECK_EQ(ea->match->matchId, eb->match->matchId);
  CHECK_EQ(ea->match->localSeat, 1);  // older ticket hosts
  CHECK_EQ(eb->match->localSeat, 2);
  CHECK(ea->match->IsHost());
  CHECK_EQ(ea->match->queue.target, std::string("PB#1"));
  CHECK_EQ(eb->match->queue.target, std::string("PA#1"));
  // The observed address leads, then the ticket's own candidates.
  const MatchPlayer* pb = ea->match->BySeat(2);
  REQUIRE(pb && pb->endpoints.size() == 2);
  CHECK(pb->endpoints[0].kind == EndpointKind::Srflx);
  CHECK_EQ(pb->endpoints[0].address, std::string("198.51.100.2:41000"));
  CHECK_EQ(ValidateAssignment(*ea->match), std::string());
  CHECK_EQ(m.QueuedCount(), static_cast<std::size_t>(0));
}

NM_TEST(MatcherWaitsForTheOtherSideOfADirectMatch)
{
  Matcher m;
  nmtest::SubmitTrusted(m, Direct("a", "PB#1"), 0);
  nmtest::SubmitTrusted(m, Direct("c", "PB#1"), 0);  // also waiting for B, who wants A
  CHECK(m.Tick(10).empty());
  nmtest::SubmitTrusted(m, Direct("b", "PA#1"), 20);
  const auto events = m.Tick(30);
  CHECK_EQ(events.size(), static_cast<std::size_t>(2));
  CHECK_EQ(m.QueuedCount(), static_cast<std::size_t>(1));  // C still waits
}

NM_TEST(MatcherReportsIncompatibleDirectOpponents)
{
  // B plays another version of the mod: a different game.
  Matcher m;
  Ticket a = Direct("a", "PB#1");
  Ticket b = Direct("b", "PA#1");
  b.game.modVersion = "3.1.5";
  const auto ra = nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, b, 0);
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  REQUIRE(events[0].error);
  CHECK(events[0].error->code == ErrorCode::Incompatible);
  CHECK(For(events, ra.ticketId)->error.has_value());
}

NM_TEST(MatcherPairsDirectOpponentsOnDifferentClients)
{
  Matcher m;
  Ticket a = Direct("a", "PB#1");
  Ticket b = Direct("b", "PA#1");
  b.sessions = {nmtest::OfferB()};
  b.client = {"client-b", "1.0.0", "windows"};
  nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, b, 0);
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  REQUIRE(events[0].match);
  CHECK(!events[0].match->session.has_value());
}

NM_TEST(MatcherDirectLobbyOfFour)
{
  Matcher m;
  Ticket anchor = Direct("a", "PA#1");
  anchor.queue.format = kTwoVsTwo;
  nmtest::SubmitTrusted(m, anchor, 0);
  for (const char* id : {"b", "c"})
  {
    Ticket t = Direct(id, "PA#1");
    t.queue.format = kTwoVsTwo;
    nmtest::SubmitTrusted(m, t, 1);
  }
  CHECK(m.Tick(2).empty());
  Ticket d = Direct("d", "PA#1");
  d.queue.format = kTwoVsTwo;
  nmtest::SubmitTrusted(m, d, 3);
  const auto events = m.Tick(4);
  REQUIRE(events.size() == 4);
  REQUIRE(events[0].match);
  CHECK_EQ(events[0].match->BySeat(1)->id, std::string("a"));
  CHECK_EQ(ValidateAssignment(*events[0].match), std::string());
}

NM_TEST(MatcherPoolsEveryClient)
{
  // A client-a player and a client-b player are matched with each other. They share no session
  // protocol, so the match names none; each player entry says what that player runs.
  Matcher m;
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("a1", QueueKind::Casual, nmtest::OfferA()), 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("bb1", QueueKind::Casual, nmtest::OfferB()), 1);
  auto events = m.Tick(2);
  REQUIRE(events.size() == 2);
  for (const auto& e : events)
  {
    REQUIRE(e.match);
    CHECK(!e.match->session.has_value());
    CHECK_EQ(ValidateAssignment(*e.match), std::string());
    const MatchPlayer* pa = e.match->BySeat(1);
    const MatchPlayer* bb = e.match->BySeat(2);
    REQUIRE(pa && bb);
    CHECK_EQ(pa->client.name, std::string("client-a"));
    CHECK(pa->sessions == std::vector<SessionOffer>{nmtest::OfferA()});
    CHECK_EQ(bb->client.name, std::string("client-b"));
    CHECK(bb->sessions == std::vector<SessionOffer>{nmtest::OfferB()});
  }

  // Two players of the same client get their shared protocol named.
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("bb2", QueueKind::Casual, nmtest::OfferB()), 3);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("bb3", QueueKind::Casual, nmtest::OfferB()), 3);
  events = m.Tick(4);
  REQUIRE(events.size() == 2);
  REQUIRE(events[0].match->session.has_value());
  CHECK(*events[0].match->session == nmtest::OfferB());

  // All three clients fill one 2v2.
  for (const auto& [id, offer] :
       {std::pair{"o", nmtest::OfferA()}, std::pair{"b", nmtest::OfferB()},
        std::pair{"w", nmtest::OfferC()}, std::pair{"x", nmtest::OfferA()}})
  {
    Ticket t = nmtest::MakeTicket(id, QueueKind::Casual, offer);
    t.queue.format = kTwoVsTwo;
    nmtest::SubmitTrusted(m, t, 5);
  }
  events = m.Tick(6);
  REQUIRE(events.size() == 4);
  CHECK(!events[0].match->session.has_value());
  CHECK_EQ(ValidateAssignment(*events[0].match), std::string());
}

NM_TEST(MatcherKeepsDifferentGamesApart)
{
  Matcher m;
  Ticket old_version = nmtest::MakeTicket("old", QueueKind::Casual, nmtest::OfferA());
  old_version.game.modVersion = "3.1.5";
  nmtest::SubmitTrusted(m, old_version, 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("bb", QueueKind::Casual, nmtest::OfferB()), 0);
  CHECK(m.Tick(1).empty());
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual, nmtest::OfferA()), 2);
  const auto events = m.Tick(3);
  REQUIRE(events.size() == 2);
  for (const auto& e : events)
    CHECK(e.match->Local()->id != "old");
}

NM_TEST(MatcherRendezvousCanDependOnTheMix)
{
  // A server that knows its clients: udp-mesh when everyone shares proto-b, direct otherwise.
  MatcherConfig config;
  config.rendezvous = [](const Assignment& match) {
    Rendezvous r;
    if (match.session && match.session->protocol == "proto-b")
    {
      r.kind = RendezvousKind::UdpMesh;
      r.address = "mesh.example.net:7000";
    }
    return r;
  };
  Matcher m(config);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b1", QueueKind::Casual, nmtest::OfferB()), 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b2", QueueKind::Casual, nmtest::OfferB()), 0);
  auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  CHECK(events[0].match->rendezvous.kind == RendezvousKind::UdpMesh);
  CHECK(!events[0].match->rendezvous.token.empty());
  CHECK(events[0].match->rendezvous.token != events[1].match->rendezvous.token);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("o", QueueKind::Casual, nmtest::OfferA()), 2);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b3", QueueKind::Casual, nmtest::OfferB()), 2);
  events = m.Tick(3);
  REQUIRE(events.size() == 2);
  CHECK(events[0].match->rendezvous.kind == RendezvousKind::Direct);
}

NM_TEST(MatcherRankedWindowWidensOverTime)
{
  MatcherConfig config;
  config.initialRatingWindow = 100;
  config.ratingWindowPerSecond = 10;
  Matcher m(config);
  Ticket a = nmtest::MakeTicket("a", QueueKind::Ranked);
  a.rating = Rating{"elo", 1500, 0};
  Ticket b = nmtest::MakeTicket("b", QueueKind::Ranked);
  b.rating = Rating{"elo", 1800, 0};
  nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, b, 0);
  CHECK(m.Tick(10'000).empty());   // window 200 < 300
  const auto events = m.Tick(20'000);  // window 300
  REQUIRE(events.size() == 2);
  REQUIRE(events[0].match);
  CHECK(events[0].match->BySeat(1)->rating.has_value());
}

NM_TEST(MatcherKeepsRegionsApartUntilBothRelax)
{
  MatcherConfig config;
  config.regionRelaxAfterMs = 5000;
  Matcher m(config);
  Ticket a = nmtest::MakeTicket("a", QueueKind::Casual);
  a.network.region = "na-east";
  Ticket b = nmtest::MakeTicket("b", QueueKind::Casual);
  b.network.region = "eu-west";
  nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, b, 3000);
  CHECK(m.Tick(6000).empty());  // b waited 3 s
  CHECK_EQ(m.Tick(8000).size(), static_cast<std::size_t>(2));
}

NM_TEST(MatcherHonoursAvoidLists)
{
  Matcher m;
  Ticket a = nmtest::MakeTicket("a", QueueKind::Casual);
  a.avoid = {"b"};
  nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual), 0);
  CHECK(m.Tick(1).empty());
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("c", QueueKind::Casual), 2);
  const auto events = m.Tick(3);
  REQUIRE(events.size() == 2);
  for (const auto& e : events)
    CHECK(e.match->Local()->id != "b");
}

NM_TEST(MatcherKeepsPartiesTogetherAndBalancesTeams)
{
  Matcher m;
  auto make = [](const std::string& id, double rating, const char* party) {
    Ticket t = nmtest::MakeTicket(id, QueueKind::Ranked);
    t.queue.format = kTwoVsTwo;
    t.rating = Rating{"elo", rating, 0};
    if (party)
      t.party = Party{party, 2};
    return t;
  };
  nmtest::SubmitTrusted(m, make("p1", 1500, "duo"), 0);
  nmtest::SubmitTrusted(m, make("s1", 1550, nullptr), 1);
  nmtest::SubmitTrusted(m, make("s2", 1450, nullptr), 2);
  CHECK(m.Tick(3).empty());  // the duo is not complete yet
  nmtest::SubmitTrusted(m, make("p2", 1500, "duo"), 4);
  const auto events = m.Tick(5);
  REQUIRE(events.size() == 4);
  const Assignment& a = *events[0].match;
  CHECK_EQ(ValidateAssignment(a), std::string());
  auto team_of = [&](const std::string& id) {
    for (const auto& p : a.players)
      if (p.id == id)
        return p.team;
    return -1;
  };
  CHECK_EQ(team_of("p1"), team_of("p2"));
  CHECK_EQ(team_of("s1"), team_of("s2"));
  CHECK(team_of("p1") != team_of("s1"));
}

NM_TEST(MatcherBalancesFourSingles)
{
  MatcherConfig config;
  config.maxRatingWindow = 5000;
  Matcher m(config);
  const double ratings[] = {2000, 1000, 1900, 1100};
  for (int i = 0; i < 4; ++i)
  {
    Ticket t = nmtest::MakeTicket("s" + std::to_string(i), QueueKind::Ranked);
    t.queue.format = kTwoVsTwo;
    t.rating = Rating{"elo", ratings[i], 0};
    nmtest::SubmitTrusted(m, t, i);
  }
  const auto events = m.Tick(200'000);  // windows wide open
  REQUIRE(events.size() == 4);
  const Assignment& a = *events[0].match;
  double sum[2] = {0, 0};
  for (const auto& p : a.players)
    sum[p.team] += p.rating->value;
  CHECK_EQ(sum[0], sum[1]);  // 2000+1000 vs 1900+1100
}

NM_TEST(MatcherReplacesAndExpiresTickets)
{
  MatcherConfig config;
  config.ticketTtlMs = 1000;
  Matcher m(config);
  const auto first = nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual), 0);
  const auto second = nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Ranked), 10);
  auto events = m.Tick(20);
  REQUIRE(events.size() == 1);
  CHECK_EQ(events[0].ticketId, first.ticketId);
  CHECK(events[0].error->code == ErrorCode::Replaced);
  events = m.Tick(2000);
  REQUIRE(events.size() == 1);
  CHECK_EQ(events[0].ticketId, second.ticketId);
  CHECK(events[0].error->code == ErrorCode::Expired);
}

NM_TEST(MatcherRefusesInvalidTicketsAndCancels)
{
  Matcher m;
  Ticket bad = nmtest::MakeTicket("a", QueueKind::Casual);
  bad.sessions.clear();
  const auto r = nmtest::SubmitTrusted(m, bad, 0);
  REQUIRE(!r);
  CHECK(r.error->code == ErrorCode::BadRequest);
  CHECK_EQ(r.error->requestId, std::string("req-a"));

  const auto ok = nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual), 0);
  CHECK(m.Status(ok.ticketId, 500)->waitedMs == 500);
  CHECK(!m.Cancel(ok.ticketId, "a"));  // not a's ticket
  CHECK(m.Cancel(ok.ticketId, "b"));
  CHECK(!m.Cancel(ok.ticketId, "b"));
  CHECK(!m.Status(ok.ticketId, 600));
}

NM_TEST(MatcherIssuesPerPlayerRendezvousTokens)
{
  MatcherConfig config;
  config.rendezvous = [](const Assignment&) {
    Rendezvous r;
    r.kind = RendezvousKind::UdpMesh;
    r.address = "rv.example.net:7000";
    return r;
  };
  config.rules = [](const Queue&, const GameIdentity&) {
    return json::Parse(R"({"vendor-a":{"maps":[1,2,3],"rounds":4}})").value;
  };
  int n = 0;
  config.newToken = [&n] { return "token" + std::to_string(++n); };
  Matcher m(config);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual, nmtest::OfferB()), 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual, nmtest::OfferB()), 0);
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  CHECK(events[0].match->rendezvous.token != events[1].match->rendezvous.token);
  const json::Value* game_rules = json::Find(events[0].match->rules, "vendor-a");
  REQUIRE(game_rules);
  CHECK_EQ(json::AsNumber(*json::Find(*game_rules, "rounds")), 4.0);
  CHECK_EQ(ValidateAssignment(*events[1].match), std::string());
}

NM_TEST(MatcherHidesRelayOnlyAddresses)
{
  Matcher m;
  Ticket a = nmtest::MakeTicket("a", QueueKind::Casual);
  a.network.relayOnly = true;
  nmtest::SubmitTrusted(m, a, 0, "198.51.100.1:41000");
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual), 0);
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  CHECK(events[0].match->BySeat(1)->endpoints.empty());
}

NM_TEST(MatcherDeclineAbortsTheMatchForTheOthersOnly)
{
  Matcher m;
  const auto ra = nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual, nmtest::OfferA()), 0);
  const auto rb = nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual, nmtest::OfferB()), 0);
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  const std::string match_id = events[0].match->matchId;
  const TimeMs expires = events[0].match->expiresAtMs;

  // Someone outside the match cannot abort it: only they get an answer.
  const DeclineResult stranger = m.Decline(match_id, "mallory", decline::kQuit, 2);
  CHECK(stranger.others.empty());
  CHECK_EQ(stranger.reply.matchId, match_id);

  const DeclineResult d = m.Decline(match_id, "a", decline::kUnsupported, 3);
  REQUIRE(d.others.size() == 1);
  CHECK_EQ(d.others[0].ticketId, rb.ticketId);
  REQUIRE(d.others[0].aborted.has_value());
  CHECK_EQ(d.others[0].aborted->playerId, std::string("a"));
  CHECK_EQ(d.reply.reason, std::string("unsupported"));
  (void)ra;

  // A second decline (B's, crossing A's) is answered but aborts nothing more.
  CHECK(m.Decline(match_id, "b", decline::kQuit, 4).others.empty());

  // Once the match has expired it is forgotten.
  CHECK_EQ(m.LiveMatchCount(), static_cast<std::size_t>(1));
  m.Tick(expires);
  CHECK_EQ(m.LiveMatchCount(), static_cast<std::size_t>(0));
  CHECK(m.Decline(match_id, "a", decline::kQuit, expires + 1).others.empty());
}

NM_TEST(MatcherUsesTheServersIdentityNotTheTickets)
{
  // Mallory claims to be Bob, with Bob's connect code and a top rating. The server knows better.
  Matcher m;
  Ticket alice = Direct("alice", "BOB#1");
  alice.player.connectCode = "ALICE#1";
  REQUIRE(nmtest::SubmitTrusted(m, alice, 0));

  Ticket forged = Direct("bob", "ALICE#1");
  forged.player.connectCode = "BOB#1";
  forged.player.displayName = "Bob";
  forged.rating = Rating{"elo", 3000, 0};
  VerifiedPlayer mallory{"mallory", "Mallory", "MAL#7", Rating{"elo", 1200, 50}};
  REQUIRE(m.Submit(forged, mallory, 0));
  // Not matched with Alice: her challenge was for BOB#1, and Mallory is MAL#7.
  CHECK(m.Tick(1).empty());

  // The real Bob is.
  Ticket bob = Direct("bob", "ALICE#1");
  bob.player.connectCode = "BOB#1";
  REQUIRE(nmtest::SubmitTrusted(m, bob, 2));
  const auto events = m.Tick(3);
  REQUIRE(events.size() == 2);
  for (const MatcherEvent& e : events)
  {
    REQUIRE(e.match);
    for (const MatchPlayer& p : e.match->players)
      CHECK(p.id != "mallory");
  }
}

NM_TEST(MatcherCannotBeToldToReplaceSomeoneElsesTicket)
{
  Matcher m;
  const auto alice = nmtest::SubmitTrusted(m, nmtest::MakeTicket("alice", QueueKind::Casual), 0);
  REQUIRE(alice);
  // A ticket claiming to be Alice's, from a connection authenticated as Mallory.
  Ticket forged = nmtest::MakeTicket("alice", QueueKind::Casual);
  REQUIRE(m.Submit(forged, VerifiedPlayer{"mallory", "", "", std::nullopt}, 1));
  CHECK(m.Tick(2).size() == 2);  // Alice and Mallory matched; nobody's ticket was "replaced"
}

NM_TEST(MatcherDropsTicketCredentialsAndUsesVerifiedRatings)
{
  Matcher m;
  Ticket a = nmtest::MakeTicket("a", QueueKind::Ranked);
  a.rating = Rating{"elo", 9999, 0};  // claimed
  Ticket b = nmtest::MakeTicket("b", QueueKind::Ranked);
  REQUIRE(m.Submit(a, VerifiedPlayer{"a", "A", "PA#1", Rating{"elo", 1500, 0}}, 0));
  REQUIRE(m.Submit(b, VerifiedPlayer{"b", "B", "PB#1", Rating{"elo", 1520, 0}}, 0));
  const auto events = m.Tick(1);
  REQUIRE(events.size() == 2);
  const std::string text = Encode(Message{MatchFound{events[0].ticketId, *events[0].match}});
  CHECK(text.find("secret-a") == std::string::npos);
  CHECK(text.find("9999") == std::string::npos);
  CHECK_EQ(events[0].match->BySeat(1)->rating->value, 1500.0);
}

NM_TEST(MatcherIdsAndTokensAreRandom)
{
  MatcherConfig config;
  config.rendezvous = [](const Assignment&) {
    Rendezvous r;
    r.kind = RendezvousKind::UdpMesh;
    r.address = "rv.example.net:7000";
    return r;
  };
  Matcher m1(config);
  Matcher m2(config);
  const auto a = nmtest::SubmitTrusted(m1, nmtest::MakeTicket("a", QueueKind::Casual), 0);
  const auto b = nmtest::SubmitTrusted(m2, nmtest::MakeTicket("a", QueueKind::Casual), 0);
  CHECK(a.ticketId != b.ticketId);
  CHECK_EQ(a.ticketId.size(), static_cast<std::size_t>(17));  // "t" + 64 bits in hex
  nmtest::SubmitTrusted(m1, nmtest::MakeTicket("b", QueueKind::Casual), 0);
  const auto events = m1.Tick(1);
  REQUIRE(events.size() == 2);
  CHECK_EQ(events[0].match->rendezvous.token.size(), static_cast<std::size_t>(32));
  CHECK(events[0].match->rendezvous.token != events[1].match->rendezvous.token);
  CHECK(events[0].match->matchId != "m1");
}

NM_TEST(MatcherRefusesTicketsWhenFull)
{
  MatcherConfig config;
  config.maxQueuedTickets = 2;
  Matcher m(config);
  REQUIRE(nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual), 0));
  Ticket b = nmtest::MakeTicket("b", QueueKind::Casual);
  b.queue.ruleset = "other";  // a different pool, so a and b stay queued
  REQUIRE(nmtest::SubmitTrusted(m, b, 0));
  const auto full = nmtest::SubmitTrusted(m, nmtest::MakeTicket("c", QueueKind::Casual), 0);
  REQUIRE(!full);
  CHECK(full.error->code == ErrorCode::RateLimited);
  CHECK(full.error->retryAfterMs.has_value());
  // Replacing your own search still works when the queue is full.
  CHECK(nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Ranked), 1));
  CHECK_EQ(m.QueuedCount(), static_cast<std::size_t>(2));
}

NM_TEST(MatcherTriesALimitedNumberOfCandidatesPerTicket)
{
  MatcherConfig config;
  config.maxCandidatesPerTicket = 1;
  Matcher m(config);
  Ticket a = nmtest::MakeTicket("a", QueueKind::Casual);
  a.avoid = {"b"};
  nmtest::SubmitTrusted(m, a, 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual), 1);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("c", QueueKind::Casual), 2);
  // a only gets to try b (its one candidate) and can't play b; b then tries c.
  const auto events = m.Tick(3);
  REQUIRE(events.size() == 2);
  for (const auto& e : events)
    CHECK(e.match->Local()->id != "a");
  CHECK_EQ(m.Status(nmtest::SubmitTrusted(m, nmtest::MakeTicket("d", QueueKind::Casual), 4).ticketId, 4)
               ->searching,
           2);  // a and d
}

NM_TEST(MatcherPrefersTheNearestRatingInRankedQueues)
{
  MatcherConfig config;
  config.initialRatingWindow = 1000;
  Matcher m(config);
  const auto ranked = [](const std::string& id, double rating) {
    Ticket t = nmtest::MakeTicket(id, QueueKind::Ranked);
    t.rating = Rating{"elo", rating, 0};
    return t;
  };
  nmtest::SubmitTrusted(m, ranked("anchor", 1500), 0);
  nmtest::SubmitTrusted(m, ranked("far", 2300), 1);   // older, within the window, but far
  nmtest::SubmitTrusted(m, ranked("near", 1520), 2);
  const auto events = m.Tick(3);
  REQUIRE(events.size() == 2);
  for (const auto& e : events)
  {
    for (const MatchPlayer& p : e.match->players)
      CHECK(p.id != "far");
  }
}

NM_TEST(MatcherTickStaysFastWithManyUnmatchableTickets)
{
  // Every ticket names its own region, so nobody fits anybody for regionRelaxAfterMs. Trying every
  // pair would be 20000^2 / 2 checks a Tick; the matcher is bounded by maxCandidatesPerTicket.
  Matcher m;
  const int n = 20000;
  for (int i = 0; i < n; ++i)
  {
    Ticket t = nmtest::MakeTicket("p" + std::to_string(i), QueueKind::Ranked);
    t.rating = Rating{"elo", 1500, 0};
    t.network.region = "r" + std::to_string(i);
    REQUIRE(nmtest::SubmitTrusted(m, t, 0));
  }
  const auto start = std::chrono::steady_clock::now();
  CHECK(m.Tick(1000).empty());
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - start)
                      .count();
  CHECK(ms < 5000);
  CHECK_EQ(m.QueuedCount(), static_cast<std::size_t>(n));
  // Once regions relax they pair off.
  CHECK_EQ(m.Tick(30'000).size(), static_cast<std::size_t>(n));
}
