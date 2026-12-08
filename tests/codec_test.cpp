// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT

#include "netmatch/codec.h"

#include "fixtures.h"
#include "netmatch/connect_code.h"
#include "test.h"

using namespace netmatch;

namespace
{
Assignment MakeAssignment()
{
  Assignment a;
  a.matchId = "m-1";
  a.queue.kind = QueueKind::Ranked;
  a.game = {"GAME01", 2, "mod-a", "3.2.0"};
  a.session = nmtest::OfferA();
  a.localSeat = 2;
  a.hostSeat = 1;
  for (int seat = 1; seat <= 2; ++seat)
  {
    MatchPlayer p;
    p.seat = seat;
    p.team = seat - 1;
    p.id = "u" + std::to_string(seat);
    p.displayName = "Player " + std::to_string(seat);
    p.rating = Rating{"elo", 1500.0 + seat, 0};
    p.endpoints = {{EndpointKind::Srflx, "203.0.113." + std::to_string(seat) + ":41000"}};
    a.players.push_back(p);
  }
  a.rendezvous.kind = RendezvousKind::Room;
  a.rendezvous.room = "abc123xyz";
  a.rendezvous.token = "tok";
  a.expiresAtMs = 1765000000000;
  return a;
}
}  // namespace

NM_TEST(CodecTicketRoundTrip)
{
  Ticket t = nmtest::MakeTicket("alice", QueueKind::Ranked);
  t.rating = Rating{"elo", 1620, 40};
  t.network.region = "na-east";
  t.network.pingsMs = {{"na-east", 18}, {"eu-west", 95}};
  t.avoid = {"mallory"};
  t.profile["x-example"] = json::Parse(R"({"queue":"0a0b0c"})").value;
  const std::string text = Encode(Message{TicketCreate{t}});
  const Result<Message> decoded = Decode(text);
  REQUIRE(decoded);
  const auto* create = std::get_if<TicketCreate>(&*decoded);
  REQUIRE(create);
  CHECK_EQ(create->ticket.player.id, std::string("alice"));
  CHECK_EQ(create->ticket.rating->value, 1620.0);
  CHECK_EQ(create->ticket.network.pingsMs.size(), static_cast<std::size_t>(2));
  CHECK(create->ticket.sessions[0] == nmtest::OfferA());
  CHECK_EQ(Encode(*decoded), text);
}

NM_TEST(CodecAssignmentRoundTrip)
{
  const Assignment a = MakeAssignment();
  CHECK_EQ(ValidateAssignment(a), std::string());
  const std::string text = Encode(Message{MatchFound{"t-9", a}});
  const Result<Message> decoded = Decode(text);
  REQUIRE(decoded);
  const auto* found = std::get_if<MatchFound>(&*decoded);
  REQUIRE(found);
  CHECK_EQ(found->match.players.size(), static_cast<std::size_t>(2));
  CHECK_EQ(found->match.Local()->id, std::string("u2"));
  CHECK(!found->match.IsHost());
  CHECK_EQ(found->match.expiresAtMs, a.expiresAtMs);
  CHECK_EQ(Encode(*decoded), text);
}

NM_TEST(CodecErrorRoundTripKeepsUnknownCodes)
{
  Error e = Error::Make(ErrorCode::OutdatedClient, "Update to play online.");
  e.latestVersion = "2.0.0";
  e.requestId = "r1";
  auto decoded = Decode(Encode(Message{ErrorMessage{e}}));
  REQUIRE(decoded);
  const auto* m = std::get_if<ErrorMessage>(&*decoded);
  REQUIRE(m);
  CHECK(m->error.code == ErrorCode::OutdatedClient);
  CHECK_EQ(m->error.latestVersion, std::string("2.0.0"));

  auto future = Decode(R"({"netmatch":1,"type":"error","code":"queue_paused","message":"x"})");
  REQUIRE(future);
  const auto* f = std::get_if<ErrorMessage>(&*future);
  REQUIRE(f);
  CHECK(f->error.code == ErrorCode::Unknown);
  CHECK_EQ(f->error.Code(), std::string("queue_paused"));
}

NM_TEST(CodecRefusesBrokenTickets)
{
  auto check_invalid = [](Ticket t, const char* expect) {
    const std::string err = ValidateTicket(t);
    if (err.find(expect) == std::string::npos)
      ::nmtest::Fail(__FILE__, __LINE__, "expected \"" + std::string(expect) + "\", got \"" + err + "\"");
  };
  Ticket base = nmtest::MakeTicket("a", QueueKind::Casual);
  CHECK_EQ(ValidateTicket(base), std::string());

  Ticket t = base;
  t.sessions.clear();
  check_invalid(t, "sessions");

  t = base;
  t.queue.kind = QueueKind::Direct;
  check_invalid(t, "queue.target");

  t = base;
  t.queue.kind = QueueKind::Direct;
  t.queue.target = "pb#01";
  check_invalid(t, "canonical");

  t = base;
  t.queue.kind = QueueKind::Direct;
  t.queue.target = t.player.connectCode;
  check_invalid(t, "own code");

  t = base;
  t.queue.target = "PB#1";
  check_invalid(t, "only allowed in direct");

  t = base;
  t.party = Party{"p1", 2};
  check_invalid(t, "party.size");

  t = base;
  t.network.candidates = {{EndpointKind::Host, "example.com:41000"}};
  check_invalid(t, "IP address");

  t = base;
  t.player.auth.token.clear();
  check_invalid(t, "auth.token");

  t = base;
  t.sessions.push_back(t.sessions[0]);
  check_invalid(t, "repeats");
}

