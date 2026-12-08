// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/compat.h"

#include "fixtures.h"
#include "test.h"

using namespace netmatch;

NM_TEST(NegotiationNeedsAnExactCommonOffer)
{
  const SessionOffer offer = nmtest::OfferA();
  SessionOffer offer_other = offer;
  offer_other.key = "a2:ffff";
  const std::vector<SessionOffer> a{offer};
  const std::vector<SessionOffer> b{offer_other};
  CHECK(!NegotiateSession({&a, &b}));
  const std::vector<SessionOffer> c{offer_other, offer};
  CHECK(*NegotiateSession({&a, &c}) == offer);
}

NM_TEST(NegotiationMinimizesTheWorstPreference)
{
  const SessionOffer x{"x", 1, "k"};
  const SessionOffer y{"y", 1, "k"};
  const SessionOffer z{"z", 1, "k"};
  // A prefers x,y,z; B prefers z,y,x. y is second for both: worst position 1 beats x's and z's 2.
  const std::vector<SessionOffer> a{x, y, z};
  const std::vector<SessionOffer> b{z, y, x};
  CHECK(*NegotiateSession({&a, &b}) == y);
  // Ties on worst and sum fall to the first list's order.
  const std::vector<SessionOffer> c{x, y};
  const std::vector<SessionOffer> d{y, x};
  CHECK(*NegotiateSession({&c, &d}) == x);
}

NM_TEST(CompatibleNeedsTheSameGame)
{
  Ticket a = nmtest::MakeTicket("a", QueueKind::Casual);
  Ticket b = nmtest::MakeTicket("b", QueueKind::Casual);
  CHECK(Compatible(a, b));
  b.game.modVersion = "3.1.5";
  CHECK(!Compatible(a, b));
}

NM_TEST(DifferentClientsShareOnePool)
{
  const Ticket a_ticket = nmtest::MakeTicket("o", QueueKind::Casual, nmtest::OfferA());
  const Ticket b_ticket = nmtest::MakeTicket("b", QueueKind::Casual, nmtest::OfferB());
  const Ticket c_ticket = nmtest::MakeTicket("w", QueueKind::Casual, nmtest::OfferC());
  // Same game, different clients: compatible, with no session protocol in common.
  CHECK(Compatible(a_ticket, b_ticket));
  CHECK(Compatible(b_ticket, c_ticket));
  CHECK(!NegotiateTickets({&a_ticket, &b_ticket, &c_ticket}));
  // A client that speaks two protocols shares one with either.
  Ticket multi = nmtest::MakeTicket("m", QueueKind::Casual);
  multi.sessions = {nmtest::OfferB(), nmtest::OfferA()};
  CHECK(*NegotiateTickets({&multi, &a_ticket}) == nmtest::OfferA());
  CHECK(*NegotiateTickets({&multi, &b_ticket}) == nmtest::OfferB());
}
