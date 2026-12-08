// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// Who can play whom (README.md, "Compatibility"). Two tickets are compatible when they name the
// same game (id, revision, mod, mod version). The client does not matter: players of every client
// share one pool. When the players' session offers have one in common the matchmaker names it in
// the match; otherwise the clients decide whether they can play (or decline the match).

#pragma once

#include <optional>
#include <vector>

#include "netmatch/types.h"

namespace netmatch
{
bool SameGame(const GameIdentity& a, const GameIdentity& b) noexcept;

// The offer every list contains, chosen so that the least happy player is as happy as possible:
// the smallest worst-case position across the lists, then the smallest sum of positions, then the
// first list's order. nullopt when the lists share nothing (or there are no lists).
std::optional<SessionOffer>
NegotiateSession(const std::vector<const std::vector<SessionOffer>*>& offer_lists);

std::optional<SessionOffer> NegotiateTickets(const std::vector<const Ticket*>& tickets);

bool Compatible(const Ticket& a, const Ticket& b) noexcept;
}  // namespace netmatch