NM_TEST(CodecRefusesBrokenAssignments)
{
  Assignment a = MakeAssignment();
  a.players[1].seat = 1;
  CHECK(ValidateAssignment(a).find("seats") != std::string::npos);

  a = MakeAssignment();
  a.players[1].team = 0;
  CHECK(ValidateAssignment(a).find("team") != std::string::npos);

  a = MakeAssignment();
  a.localSeat = 3;
  CHECK(!ValidateAssignment(a).empty());

  a = MakeAssignment();
  a.rendezvous = {RendezvousKind::UdpMesh, "", "", "", ""};
  CHECK(ValidateAssignment(a).find("rendezvous.address") != std::string::npos);

  a = MakeAssignment();
  a.players.pop_back();
  a.localSeat = 1;
  CHECK(ValidateAssignment(a).find("format") != std::string::npos);
}

NM_TEST(CodecEnvelopeRules)
{
  CHECK(!Decode(R"({"type":"ticket.cancel","ticketId":"t"})"));
  CHECK(Decode(R"({"netmatch":2,"type":"ticket.cancel","ticketId":"t"})").error.find("version") !=
        std::string::npos);
  CHECK(!Decode(R"({"netmatch":1,"type":"ticket.explode"})"));
  // Unknown members are ignored; null counts as absent.
  CHECK(Decode(R"({"netmatch":1,"type":"ticket.cancel","ticketId":"t","future":{"x":1}})"));
  CHECK(Decode(R"({"netmatch":1,"type":"ticket.status","ticketId":"t","waitedMs":5,"searching":null})"));
  CHECK(IsNetmatchMessage(json::Parse(R"({"netmatch":1})").value));
  CHECK(!IsNetmatchMessage(json::Parse(R"({"type":"create-ticket"})").value));
}

NM_TEST(CodecRedactsSecrets)
{
  Ticket t = nmtest::MakeTicket("a", QueueKind::Casual);
  const std::string logged = RedactForLog(Encode(Message{TicketCreate{t}}));
  CHECK(logged.find("secret-a") == std::string::npos);
  CHECK(logged.find("<redacted>") != std::string::npos);
  // Generic names, at any depth; other members untouched. Output is in key order.
  CHECK_EQ(RedactForLog(R"({"user":{"sessionKey":"k","name":"n"},"rendezvous_token":"z"})"),
           std::string(R"({"rendezvous_token":"<redacted>","user":{"name":"n","sessionKey":"<redacted>"}})"));
  CHECK_EQ(RedactForLog(R"([{"Password":"p","api_key":"a","clientSecret":"s","keyboard":"q"}])"),
           std::string(R"([{"Password":"<redacted>","api_key":"<redacted>","clientSecret":"<redacted>","keyboard":"q"}])"));
  CHECK_EQ(RedactForLog("not json"), std::string("<unparseable>"));
}

NM_TEST(ConnectCodesCanonicalize)
{
  CHECK_EQ(*CanonicalConnectCode(" abc#0012 "), std::string("ABC#12"));
  CHECK_EQ(*CanonicalConnectCode("X#000"), std::string("X#0"));
  CHECK(!CanonicalConnectCode("ABC123"));
  CHECK(!CanonicalConnectCode("AB-C#1"));
  CHECK(!CanonicalConnectCode("#1"));
  CHECK(!CanonicalConnectCode("ABCDEFGHI#1"));
  CHECK(IsCanonicalConnectCode("ABC#12"));
  CHECK(!IsCanonicalConnectCode("abc#12"));
}

NM_TEST(AddressesParse)
{
  CHECK(IsIpEndpoint("1.2.3.4:5"));
  CHECK(IsIpEndpoint("[2001:db8::1]:41000"));
  CHECK(IsIpEndpoint("[::ffff:1.2.3.4]:1"));
  CHECK(!IsIpEndpoint("1.2.3.4"));
  CHECK(!IsIpEndpoint("1.2.3.4:0"));
  CHECK(!IsIpEndpoint("1.2.3.256:5"));
  CHECK(!IsIpEndpoint("01.2.3.4:5"));
  CHECK(!IsIpEndpoint("2001:db8::1:5"));
  CHECK(!IsIpEndpoint("[1::2::3]:5"));
  CHECK(!IsIpEndpoint("host.example:5"));
  CHECK(ParseHostPort("rv.example.net:9000").has_value());
  CHECK(!ParseHostPort("-bad.example:9000").has_value());
}

