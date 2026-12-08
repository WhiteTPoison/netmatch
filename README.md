# netmatch

netmatch is a matchmaking protocol for netplay games, plus a C++17 library that implements it.

The idea is simple. If two different clients can run the same game, their players should be able
to find each other. Right now every client tends to run its own matchmaking server with its own
message format, so the player bases end up split. netmatch gives them a shared format for the
search itself, so any matchmaker that speaks it can put everyone playing the same game into the
same queue.

It only covers matchmaking. Once a match is made, each player gets an assignment (who they're
playing, which seat they're in, how to reach the others) and the client takes it from there.
Netcode, rollback, results, and accounts are all left to the client.

```
client                                   matchmaker
------                                   ----------
ticket.create  ------------------------>
               <------------------------ ticket.accepted
               <------------------------ ticket.status    (optional, while waiting)
               <------------------------ match.found      (the assignment)
match.decline  ------------------------>                  (only if you can't play it)
               <------------------------ match.aborted    (sent to everyone in the match)
```

After `match.found` the players meet up in one of three ways: they connect to each other's
addresses directly (`direct`), they register with a small UDP rendezvous server that tells them
everyone's address (`udp-mesh`), or they join a relay room (`room`).

The first half of this file is the practical part: building the library and adding netmatch to a
client or matchmaker. The second half is the protocol itself, which is what you need if you're
implementing it from scratch or in another language.

- [Matching across clients](#matching-across-clients)
- [Building](#building)
- [Adopting netmatch](#adopting-netmatch)
- [The protocol (netmatch/1)](#the-protocol-netmatch1)

## Matching across clients

Players are grouped by the game they're running (game id, revision, mod and mod version), not by
which client they use. Two players on different clients but the same game and queue can be matched.

Each ticket also says which session protocols (netcode) the build can play over, for example
`{"protocol": "my-netcode", "version": 2, "key": "9a1f00c3..."}`. If everyone in a match has one
of these in common, the assignment names it and the clients just use it. If they don't, the
assignment still lists what each player is running, and it's up to the clients to sort out. A
client might be able to launch the other program, or it can send `match.decline`. That ends the
match for everyone right away, and they all go back into the queue.

## Building

```sh
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release
```

You need a C++17 compiler. Tests and tools are only built when netmatch is the top-level project.

The repository holds:

- `include/netmatch/` and `src/`, the library
- `tools/netmatch_validate.cpp`, a small CLI that checks messages
- [schema/netmatch-1.schema.json](schema/netmatch-1.schema.json), a JSON Schema for the messages
- [vectors/](vectors), example messages an implementation has to accept or reject

Headers worth knowing about:

- `searcher.h` is the client side. Feed it messages and time, and it handles the search.
- `matcher.h` is a reference matchmaker. It's deterministic and does no I/O.
- `codec.h` encodes and decodes with validation, and has `RedactForLog` for logging messages
  safely.
- `mesh.h` has the `udp-mesh` message format and a rendezvous server for it.
- `compat.h`, `connect_code.h`, `types.h` and `json.h` are the supporting pieces.

### Using it from C++

It's a static library with no I/O, so you keep control of your sockets and threads. Its only
dependency is [picojson](https://github.com/kazuho/picojson), and a copy is bundled under
`third_party/`. If your build already has a `picojson` or `picojson::picojson` target, netmatch
links against that so you don't end up with two copies. Set `NETMATCH_USE_BUNDLED_PICOJSON=ON` if
you'd rather it didn't. Either way, `PICOJSON_USE_INT64` is fine.

```cmake
# as a submodule
add_subdirectory(Externals/netmatch)
target_link_libraries(my_target PRIVATE netmatch::netmatch)

# or with FetchContent
include(FetchContent)
FetchContent_Declare(netmatch GIT_REPOSITORY https://github.com/WhiteTPoison/netmatch GIT_TAG v0.1.0)
FetchContent_MakeAvailable(netmatch)

# or installed
find_package(netmatch 0.1 CONFIG REQUIRED)
```

### Using it from another language

Build the messages from the protocol description below and the schema, then add the files in
[vectors/](vectors) to your tests (see [section 15](#15-conformance)). You can check single
messages with `netmatch-validate`. Installing the library also copies the schema and vectors to
`share/netmatch/` in case that's easier than pulling them from the repository.

## Adopting netmatch

This covers what you actually have to do to add netmatch to a client, a matchmaker or both. The
full rules are in the protocol half of this file.

Once you're in, your players can be matched with players from any other netmatch client running
the same game. You don't have to change your netcode or your accounts. netmatch is done as soon as
everyone has their assignment, and the rest stays with you.

### Pick your names

Your client needs a name, which goes in `client.name`, for example `my-netplay`. Your session
protocol needs a name too, along with a definition of what its `version` and `key` mean. If you put
anything in `profile` or `ext`, it goes under a key you own.

There's no central list of names, so nobody has to approve yours. Pick something that's unlikely to
clash with another project, for example by starting it with a domain or repository you control
(`org.example.netplay`). Protocol names use lowercase letters, digits, `-` and `.`, up to 64
characters. Write down what your `version` and `key` mean somewhere other projects can find it,
such as your own README, in case they want to support your protocol later.

The `key` matters most. Two builds that can play each other should always produce the same key,
and two that can't should never produce the same one. A hash of the gameplay code or a build
fingerprint usually works. It also means that if another project does happen to pick the same
protocol name, its builds won't share your key, so the matchmaker won't treat them as playable
together.

### Client side

A ticket says three things:

- what the player is running, in `game`. This decides which pool they go into, so be exact: game
  id, revision, mod and mod version.
- who you are, in `client`.
- which session protocols this build can play over, in `sessions`, with your preferred one first.

Send it as `ticket.create` over whatever connection you have to the matchmaker. That could be a
WebSocket, ENet, or a pipe from a launcher. When a match is made you get `match.found` with the
assignment.

```cpp
#include <netmatch/netmatch.h>

netmatch::Searcher searcher([&](const std::string& text) { SendToMatchmaker(text); });

netmatch::Ticket t;
t.player = {account.id, account.display_name, account.connect_code, {"bearer", account.token}};
t.queue.kind = netmatch::QueueKind::Casual;
t.game = {"GAME01", 2, "my-mod", "3.2.0"};
t.client = {"my-netplay", BUILD_VERSION, "windows"};
t.sessions = {{"my-netplay", NETCODE_VERSION, BuildFingerprint()}};
searcher.Start(t, netmatch::NowMs());

// when a message arrives:  searcher.OnMessage(text, netmatch::NowMs());
// every frame:             searcher.Tick(netmatch::NowMs());

if (searcher.state() == netmatch::SearchState::Matched)
{
  const netmatch::Assignment& match = *searcher.assignment();
  if (match.session)
    StartSession(*match.session, match);  // everyone shares this protocol
  else
    HandleMixedMatch(match);              // check match.players[i].client / .sessions
}
```

`Searcher` deals with timeouts, cancel races and expiry for you.

If you log messages, run them through `netmatch::RedactForLog` first so tokens and passwords
don't end up in log files.

Treat everything in the assignment about the other players as untrusted, because it came from
their tickets. That covers names, client names and versions, session keys, `profile` and
endpoints. This matters most if your client launches another program for mixed matches. Pass
values to it as separate arguments and never paste them into a shell command. netmatch already
restricts ids, names, versions and keys to letters, digits and `. _ : + -`, and drops loopback,
broadcast and similar addresses from endpoints, but don't rely on that alone.

### When the other players use a different client

Every client shares one pool, so sometimes you'll be matched with players you can't connect to.
When that happens the assignment has no `session`. Look at `players[].client` and
`players[].sessions` to see what everyone is running.

If `session` is there, use it, because everyone supports it. If it's missing but your build can
speak one of the other players' protocols, for example because it can launch their client, go that
way. If neither works, decline:

```cpp
if (searcher.state() == netmatch::SearchState::Matched && !CanPlay(*searcher.assignment()))
  searcher.Decline(netmatch::decline::kUnsupported, now);

// later, whoever declined:
if (searcher.state() == netmatch::SearchState::Aborted)
  searcher.Requeue(now);
```

Declining tells every player in the match immediately, so nobody sits around waiting for it to
time out. `Requeue` puts you back at the front of the queue. If you were the one who declined, it
also adds those players to your `avoid` list so you don't get matched with them again straight
away.

One thing that's easy to miss is keeping the connection to the matchmaker open after
`match.found`, at least until you've actually connected to the other players. If you close it,
you won't find out that somebody declined.

Later on, supporting another protocol is the way to reach more players. Matchmakers already put
you in the same pool as everyone else.

### Matchmaker side

The rules are in [section 8](#8-compatibility-and-matching). In short:

- Pool by game and queue, and ignore which client a ticket came from.
- If the players share a session offer, put it in the assignment.
- Copy each ticket's `client` and `sessions` into that player's entry.
- Remember matches until they expire. When someone sends `match.decline`, send `match.aborted` to
  everyone in that match.
- Choose how the players will meet. The `MatcherConfig::rendezvous` callback sees the whole match.
  For example, it can pick `udp-mesh` when the shared protocol wants it, a relay `room` when someone
  asked for `relayOnly`, and `direct` otherwise. `netmatch::mesh::MeshServer` is a ready-made
  `udp-mesh` server.

How you authenticate `player.auth` is your call. What matters is that afterwards you use your own
records for who the player is. Don't use the id, connect code, name or rating from the ticket. A
client can claim to be anyone, and if you believe its connect code it can pick up direct
challenges meant for someone else. The same goes for cancels and declines: act on them only for
the player the connection belongs to.

`netmatch::Matcher` implements all of this as a plain state machine. You give it tickets and the
current time, and you send out whatever events it returns.

It's built to keep working under load. Lookups by ticket, player and connect code are indexed, and
each waiting ticket is checked against at most `maxCandidatesPerTicket` others per tick (64 by
default). In ranked queues those are the nearest ratings first. So a tick costs roughly the queue
size times that number, even if thousands of tickets can't be matched with each other. Once
`maxQueuedTickets` (100,000 by default) are waiting, new tickets get `rate_limited`. You should
still rate-limit `ticket.create` per account and per address yourself.

```cpp
netmatch::MatcherConfig config;
config.rendezvous = [](const netmatch::Assignment& match) { return ChooseRendezvous(match); };
netmatch::Matcher matcher(config);

// on ticket.create, once you've authenticated the connection as `account`:
netmatch::VerifiedPlayer who{account.id, account.name, account.connect_code, account.rating};
auto r = matcher.Submit(ticket, who, now, observed_public_address);
// on ticket.cancel:
matcher.Cancel(ticket_id, account.id);  // does nothing if it isn't this player's ticket
// on match.decline:
auto d = matcher.Decline(match_id, authenticated_player_id, reason, now);
Reply(d.reply);
for (auto& e : d.others) Send(e.ticketId, e);
// every 100 ms or so:
for (auto& e : matcher.Tick(now)) Send(e.ticketId, e);
```

If you also need to support a client that doesn't speak netmatch yet, translate its messages into
netmatch types at the edge of your server. Its players then end up in the same pools.
`IsNetmatchMessage` tells you which protocol a given message is, so both can share one connection.

### Before you ship

Make sure that:

- your names are unlikely to clash with another project's
- the vectors pass in your test suite
- your tickets list every protocol your build can actually play
- you handle `match.found` both with and without a `session`, and decline matches you can't play
- you keep the connection open after `match.found` and requeue on `match.aborted`
- tokens never reach your logs
- (matchmakers) player identity, cancels and declines come from your authentication, not from
  the message
- nothing from another player's ticket reaches a shell command
- players can turn on `relayOnly` if they don't want their IP shared

## The protocol (netmatch/1)

Status: draft 1 (protocol version `1`). Library version 0.1.0.

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are used as in RFC 2119.

### 1. Scope

The protocol doesn't assume any particular client, matchmaker, game or hosted service, and there's
no central list of names to sign up to (section 8.2).

This part defines tickets and the search (creating, cancelling, status updates, errors), which
players may be matched together (section 8.1), the assignment (players, seats, teams, the shared
session protocol if there is one, rules, and how to meet) and three rendezvous kinds.

It stops once every player has their assignment. Connecting, netcode, rollback, desync detection,
results, rating calculations and accounts are all up to the clients.

### 2. Roles

A **client** is the program searching on behalf of one player. That might be the game or emulator
itself, or a launcher that starts it afterwards.

The **matchmaker** is the server that holds tickets and makes matches.

A **session** is whatever the players' programs run once they're matched. The client passes the
assignment (section 7) to it. netmatch doesn't define sessions. It only gives them names (section
5.3).

### 3. Transport

Messages are UTF-8 JSON, one message per transport frame.

| Binding | Framing | Notes |
|---|---|---|
| WebSocket | one text frame per message | `wss://` SHOULD be used. |
| ENet | one reliable packet on channel 0 per message | A server MAY share a port or connection with another protocol. Any JSON object with a `netmatch` member is a netmatch message. |
| Stream (TCP, pipes, stdio) | one message per line (`\n`), no raw newlines inside | For launcher <-> game handoffs and tests. |

A message MUST NOT be larger than 64 KiB. Receivers MUST refuse larger messages and SHOULD drop the
connection.

The connection carries one player's searches. A client MAY reuse one connection for several
searches in a row. If the connection drops, the matchmaker MUST drop that connection's tickets, and
the client MUST treat any search in flight as failed (`disconnected`).

After `match.found`, a client SHOULD keep the connection open until its players have met or the
match has expired, so that it can send `match.decline` and receive `match.aborted` (section 6.7).

### 4. Envelope and general rules

Every message is a JSON object with:

| Member | Type | Notes |
|---|---|---|
| `netmatch` | integer | The protocol's major version: `1`. |
| `type` | string | The message type (section 6). |

Messages MUST be RFC 8259 JSON, with valid UTF-8 strings. Object keys MUST be unique, and a
receiver MUST refuse a message that repeats a key.

Receivers MUST ignore members they don't recognize, which is what lets minor additions stay
compatible. An optional member set to `null` means the same as leaving it out.

A receiver MUST refuse a message whose `netmatch` version it doesn't implement, with `bad_request`.
Only changes that old receivers would misread need a new major version (see section 16).

Integers are JSON numbers with no fractional part, between -(2^53 - 1) and 2^53 - 1. Times (members
ending in `Ms`) are milliseconds since the Unix epoch, UTC.

#### Value rules

| Name | Rule |
|---|---|
| id | 1-128 bytes, each one of `A-Z a-z 0-9 . _ : + -`. Ticket, request, match, player, party and room ids. |
| ident | The same characters as id, at most 64 bytes (32 for `platform`, `region`, rating `system`, `auth.scheme`). Ids and idents can't hold anything a shell or a file path treats specially, because clients sometimes pass them on to other programs. |
| printable | Printable ASCII without spaces (0x21-0x7E). Only for credentials (`auth.token`, `rendezvous.token`) and URLs. |
| text | Valid UTF-8 without control characters (U+0000-U+001F, U+007F, U+0080-U+009F), bidi controls (U+200E, U+200F, U+202A-U+202E, U+2066-U+2069) or line and paragraph separators (U+2028, U+2029). Those can make a name display as something it isn't. `displayName`: at most 64 bytes. Error `message`: at most 512 bytes, and SHOULD fit in 120 characters so it can be shown in game. |
| connect code | Canonical form: a tag of 1-8 `A-Z`/`0-9`, `#`, and a number of 1-8 digits without leading zeros (`0` alone is allowed). Example: `ABC#12`. Clients MUST canonicalize what players type (upper-case it, strip spaces and leading zeros) before sending it. |
| IP endpoint | `a.b.c.d:port` or `[ipv6]:port`, port 1-65535. No host names. The address has to be a unicast address of some other machine, because peers will send packets to it. Loopback (127/8, `::1`), unspecified (0/8, `::`), link-local (169.254/16, fe80::/10), multicast (224/4, ff00::/8), reserved and broadcast (240/4) addresses are refused, including in IPv4-mapped form. Private ranges are fine. |
| host:port | An IP endpoint, or a DNS host name with a port. |

### 5. Data model

#### 5.1 Queue

| Member | Type | Notes |
|---|---|---|
| `kind` | `"direct"` \| `"casual"` \| `"ranked"` | Required. |
| `format` | string | Required. `"1v1"`, `"2v2"`, `"1v1v1"` or `"1v1v1v1"`: teams x team size, at most 4 players. |
| `target` | connect code | Direct only, and required there: the opponent's code (1v1), or the lobby anchor's code (3-4 players). Not allowed in other kinds. |
| `ruleset` | ident | A named rule set inside the queue. Empty means the queue's default. |

#### 5.2 Game identity

| Member | Type | Notes |
|---|---|---|
| `id` | ident, 1-16 bytes | Required. The game's identifier (a title or product id), e.g. `GAME01`. |
| `revision` | integer 0-65535 | The revision the session plays as (0 when omitted). |
| `mod` | ident | The mod's id, e.g. `mod-a`. Omitted for the unmodified game. |
| `modVersion` | ident | The mod's version. Requires `mod`. |

#### 5.3 Session offer

| Member | Type | Notes |
|---|---|---|
| `protocol` | 1-64 of `a-z 0-9 - .` | Required. Chosen by the protocol's owner (section 8.2). |
| `version` | integer 0-2^31-1 | Required. The protocol's own version. |
| `key` | ident, 0-256 bytes | The value two builds must share exactly to play over this protocol: a build or data fingerprint. |

An offer means "this client can play anyone who offers exactly the same thing". Players who share
an offer can connect over it. Players who share none can still be matched (section 8.1), and it's
up to their clients to work out what to do (see
[When the other players use a different client](#when-the-other-players-use-a-different-client)).

#### 5.4 Endpoint

| Member | Type | Notes |
|---|---|---|
| `kind` | `"host"` \| `"srflx"` \| `"relay"` | Required. A local interface address, a public address a server observed, or an address on a relay (TURN). |
| `address` | IP endpoint | Required. |

#### 5.5 Rating

| Member | Type | Notes |
|---|---|---|
| `system` | ident (max 32) | Required. E.g. `elo`, `glicko2`. |
| `value` | number | Required. |
| `deviation` | non-negative number | Optional. |

### 6. Messages

#### 6.1 `ticket.create` (client -> matchmaker)

| Member | Type | Notes |
|---|---|---|
| `requestId` | id | Required. The client picks it; the reply echoes it. |
| `player` | object | Required: `id` (id, required), `displayName` (text), `connectCode` (connect code), `auth` (object, required: `scheme` ident, `token` printable, max 4096 bytes, required unless `scheme` is `"none"`). |
| `queue` | Queue | Required. |
| `party` | object | `id` (id) and `size` (2-4), both required. Players who queued together. Casual and ranked only. `size` MUST NOT exceed the format's team size. |
| `game` | Game identity | Required. |
| `client` | object | Required: `name` (ident, required), `version` (ident, required), `platform` (ident: `windows`, `macos`, `linux`, `android`, ...). |
| `sessions` | Session offer[] | Required, 1-16 entries, no repeats, most preferred first. The session protocols this client can play over. Forwarded to the other players of the match. |
| `rating` | Rating | A hint. The matchmaker's own rating for the player wins. |
| `network` | object | `candidates` (Endpoint[], max 16), `region` (ident, max 32), `pingsMs` (object: region to integer 0-60000, max 32 entries), `relayOnly` (boolean: do not hand this player's addresses to peers). |
| `avoid` | id[], max 64 | Player ids this player must not be matched with (e.g. the players a just-failed match could not connect to). |
| `requeue` | boolean | The search restarts after a match fell apart before it began. |
| `profile` | object, max 4 KiB | Forwarded unchanged to the other players of the match (e.g. controller profile, a character pick). Keyed by vendor (section 10). |
| `ext` | object, max 16 KiB | For the matchmaker only, never forwarded. Keyed by vendor. |

Rules:

- In direct queues `player.connectCode` is required, `party` is not allowed, and in 1v1 `target`
  MUST NOT be the player's own code.
- The matchmaker MUST authenticate the sender from `auth` (or from the connection), and then use
  its own records for `player.id`, `displayName`, `connectCode` and `rating`. A client can put
  anything in those fields, including another player's connect code, so they're only a hint. The
  matchmaker SHOULD NOT keep `auth.token` once it has authenticated the sender.
- One player has at most one ticket at a time. A new `ticket.create` from the same player replaces
  the old ticket, which ends with error `replaced`. "The same player" means the same authenticated
  player, not the same `player.id` in the message.
- Ticket ids, match ids and tokens MUST be hard to guess (at least 64 random bits for ids and 128
  for tokens, from a cryptographically secure generator).

#### 6.2 `ticket.accepted` (matchmaker -> client)

`requestId` (id), `ticketId` (id) and `expiresAtMs` (time), all required. The ticket is queued. It
ends with `match.found` or `error` by `expiresAtMs` at the latest.

#### 6.3 `ticket.status` (matchmaker -> client, optional)

`ticketId` and `waitedMs` (non-negative integer) are required. `searching` (non-negative integer)
is optional: how many players are searching in the same pool. Informational. A matchmaker MAY send
it at any rate up to once a second.

#### 6.4 `ticket.cancel` (client -> matchmaker) and `ticket.cancelled` (matchmaker -> client)

Both carry `ticketId` (required). The matchmaker MUST only cancel a ticket for the player who owns
it. It answers every `ticket.cancel` with `ticket.cancelled`, even for a ticket it no longer holds
or that isn't the sender's (in which case nothing is cancelled). If it sent `match.found` before
reading the cancel, the match stands: the server's order decides. A client that has cancelled MUST
still accept a `match.found` that arrives before `ticket.cancelled`. It MAY then leave the match
through the session protocol.

#### 6.5 `match.found` (matchmaker -> client)

`ticketId` (required) and `match` (the assignment, section 7, required). The ticket ends.

#### 6.6 `error` (matchmaker -> client)

| Member | Type | Notes |
|---|---|---|
| `code` | string, max 32 | Required. See section 11. |
| `message` | text | For people. |
| `requestId` | id | When it answers a `ticket.create` that was not accepted. |
| `ticketId` | id | When it ends a ticket. |
| `retryAfterMs` | non-negative integer | With `rate_limited` (and MAY come with others). |
| `latestVersion` | ident | With `outdated_client`. |

An error with neither `requestId` nor `ticketId` concerns the connection, and the matchmaker SHOULD
close it after sending.

#### 6.7 `match.decline` (client -> matchmaker)

A player will not play a match it was given, so that the others need not wait for it to expire.

| Member | Type | Notes |
|---|---|---|
| `matchId` | id | Required. The assignment's `id`. |
| `reason` | ident, max 32 | Required. `unsupported`: this client cannot play the other players' clients (a mixed match it has no session for). `quit`: the player backed out. `connect_failed`: it could not reach the others. Other values MAY be used; receivers treat unknown ones like `quit`. |

The matchmaker takes the sender's player from the connection's authentication, never from the
message. A client MAY decline from `match.found` until it has met its players or the match expires;
once it has begun the session, it leaves through the session instead.

#### 6.8 `match.aborted` (matchmaker -> client)

The match will not happen. `matchId` and `reason` are required; `playerId` (id) names the player who
declined, and is omitted when the matchmaker ended the match itself.

- The matchmaker MUST answer every `match.decline` with a `match.aborted` to its sender, whether
  or not the match is still live, as it answers every `ticket.cancel`.
- When the sender is a player of a live match that was not already aborted, the matchmaker MUST
  also send `match.aborted` to every other player of the match, and MUST NOT abort it otherwise.
- A client that receives `match.aborted` for its match stops connecting and searches again, with
  `requeue` set. A client that declined because it cannot play those players (`unsupported`)
  SHOULD also put their ids in `avoid`. The others need not: `avoid` is honoured both ways
  (section 8.3).
- A client that had already met its players and begun the session MAY ignore `match.aborted`.

### 7. The assignment

| Member | Type | Notes |
|---|---|---|
| `id` | id | Required. The match id, the same for every player. |
| `queue` | Queue | Required. The receiving player's own queue (its own `target` in direct). |
| `game` | Game identity | Required. |
| `session` | Session offer | The offer every player shares, chosen by the matchmaker (section 8.1). Omitted when the players share none: a mixed match. |
| `localSeat` | integer 1-4 | Required. The receiving player's seat. |
| `hostSeat` | integer 1-4 | Required. The seat that hosts or coordinates the session. |
| `players` | object[] | Required (below). |
| `rendezvous` | object | Required (section 9). |
| `rules` | object, max 16 KiB | The match's rules (section 10.1). If omitted, the session uses its defaults. |
| `expiresAtMs` | time | Required. Players that have not met by then SHOULD treat the match as abandoned and search again (with `requeue` and `avoid`). Until then a player can decline the match (section 6.7). |
| `ext` | object, max 16 KiB | Keyed by vendor. |

Each player:

| Member | Type | Notes |
|---|---|---|
| `seat` | integer 1-4 | Required. The player's slot in the game. |
| `team` | integer 0-3 | Required. |
| `id` | id | Required. |
| `displayName` | text | |
| `connectCode` | connect code | |
| `rating` | Rating | Ranked queues. |
| `endpoints` | Endpoint[], max 16 | Best first. Empty for a `relayOnly` player and for kinds of rendezvous that do not need them. |
| `profile` | object | The player's ticket `profile`, unchanged. |
| `client` | object | The player's ticket `client` (`name`, `version`, `platform`). A matchmaker SHOULD send it. |
| `sessions` | Session offer[] 1-16 | The player's ticket `sessions`, in its order. A matchmaker SHOULD send it. |

Rules:

- `players` holds exactly the format's number of players, with seats `1..N` each used once and
  ids unique.
- Every team `0..teams-1` holds exactly the format's team size. Players of one `party` share a
  team.
- `localSeat` and `hostSeat` are seats of the match.
- Every player of a match receives the same `id`, `game`, `session` (or none), `hostSeat`,
  `players`, `rules` and rendezvous kind, address, room and URL. `localSeat`, `queue.target` and
  `rendezvous.token` are per player.
- `players[].client` and `players[].sessions` tell each client what it is about to connect to. With
  a `session`, every client already knows: it is the protocol to use. Without one, each client
  decides from them whether and how it can play the others, and declines the match (section 6.7)
  when it cannot.

### 8. Compatibility and matching

#### 8.1 Compatibility

Tickets are compatible when their `game` objects are equal in every member (`id`, `revision`,
`mod`, `modVersion`). Which client a ticket came from plays no part in this. Players on different
clients who search the same queue for the same game are in one pool and get matched together.

A matchmaker MUST NOT match incompatible tickets, and MUST NOT keep compatible tickets apart because
of their clients or session offers.

The session of a match is the session offer every ticket's `sessions` contains, exactly equal
(`protocol`, `version`, `key`). When several qualify, the matchmaker MUST pick the one with the
smallest worst position across the tickets' lists, then the smallest sum of positions, then the
first one in the oldest ticket's order. When none does, the assignment has no `session`.

#### 8.2 Naming

Client names, session protocol names and vendor keys (section 10) are chosen by whoever owns them.
Nothing assigns them and the protocol reserves none. Owners SHOULD pick names unlikely to collide
with another project's, for example by prefixing them with a domain or repository they control.

The owner of a session protocol decides how its `key` is computed and SHOULD publish that along with
what `version` means. Builds that can play each other over the protocol MUST end up with the same
key, and builds that can't MUST NOT. A build fingerprint or a hash of the gameplay code are typical
choices. An empty `key` means `version` alone decides, which is only safe for names that can't
collide.

Implementations MUST accept protocol, client and vendor names they do not know.

#### 8.3 Matching rules

A matchmaker MUST:

- match only compatible tickets (section 8.1), of the same queue `kind`, `format` and `ruleset`, and
  treat all of those as one pool whatever their clients;
- never put two tickets of the same player in a match, nor a player with someone either of them
  `avoid`s;
- keep a `party` together (all `size` members, one team), and match it only once all its members
  have tickets;
- in direct 1v1, match two tickets when each one's `target` is the other's `player.connectCode`.
  If they play different games, end both with `incompatible` instead of waiting;
- in direct lobbies (3-4 players), match the format's number of tickets that share a `target`,
  when one of them (the anchor, whose own code is the target) is among them. The anchor takes
  seat 1.

A matchmaker SHOULD, and the reference matcher does:

- take tickets in age order, with `requeue` tickets first;
- seat players oldest ticket first and make seat 1 the host;
- in ranked queues, accept a player only if its rating is within a window of the group's mean
  rating. The window starts narrow and widens with time waited, and both sides' windows must allow
  it;
- keep players who name different `region`s apart until both have waited a while;
- balance teams by the sum of ratings;
- put the matchmaker-observed public address first in each player's `endpoints` (as `srflx`),
  then the ticket's own candidates, and give no endpoints for a `relayOnly` player;
- copy each ticket's `client` and `sessions` into its player entry.

### 9. Rendezvous

`rendezvous.kind` says how the players find each other. The matchmaker chooses it for each match,
usually based on the shared session protocol. For a mixed match it goes by what the clients can
handle, and `direct` works for any client that can reach an address.

| Member | Notes |
|---|---|
| `kind` | Required: `"direct"`, `"udp-mesh"` or `"room"`. |
| `address` | host:port. Required for `udp-mesh`. |
| `token` | This player's credential, secret. Required for `udp-mesh`; usual for `room`. |
| `room` | id. Required for `room`. |
| `url` | `wss://` or `https://` URL. Optional for `room`. |

#### 9.1 `direct`

The players connect to each other's `endpoints` themselves. Clients SHOULD connect from the same
UDP port the matchmaker observed, so the observed mapping is the hole punch, and SHOULD try the LAN
(`host`) address first when two players share a public address.

#### 9.2 `udp-mesh` (udp-mesh/1)

A small UDP server that tells every player the public address of every other player. Messages
use the normal netmatch envelope, one per datagram, and are sent from the same socket the session
will use.

1. Every player sends
   `{"netmatch":1,"type":"mesh.register","matchId":M,"playerId":P,"token":T,"localEndpoint":"ip:port"}`
   to `address` every 250 ms until the manifest arrives. `localEndpoint` is optional. M is the
   assignment's `id`, P the player's `id`, T `rendezvous.token`.
2. Once every player has registered with a valid token, the server sends each one
   `{"netmatch":1,"type":"mesh.manifest","matchId":M,"players":[{"playerId":P,"seat":S,"endpoint":"ip:port"},...]}`,
   players in seat order, where `endpoint` is the address the player's `mesh.register` came from.
   If a player registers again from the same address, the server resends the manifest, but no
   more often than every 200 ms and at most 20 times. UDP source addresses can be forged, so
   without that limit someone holding a token could aim the server at any address. The server
   ignores registers from addresses a peer couldn't be sent to (see "IP endpoint" in section 4).
   The client MUST ignore a manifest from any other address than the server's.
3. After that, the clients connect to each other however they like.

The matchmaker and the rendezvous server share the tokens. A token is valid for one player of one
match, until `expiresAtMs`.

#### 9.3 `room`

The players join a relay room called `room` (at `url` when given), presenting `token`. The session
protocol decides what goes through the room. It might relay game traffic, or only carry signalling
to set up direct links. The host seat creates or hosts the room; the session protocol MAY have the
other seats wait before joining.

### 10. Extension data

`profile`, `ext` and `rules` are JSON objects. In `profile` and `ext`, each top-level key is a
vendor or protocol name, and its value is an object that vendor defines. For example:
`"profile": {"my-client": {"layout": "0a1b"}}`. A receiver MUST ignore vendors it does not know.
Vendor keys are named like everything else (section 8.2).

#### 10.1 Rules

`rules` holds whatever game settings the matchmaker picked for this match (`MatcherConfig::rules`
in the reference library). The protocol treats it as opaque. Clients of the same game SHOULD agree
on the contents under a shared vendor key, for example `"rules": {"my-game": {"rounds": 3}}`.
Clients MUST ignore members they don't recognize.

### 11. Errors

| Code | Meaning |
|---|---|
| `bad_request` | The message is malformed or breaks a rule of this spec. |
| `unauthorized` | Missing or wrong credentials. |
| `banned` | The player is banned. |
| `outdated_client` | The client must update; see `latestVersion`. |
| `unsupported_queue` | The matchmaker does not run this queue, format, ruleset or game. |
| `incompatible` | A direct opponent was found but plays a different game (section 8.1). |
| `not_found` | A direct `target` names no account. |
| `expired` | The ticket outlived `expiresAtMs`. |
| `replaced` | A newer ticket from the same player replaced it. |
| `rate_limited` | Try again after `retryAfterMs`. |
| `match_aborted` | A matched player left before the match began; search again. (Live matches end with the `match.aborted` message, section 6.8; this code is for matchmakers that report it through `error`.) |
| `server_error` | Something went wrong on the matchmaker. |

A client MUST treat codes it does not know like `server_error`. Clients use `timeout`,
`disconnected` and `protocol_error` for their own failures; a matchmaker MUST NOT send them.

### 12. Client state machine

```
Idle --create--> Submitting --accepted--> Queued --match.found--> Matched
                     |                      |  \--cancel--> Cancelling --cancelled--> Cancelled
                     |                      |                    \--match.found--> Matched
                     +--error/timeout-------+--error/expired/disconnect--> Failed

Matched --decline--> Declining --match.aborted/timeout/disconnect--> Aborted
   \------------------------match.aborted-------------------------> Aborted --requeue--> Submitting
```

- Submitting: fail with `timeout` if no `ticket.accepted` or `error` comes within 5 s.
- Queued: fail with `expired` if nothing comes by `expiresAtMs` plus a grace period (5 s).
- A cancel issued while Submitting is sent as soon as `ticket.accepted` names the ticket.
- Declining: if no `match.aborted` comes within 5 s, the match is over for this client anyway.
- Aborted: searching again sends a new `ticket.create` with `requeue: true` (and, after an
  `unsupported` decline, the other players' ids added to `avoid`).
- Messages for other request or ticket ids are not this search's, and MUST be ignored.

### 13. Security and privacy

- `auth.token`, `rendezvous.token` and any vendor member holding a credential are secrets.
  Implementations MUST NOT log them. The reference library's `RedactForLog` replaces every member
  named like a secret (`token`, `...Token`, `..._token`, `...Key`, `..._key`, `password`, `secret`).
- Endpoints reveal players' IP addresses to their opponents. A client MUST let players choose
  `relayOnly`, and a matchmaker MUST honour it by giving that player's peers no endpoints and
  choosing a rendezvous that does not need them.
- Matchmakers SHOULD rate-limit `ticket.create` per account and per address, and MUST bound
  everything they keep per ticket (the limits here make every ticket at most 64 KiB). They SHOULD
  also bound the total number of queued tickets, answering `rate_limited` when full, and the work
  one matching pass does per ticket, so that a flood of tickets that can't be matched with each
  other can't stall the matchmaker.
- WebSocket transports SHOULD use TLS. ENet carries no encryption, so tokens sent over it SHOULD be
  short-lived.
- Matchmakers MUST NOT forward `ext` to other players, and SHOULD check `profile` sizes.
- Everything in an assignment that describes another player came from that player's ticket:
  `displayName`, `client`, `sessions`, `profile` and `endpoints`. Clients MUST treat it as
  untrusted input. In particular, never build a shell command line out of it. Pass values as
  separate arguments, and check anything from `profile` before using it. The character rules in
  section 4 limit what ids and idents can hold, but they are a backstop, not a substitute.
- Clients SHOULD only send hole-punching packets to endpoints that pass the "IP endpoint" rule, even
  when talking to a matchmaker that doesn't enforce it.

### 14. Limits

| What | Limit |
|---|---|
| Message | 64 KiB |
| JSON nesting | 64 levels |
| Players per match | 4 |
| Session offers per ticket | 16 |
| Endpoints per list | 16 |
| `avoid` | 64 ids |
| `pingsMs` | 32 regions |
| `profile` | 4 KiB serialized |
| `ext`, `rules` | 16 KiB serialized each |

### 15. Conformance

Each file under [vectors/](vectors) is a single netmatch/1 message. Any implementation of this
version, in any language, MUST accept every message in `vectors/valid/` and MUST refuse every
message in `vectors/invalid/`.

Decoding a valid message and encoding it again should give back the same JSON. To make that work,
the files leave out anything an encoder would drop anyway: empty strings, `false`,
`requeue: false` and `deviation: 0`.

Each invalid message breaks a single rule, and its filename says which.
`schema/netmatch-1.schema.json` checks message structure, but some rules can't be expressed in JSON
Schema: duplicate keys, seat numbering, team sizes, party size versus format, own-code checks,
canonical connect codes and which IP addresses an endpoint may use. A schema validator alone will
let those through. They're only in this text and the reference implementation, and a real
implementation has to catch them.

In C++, `netmatch_tests` runs the vectors, and `netmatch-validate vectors/valid/*.json` checks
files from the command line. In other languages, load each file and check that it's accepted or
rejected. If you add a vector, add it to the tests here as well as your own.

The C++ library in this repository is the reference implementation, not a requirement. A client or
matchmaker written in another language conforms by passing the vectors and following this text.

### 16. Versioning

Messages carry `"netmatch": 1`. That number only goes up for changes old implementations would
misread.

- New optional members, error codes, rendezvous kinds and queue rule sets are minor
  additions. They keep `netmatch: 1`, and old receivers ignore what they don't know
  (section 4).
- A change old receivers would misread (a member changing meaning, a new required member) needs
  `netmatch: 2`. A matchmaker MAY serve several major versions on one endpoint, telling them apart
  by the envelope's `netmatch`.
- Each addition comes with its vectors, so every implementation can check it.

The library has its own semver version in `netmatch/version.h`.
