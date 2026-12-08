// SPDX-FileCopyrightText: 2026 WhiteTPoison
// SPDX-License-Identifier: MIT
//
// The netmatch/1 messages (README.md, "Messages"): decoding with full validation, and encoding.
// Every message is one JSON object with "netmatch": 1 and a "type". Decoders ignore members they do
// not know (forward compatibility) but refuse anything that breaks a rule they do know.

#pragma once

#include <string>
#include <string_view>
#include <variant>

#include "netmatch/json.h"
#include "netmatch/types.h"

namespace netmatch
{
// Client -> matchmaker.
struct TicketCreate
{
  Ticket ticket;
};
struct TicketCancel
{
  std::string ticketId;
};

// Matchmaker -> client.
struct TicketAccepted
{
  std::string requestId;
  std::string ticketId;
  TimeMs expiresAtMs = 0;
};
struct TicketStatus
{
  std::string ticketId;
  TimeMs waitedMs = 0;
  std::optional<int> searching;  // players searching in the same pool, if the server tells
};
struct MatchFound
{
  std::string ticketId;
  Assignment match;
};
struct TicketCancelled
{
  std::string ticketId;
};
struct ErrorMessage
{
  Error error;
};

// Client -> matchmaker: this player will not play the match (e.g. its client cannot play the
// others'). Every player of the match then gets match.aborted.
struct MatchDecline
{
  std::string matchId;
  std::string reason;  // decline::kUnsupported, kQuit, kConnectFailed, or another ident
};
// Matchmaker -> client: the match will not happen; search again (with requeue).
struct MatchAborted
{
  std::string matchId;
  std::string reason;    // the decline's reason
  std::string playerId;  // who declined; empty when the matchmaker ended the match itself
};

namespace decline
{
inline constexpr const char* kUnsupported = "unsupported";       // cannot play these clients
inline constexpr const char* kQuit = "quit";                     // the player backed out
inline constexpr const char* kConnectFailed = "connect_failed";  // could not reach the others
}  // namespace decline

using Message = std::variant<TicketCreate, TicketCancel, TicketAccepted, TicketStatus, MatchFound,
                             TicketCancelled, ErrorMessage, MatchDecline, MatchAborted>;

namespace msg
{
inline constexpr const char* kTicketCreate = "ticket.create";
inline constexpr const char* kTicketCancel = "ticket.cancel";
inline constexpr const char* kTicketAccepted = "ticket.accepted";
inline constexpr const char* kTicketStatus = "ticket.status";
inline constexpr const char* kMatchFound = "match.found";
inline constexpr const char* kTicketCancelled = "ticket.cancelled";
inline constexpr const char* kError = "error";
inline constexpr const char* kMatchDecline = "match.decline";
inline constexpr const char* kMatchAborted = "match.aborted";
}  // namespace msg

const char* MessageType(const Message& message) noexcept;

// Size limits (bytes of UTF-8) the codec enforces; README.md, "Limits", is normative.
namespace limits
{
inline constexpr std::size_t kMessageBytes = 64 * 1024;
inline constexpr std::size_t kId = 128;
inline constexpr std::size_t kDisplayName = 64;
inline constexpr std::size_t kToken = 4096;
inline constexpr std::size_t kSessionKey = 256;
inline constexpr std::size_t kShortText = 64;
inline constexpr std::size_t kMessageText = 512;
inline constexpr std::size_t kUrl = 512;
inline constexpr std::size_t kSessions = 16;
inline constexpr std::size_t kEndpoints = 16;
inline constexpr std::size_t kAvoid = 64;
inline constexpr std::size_t kPings = 32;
inline constexpr std::size_t kProfileBytes = 4 * 1024;
inline constexpr std::size_t kBlobBytes = 16 * 1024;  // rules, ext
}  // namespace limits

// True when `value` is a JSON object carrying a "netmatch" member: a netmatch message, as opposed
// to another protocol sharing the same connection (e.g. a matchmaker's older native protocol).
bool IsNetmatchMessage(const json::Value& value) noexcept;

Result<Message> Decode(std::string_view text);
Result<Message> DecodeValue(const json::Value& value);

json::Value ToJson(const Message& message);
std::string Encode(const Message& message);

// Empty when the message is valid; else the first rule it breaks (as Decode would report it).
std::string Validate(const Message& message);
std::string ValidateTicket(const Ticket& ticket);
std::string ValidateAssignment(const Assignment& assignment);

// The parts, for embedding in other formats (a launcher's handoff file, a log line).
json::Value TicketToJson(const Ticket& ticket);
Result<Ticket> TicketFromJson(const json::Value& value);
json::Value AssignmentToJson(const Assignment& assignment);
Result<Assignment> AssignmentFromJson(const json::Value& value);

// A copy of a JSON text with every secret replaced by "<redacted>": anywhere in it, members whose
// name ends, ignoring case, in "token", "password" or "secret", or ends in "_key" or "Key" (so
// "token", "rendezvousToken", "access_token", "sessionKey", "api_key"). A session offer's plain
// "key" is not a secret and stays, so logs show why sessions did or did not match. Text that is not
// JSON comes back as "<unparseable>". Use it for every log line that may hold a message.
std::string RedactForLog(std::string_view json_text);
}  // namespace netmatch
