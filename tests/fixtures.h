// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

#include "netmatch/matcher.h"
#include "netmatch/types.h"

namespace nmtest
{
inline netmatch::SessionOffer OfferA()
{
  return {"proto-a", 2, "a2:5f1d3a7700c2e9b1"};
}

inline netmatch::SessionOffer OfferB()
{
  return {"proto-b", 1, std::string(64, 'a')};
}

inline netmatch::SessionOffer OfferC()
{
  return {"proto-c", 7, ""};
}

// A ticket from a client whose native session protocol is `offer`.
inline netmatch::Ticket MakeTicket(const std::string& id, netmatch::QueueKind kind,
                                   const netmatch::SessionOffer& offer = OfferA())
{
  netmatch::Ticket t;
  t.requestId = "req-" + id;
  t.player.id = id;
  t.player.displayName = "Player " + id;
  std::string tag = "P" + id;
  for (char& c : tag)
  {
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
  }
  t.player.connectCode = tag + "#1";  // "a" -> "PA#1"
  t.player.auth = {"bearer", "secret-" + id};
  t.queue.kind = kind;
  t.game = {"GAME01", 2, "mod-a", "3.2.0"};
  t.client = {offer.protocol == "proto-a" ? "client-a"
              : offer.protocol == "proto-c" ? "client-c"
                                            : "client-b",
              "1.0.0", "windows"};
  t.sessions = {offer};
  t.network.candidates = {{netmatch::EndpointKind::Host, "192.168.1.10:41000"}};
  return t;
}

// What a server's own records would say about the player of `t`. Tests build tickets whose
// claimed identity is the truth, so they stand in for authentication with this.
inline netmatch::VerifiedPlayer VerifiedFrom(const netmatch::Ticket& t)
{
  return {t.player.id, t.player.displayName, t.player.connectCode, t.rating};
}

inline netmatch::SubmitResult SubmitTrusted(netmatch::Matcher& m, const netmatch::Ticket& t,
                                            netmatch::TimeMs now,
                                            const std::string& observedAddress = {})
{
  return m.Submit(t, VerifiedFrom(t), now, observedAddress);
}
}  // namespace nmtest
