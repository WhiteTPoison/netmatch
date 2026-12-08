// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/mesh.h"

#include <map>
#include <string>
#include <vector>

#include "fixtures.h"
#include "netmatch/matcher.h"
#include "test.h"

using namespace netmatch;

namespace
{
struct Sent
{
  std::string to;
  std::string datagram;
};

std::vector<Assignment> MeshMatch()
{
  MatcherConfig config;
  config.rendezvous = [](const Assignment&) {
    Rendezvous r;
    r.kind = RendezvousKind::UdpMesh;
    r.address = "rv.example.net:7000";
    return r;
  };
  Matcher m(config);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("a", QueueKind::Casual, nmtest::OfferB()), 0);
  nmtest::SubmitTrusted(m, nmtest::MakeTicket("b", QueueKind::Casual, nmtest::OfferA()), 0);
  std::vector<Assignment> out;
  for (const MatcherEvent& e : m.Tick(1))
    out.push_back(*e.match);
  return out;
}

mesh::Register RegisterFor(const Assignment& a)
{
  return {a.matchId, a.Local()->id, a.rendezvous.token, {}};
}
}  // namespace

NM_TEST(MeshServerSendsTheManifestOnceEveryoneRegistered)
{
  const std::vector<Assignment> match = MeshMatch();
  REQUIRE(match.size() == 2);
  std::vector<Sent> sent;
  mesh::MeshServer server([&](const std::string& to, const std::string& d) {
    sent.push_back({to, d});
  });
  for (const Assignment& a : match)
    server.Expect(a);

  CHECK(server.OnDatagram("203.0.113.1:5000", mesh::EncodeRegister(RegisterFor(match[0])), 10));
  CHECK(sent.empty());
  CHECK(server.OnDatagram("203.0.113.2:6000", mesh::EncodeRegister(RegisterFor(match[1])), 20));
  REQUIRE(sent.size() == 2);
  const auto manifest = mesh::DecodeManifest(sent[0].datagram);
  REQUIRE(manifest);
  REQUIRE(manifest->players.size() == 2);
  CHECK_EQ(manifest->players[0].seat, 1);
  CHECK_EQ(manifest->players[0].endpoint, std::string("203.0.113.1:5000"));
  CHECK_EQ(manifest->players[1].endpoint, std::string("203.0.113.2:6000"));

  // A repeated register (the manifest was lost) gets it again, only from the same address, and
  // not faster than kManifestResendIntervalMs.
  sent.clear();
  const std::string again = mesh::EncodeRegister(RegisterFor(match[1]));
  server.OnDatagram("203.0.113.2:6000", again, 30);
  CHECK(sent.empty());  // too soon after the manifest went out
  server.OnDatagram("203.0.113.2:6000", again, 20 + mesh::kManifestResendIntervalMs);
  REQUIRE(sent.size() == 1);
  CHECK_EQ(sent[0].to, std::string("203.0.113.2:6000"));
  sent.clear();
  server.OnDatagram("198.51.100.9:1", again, 1000);
  CHECK(sent.empty());
}

NM_TEST(MeshServerLimitsManifestResends)
{
  // Someone holding a player's token and spoofing its source address could otherwise have the
  // server send manifests to any address, as often as they like.
  const std::vector<Assignment> match = MeshMatch();
  REQUIRE(match.size() == 2);
  std::size_t sent = 0;
  mesh::MeshServer server([&](const std::string&, const std::string&) { ++sent; });
  for (const Assignment& a : match)
    server.Expect(a);
  server.OnDatagram("203.0.113.1:5000", mesh::EncodeRegister(RegisterFor(match[0])), 10);
  server.OnDatagram("203.0.113.2:6000", mesh::EncodeRegister(RegisterFor(match[1])), 10);
  REQUIRE(sent == 2);
  const std::string again = mesh::EncodeRegister(RegisterFor(match[1]));
  for (int i = 1; i <= 1000; ++i)
    server.OnDatagram("203.0.113.2:6000", again, 10 + i);  // 1000 registers in one second
  CHECK(sent - 2 <= static_cast<std::size_t>(1000 / mesh::kManifestResendIntervalMs + 1));
  for (int i = 0; i < 1000; ++i)
    server.OnDatagram("203.0.113.2:6000", again, 2000 + i * mesh::kManifestResendIntervalMs);
  CHECK_EQ(sent - 2, static_cast<std::size_t>(mesh::kMaxManifestResends));
}

NM_TEST(MeshServerIgnoresRegistersFromUnreachableAddresses)
{
  const std::vector<Assignment> match = MeshMatch();
  REQUIRE(match.size() == 2);
  std::size_t sent = 0;
  mesh::MeshServer server([&](const std::string&, const std::string&) { ++sent; });
  for (const Assignment& a : match)
    server.Expect(a);
  server.OnDatagram("127.0.0.1:5000", mesh::EncodeRegister(RegisterFor(match[0])), 10);
  server.OnDatagram("203.0.113.2:6000", mesh::EncodeRegister(RegisterFor(match[1])), 10);
  CHECK_EQ(sent, static_cast<std::size_t>(0));  // player a never counted as registered
}

NM_TEST(MeshServerRefusesWrongTokensAndExpiredMatches)
{
  const std::vector<Assignment> match = MeshMatch();
  REQUIRE(match.size() == 2);
  std::vector<Sent> sent;
  mesh::MeshServer server([&](const std::string& to, const std::string& d) {
    sent.push_back({to, d});
  });
  for (const Assignment& a : match)
    server.Expect(a);
  // Player b's token is not player a's.
  mesh::Register wrong = RegisterFor(match[0]);
  wrong.token = match[1].rendezvous.token;
  server.OnDatagram("203.0.113.1:5000", mesh::EncodeRegister(wrong), 10);
  server.OnDatagram("203.0.113.2:6000", mesh::EncodeRegister(RegisterFor(match[1])), 10);
  CHECK(sent.empty());
  // Not a register at all.
  CHECK(!server.OnDatagram("203.0.113.1:5000", "hello", 10));

  CHECK_EQ(server.MatchCount(), static_cast<std::size_t>(1));
  server.Tick(match[0].expiresAtMs);
  CHECK_EQ(server.MatchCount(), static_cast<std::size_t>(0));
  server.OnDatagram("203.0.113.1:5000", mesh::EncodeRegister(RegisterFor(match[0])), 10);
  CHECK(sent.empty());
}

NM_TEST(MeshDatagramsAreRecognisable)
{
  CHECK(mesh::IsMeshDatagram(mesh::EncodeRegister({"m1", "p1", "t", ""})));
  CHECK(!mesh::IsMeshDatagram(std::string("\x01\x02", 2)));
  CHECK(!mesh::IsMeshDatagram(""));
}
