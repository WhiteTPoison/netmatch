// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/compat.h"

#include <algorithm>
#include <cstddef>

namespace netmatch
{
bool SameGame(const GameIdentity& a, const GameIdentity& b) noexcept
{
  return a == b;
}

std::optional<SessionOffer>
NegotiateSession(const std::vector<const std::vector<SessionOffer>*>& offer_lists)
{
  if (offer_lists.empty() || !offer_lists[0])
    return std::nullopt;

  std::optional<SessionOffer> best;
  std::size_t best_worst = 0;
  std::size_t best_sum = 0;
  for (const SessionOffer& candidate : *offer_lists[0])
  {
    std::size_t worst = 0;
    std::size_t sum = 0;
    bool everywhere = true;
    for (const std::vector<SessionOffer>* list : offer_lists)
    {
      if (!list)
      {
        everywhere = false;
        break;
      }
      const auto it = std::find(list->begin(), list->end(), candidate);
      if (it == list->end())
      {
        everywhere = false;
        break;
      }
      const auto pos = static_cast<std::size_t>(it - list->begin());
      worst = std::max(worst, pos);
      sum += pos;
    }
    if (!everywhere)
      continue;
    if (!best || worst < best_worst || (worst == best_worst && sum < best_sum))
    {
      best = candidate;
      best_worst = worst;
      best_sum = sum;
    }
  }
  return best;
}

std::optional<SessionOffer> NegotiateTickets(const std::vector<const Ticket*>& tickets)
{
  std::vector<const std::vector<SessionOffer>*> lists;
  lists.reserve(tickets.size());
  for (const Ticket* t : tickets)
    lists.push_back(t ? &t->sessions : nullptr);
  return NegotiateSession(lists);
}

bool Compatible(const Ticket& a, const Ticket& b) noexcept
{
  return SameGame(a.game, b.game);
}
}  // namespace netmatch