NM_TEST(FormatsParse)
{
  CHECK(*Format::Parse("1v1") == kOneVsOne);
  CHECK(*Format::Parse("2v2") == kTwoVsTwo);
  CHECK_EQ(Format::Parse("1v1v1v1")->Players(), 4);
  CHECK(!Format::Parse("3v3"));
  CHECK(!Format::Parse("1v2"));
  CHECK(!Format::Parse("2"));
  CHECK_EQ(kTwoVsTwo.ToString(), std::string("2v2"));
}

NM_TEST(PeerEndpointsAreUnicastAddressesOfOtherMachines)
{
  // Allowed: public addresses and private LAN ranges (players on one network).
  for (const char* ok : {"198.51.100.7:45000", "10.0.0.2:1", "192.168.1.10:41000", "172.16.0.1:9",
                         "[2001:db8::1]:41000", "[fd00::5]:7", "[::ffff:198.51.100.7]:5"})
  {
    if (!IsPeerEndpoint(ok))
      ::nmtest::Fail(__FILE__, __LINE__, std::string("refused: ") + ok);
  }
  // Refused: anything that would make a peer send packets to itself, its own LAN's link-local
  // hosts, a multicast group or a broadcast.
  for (const char* bad :
       {"127.0.0.1:53", "127.255.0.9:80", "0.0.0.0:80", "0.1.2.3:4", "169.254.1.1:5",
        "224.0.0.251:5353", "239.1.1.1:5", "240.0.0.1:5", "255.255.255.255:9", "[::1]:22", "[::]:5",
        "[fe80::1]:5", "[febf::1]:5", "[ff02::1]:5", "[::ffff:127.0.0.1]:5",
        "[::ffff:169.254.0.1]:5", "[::127.0.0.1]:5", "host.example:5"})
  {
    if (IsPeerEndpoint(bad))
      ::nmtest::Fail(__FILE__, __LINE__, std::string("accepted: ") + bad);
  }
}

NM_TEST(CodecRefusesEndpointsPeersMustNotBeSentTo)
{
  for (const char* address : {"127.0.0.1:53", "[::1]:22", "255.255.255.255:9", "224.0.0.251:5353"})
  {
    Ticket t = nmtest::MakeTicket("a", QueueKind::Casual);
    t.network.candidates = {{EndpointKind::Host, address}};
    if (ValidateTicket(t).find("network.candidates[0].address") == std::string::npos)
      ::nmtest::Fail(__FILE__, __LINE__, std::string("accepted candidate ") + address);
  }
  Ticket lan = nmtest::MakeTicket("a", QueueKind::Casual);
  lan.network.candidates = {{EndpointKind::Host, "192.168.1.10:41000"}};
  CHECK_EQ(ValidateTicket(lan), std::string());
}

NM_TEST(CodecIdentifiersCarryNoShellOrPathCharacters)
{
  // Clients may hand these to other programs (a launcher starting another client), so none of
  // them may hold characters a shell or a path gives meaning to.
  const auto refused = [](Ticket t) { return !ValidateTicket(t).empty(); };
  Ticket base = nmtest::MakeTicket("a", QueueKind::Casual);
  CHECK_EQ(ValidateTicket(base), std::string());
  for (const char* evil : {"1.0;id", "1.0|sh", "$(id)", "`id`", "a&b", "../x", "a/b", "a\\b",
                           "'q'", "\"q\"", "a>b", "a*", "a?", "a~", "a#b", "%PATH%", "a b"})
  {
    Ticket t = base;
    t.client.version = evil;
    Ticket u = base;
    u.sessions[0].key = evil;
    Ticket v = base;
    v.player.id = evil;
    Ticket w = base;
    w.game.mod = evil;
    if (!refused(t) || !refused(u) || !refused(v) || !refused(w))
      ::nmtest::Fail(__FILE__, __LINE__, std::string("accepted identifier ") + evil);
  }
  // Credentials and URLs keep the wider printable-ASCII rule (base64, query strings).
  Ticket token = base;
  token.player.auth.token = "abc/DEF+ghi==";
  CHECK_EQ(ValidateTicket(token), std::string());
}

NM_TEST(CodecDisplayNamesCannotLieAboutThemselves)
{
  Ticket ok = nmtest::MakeTicket("a", QueueKind::Casual);
  ok.player.displayName = "J\xC3\xA9r\xC3\xB4me \xE3\x81\x82";  // accents, kana
  CHECK_EQ(ValidateTicket(ok), std::string());
  for (const char* bad : {"evil\xE2\x80\xAEgnp.exe", "a\xE2\x81\xA6" "b", "a\xE2\x80\x8F" "b",
                          "line\xE2\x80\xA8two", "c1\xC2\x85x"})
  {
    Ticket t = nmtest::MakeTicket("a", QueueKind::Casual);
    t.player.displayName = bad;
    if (ValidateTicket(t).empty())
      ::nmtest::Fail(__FILE__, __LINE__, "accepted a display name with a deceptive code point");
  }
}
