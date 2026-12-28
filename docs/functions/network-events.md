# Network events

This is a dictionary separate from the game events: with it the two sides drive
the connection itself, not the world. The number travels in `PostRemoteEvent`
(game event type 11) together with a category.

## Where it comes from

`BF2.exe` registers them itself, and both the number and the name are visible
in that same function:

```c
basic_string(local_20, "ECNetworkNELoadComplete");
(**(code **)(*DAT_009ff964 + 0x34))(6, 2, local_20);
```

That is "category 6, number 2, name". There are no symbols in the client, but
there are the strings with the events' names — and they gave the whole table.

Every number we had previously derived by measurement against the server
matched: 2 and 4 from the jump table of `GameServer::handleNetworkEvent`, 6 by
a separate trial, and 11, 13, 17, 18, 19, 20 from what those branches call.

## The table

| # | name | what it means |
|---:|---|---|
| 1 | `NEDataBlockReady` | a data block has been assembled |
| 2 | `NELoadComplete` | the client has loaded the level |
| 3 | `NEStartSimulation` | start counting |
| 4 | `NEDatabaseComplete` | the client has received the player base |
| 5 | `NEReset` | the round was reset; the client must answer it (below) |
| 6 | `NESelectSpawnGroup` | the player picked a spawn point |
| 7 | `NESelectTeam` | the player picked a team |
| 8 | `NESelectKit` | the player picked a kit |
| 9 | `NEPlayerSpawned` | the player has spawned |
| 10 | `NEPlayerDead` | the player has died |
| 11 | `NEStringReceived` | a string was received |
| 12 | `NESuicide` | suicide |
| 13 | `NERadioMessageReceived` | a radio message |
| 14–16 | `NETraceComplete`, `NETraceFailed`, `NETraceResourceConnect` | tracing |
| 17 | `NENetworkableDestroyed` | an object is gone — refresh visibility |
| 18 | `NERemoteConsoleCommand` | a command in Python |
| 19 | `NERemoteConsoleFeedback` | the console's answer as a data block |
| 20 | `NEEndOfRoundGuard` | end-of-round acknowledgement |

## How to send them

`PostRemoteEvent` (type 11) carries: 4 bits of category, 32 bits of number,
32 bits of delay (float), 8 bits of data length and the bytes themselves.

The events that carry a value expect a **32-bit number** in the data. That is
visible in `handleNetworkEvent`: for the spawn-point choice it takes the
buffer's first four bytes and passes them to `gameLogic`:

```
rax = node->[0x30]      // pointer to the data
r12d = *(int*)rax       // the value itself
gameLogic->[0xe8](gameLogic, player, r12d)
```

## The round's resets and the client's answers

Taken from OpenBF2 (`GameClient::handleEvent`, `ServerGameLogic::uPlaying`,
`ServerGameLogic::reset`, `GameServer::confirmReset`); the client's answers were
also seen in `BF2.exe` (handler 0x4d61c0, jump table 0x4d6734) and the reset in
the Linux server (0x4a7a90, 0x455890, 0x45e450).

What the server sends, and what the original client does with it:

| server sends | category, number | client (`BF2.exe`) | ours |
|---|---|---|---|
| the database is pushed | 6, 4 | answers 6, 4 (0x4d6278) — **only then** | the join's `Database` step waits for it |
| database acknowledged | 6, 3 `NEStartSimulation` | marks itself running, sets the connection type (0x4d621d); no answer | `simulationStarted` |
| status | 0, 1 = status | `ClientGameLogic` stores it | `gameStatus`, logged |
| round reset | 0, 6 | `ClientGameLogic::reset` | `resetRound()` |
| revive | 0, 14 | `ClientGameLogic::handleEvent` reads the first two bytes as the revived soldier's network ID (0x4e1fed), resolves the object (0x4e1ffa), and calls its component's slot 0x4c if present (0x4e200c) | Clear the ragdoll and resume control for the local soldier. Use the matching controlled state when present. |
| round reset | 6, 5 `NEReset` = highest network id | rewinds its ids, compares, answers 6, 5 (0x4d62ff) | answers 6, 5; `resetRound()` |
| begin round | `BeginRoundEvent` (type 56): state 32, next tick 32 | `executeClient` | `beginRoundState`, logged |

**Why the answer to `NEReset` matters.** `ServerGameLogic::reset` sends it and then
calls `resetConnections`, which clears every connection's reset flag (+0x1c on
Linux) and resets its ghost manager. The server's frame ghosts a connection and
plays its actions only when `state == 4 && +0x1c`; `confirmReset` — the server's
handler for the client's 6, 5 — sets the flag again. A client that does not answer
gets events and nothing else, forever: no ghosts, no controlled-object state, its
actions unanswered. That is the "spawned and cannot move" stall.

**When it happens.** `ServerGameLogic::uPlaying` walks the begin-round states:
0 → (coop: `reset`) → 1 "waiting for players" → once the alive humans reach
`sv.numPlayersNeededToStart` (coop: at most `maxPlayers`), or there are bots and
the mode is not coop: `reset` again, then 2 the countdown (`sv.startDelay`, 0 with
bots) → 3 the round is on. So on a coop server with bots and nobody alive since
the map started, **our own spawn is what resets the round**: the soldier we just
got is swept away, `Player::reset` clears our spawn group (+0xD4), and the spawn
screen has to be answered again.

**Our sending of 6, 4 on a timer was a race.** The server's `clientSendDatabase`
puts the connection to state 3; our 6, 4 puts it to 4. Sent before the server had
pushed the database, ours was overwritten back to 3 — and a connection below 4 is
never ghosted. The original sends it only as the answer.

What the log says: `game status: …`, `round: … (state N)`, `ROUND RESET by the
server … answered`, `round reset: the soldier is gone …`; `NO GHOST STREAM for
5 s` with the round's state when the stream stops; `NOT HANDLED: …` for every
remote event nothing acts on (the HUD's once per kind, by the engine's name).
`capture_scan <capture> --remote` lists them in a recording.

**And why we did not see `NEReset` at all at first.** The reset packet on a live
coop server carries a `CommanderEvent` (19) right after the bots' deaths, and the
next ones the squads' orders (24). Neither had a skip of its own, so the walk
broke on them and `NEReset`, `NEStartSimulation` and the status behind them were
lost. Every "branchy" event now has its skip, by its `deSerialize` in OpenBF2
(`Game/GameEvents/<Name>.cpp`): 15, 19, 20, 22, 24, 26, 30, 32, 34, 49, 50
(`skipEvent`, src/net/src/bf2_events.cpp; the packet itself is
tests/data/bf2-round-reset.bin). A walk that still breaks says so once per type:
`EVENT WALK BROKE on type N <name>`, and `capture_scan --all` marks the packet.

## The player spawning

The server spawns those whose `Player::getSpawnGroup() > 0` — that is visible
in `ServerGameLogic::uPlayingSpawning`, and the check itself sits in entry
0x2b0 of `Player`'s method table. It is `NESelectSpawnGroup` that sets that
field.

So the spawn chain is: `NESelectTeam`, `NESelectKit`, `NESelectSpawnGroup`.
Each of them has been verified to arrive and to be dispatched by the server.

## The NEDatabaseComplete trap

At first it looked as though events were being lost in transit: event 7 sent on
its own worked, but in a queue with others it did not. Measurement showed
otherwise. A breakpoint in `GameEventManager::processReceivedPacket` printed
the number of every batch received:

```
batches 0, 1, 2, 3, 4 — and then silence
```

Batches 5, 6, 7 never even reached the event parsing. At the same time it was
visible that after event 4 the server **stops sending pings**. So it is neither
packet loss nor our packing: after `NEDatabaseComplete` the server simply stops
talking to us.

We removed that event — and the whole chain went through: 2, 7, 8, 6, and after
it `ServerGameLogic::spawnPlayer`. The real client evidently does not send it
here; we do not send it at all.

The more general lesson: when something is "lost", it is worth checking first
whether we broke it ourselves with the previous action.

## Why there are no ghosts: the content check

We measured one thing at a time and got to the end of the chain.

The server **does** send ghosts — a breakpoint on the write branch fires
hundreds of times. But not to us: in our session every packet goes out with
events, and the server puts ghosts into the empty ones. So our connection has
not grown into the required state.

The state is moved by `GameServer::clientSendDatabaseComplete`, and everything
is visible in it:

```
if (client number != 0x81 and serverInfo->[0x4a]):
    if (client->getContentValid())  -> continue
    else -> queue for disconnection, reason 27
client->state = 4                 // exactly what isClientReady wants (> 3)
send the client NEStartSimulation
```

So `NEDatabaseComplete` does not "break the connection" — it drives the server
to a check we do not pass, and it disconnects us. Hence the silence we saw:
after it the server simply stops talking to us.

The flag `serverInfo->[0x4a]` is set by `GameServer::init` from
`loadMiscFingerprints`, and that computes the checksum itself
(`ChecksumContext::runMiscChecksum`) — it cannot be turned off by a setting.

`contentValid` is set by the `ContentCheckEvent` (type 46): three 128-bit
hashes. The server compares them in `GameServer::onContentCheckEvent`, using
`MapInfo::getChallengeOrdinal()`.

So the full chain is:

1. `ClientInfo`
2. **`ContentCheckEvent`** — three hashes
3. `NEDatabaseComplete` — state 4, the server sends `NEStartSimulation`
4. `NELoadComplete`
5. `NESelectTeam`, `NESelectKit`, `NESelectSpawnGroup`
6. and only then the ghost stream

We stopped at the second step: to pass it, the checksum computation has to be
repeated exactly as the game does it.

## Spawning works, and there are still no ghosts

`capture.py --stage spawn` goes the whole way and the server spawns the player
— that is visible from a breakpoint. But the ghost stream stays empty, and the
cause has not been found. The event parsing is nearly exact at that: of 25
packets only one is left with a long unread tail, so it does not look like a
shift.

The likeliest suspicion is the connection's state: `GameServer::isClientReady`
requires it to be above three, and it is moved by `clientLoadComplete` and
`clientSendDatabaseComplete`. The second is exactly the event that cuts our
conversation short. Apparently the server itself is supposed to raise it, not
the client.

## Transplanting names into BF2.exe

BF2.exe has no symbols, but both binaries have the same `Debug` checks, and
each carries the path of a source file with a line number. In the Linux server
the function's name is known next to such a check.

`tools/transplant_symbols.py` matches the "file + line" pairs and gives a table
"address in BF2.exe -> function": 335 matches, 249 distinct functions, seven
seconds of work. With `--script` it produces a ready Ghidra script that renames
everything at once.

A check against something known: the tool named
`ClientConnection::ClientConnection` exactly the function we had previously had
to work out by hand from the number of checks in the constructor.


## The content check: how it works

`GameServer::onContentCheckEvent(client, hash1, hash2, hash3)`:

```
client = getClient(number)
if (client and client->state <= 1)   -> return, do nothing
if (serverInfo->[0x4a] == 0)         -> return
the three hashes -> into strings
number = MapInfo::getChallengeOrdinal()
four lookups in the fingerprint tables by that number
comparison; on a match -> the content is considered valid
```

Two things that cost time:

**The state has to be greater than one.** While the client has only just
registered, its state is exactly 1, and the server simply ignores the check —
silently. So `NELoadComplete` has to be sent first, and only then the check.

**The first hash is not from a file.** The tables `std_archive.md5`,
`std_archive_mod.md5`, `bst_archive.md5`, `bst_archive_mod.md5` lie in the
mod's directory and have the form "number + md5", but the second and third
hashes are compared against them. The first is compared against what the server
computed itself at startup (`loadMiscFingerprints` ->
`ChecksumContext::runMiscChecksum`) and keeps in field `0x208` of its object.

The value for our rig is `1bb87eb2398987fe2111d26dca42e505`; it is the same
between restarts, because it is a checksum of files. It can be read with a
breakpoint, and that is exactly how we verified that a match occurs.

The challenge number from `getChallengeOrdinal()` is **0**, not the number that
stands at the start of the level block. Those are different things.

## The order that works

```
ClientInfo
NELoadComplete          (the state becomes greater than 1)
ContentCheckEvent       (the content check matches)
NEDatabaseComplete
NESelectTeam, NESelectKit, NESelectSpawnGroup
```

That has not produced ghosts yet: after the content check
`clientSendDatabaseComplete` reached neither the "state 4" branch nor the
refusal branch. What exactly stops it is the next question.

## The real obstacle: five batches

After the content check it turned out the matter was not about events at all.

We sent eight identical harmless events in a row. The server accepted
**exactly five batches** — numbers 0, 1, 2, 3, 4 — and fell silent:

```
>>batch field5=0
>>batch field5=1
>>batch field5=2
>>batch field5=3
>>batch field5=4
```

Beyond that the breakpoint no longer fires even in
`ClientConnection::processReceivedPacket`, so the packets vanish at the network
level, before the streams are parsed. And at that:

- **there is no disconnection** — `closeClientConnection` is not called;
- the server stops sending **pings** too, so it is silent in both directions;
- it does not depend on the events' content: the same with
  `NEDatabaseComplete`, with the content check and with eight identical
  `NELoadComplete`.

So everything we had previously explained by the events' content was actually
running into this limit. The spawn chain worked only because it fitted into
five batches.

### What taking the numbering apart showed

`NetServer::handleDataPacket` has a check: a packet with **the same number** as
the previous one accepted is discarded. That is visible directly:

```
>>data seq=0 expects=0   -> discarded
>>data seq=0 expects=0   -> discarded
>>data seq=1 expects=0   -> handed to the client
```

So the six-bit counter has to grow with **every** packet sent, and ping replies
spend it too.

At first I decided the opposite — that the counter counts only data packets and
that pings must not touch it — and even got better numbers on the probe. That
turned out to be wrong: in the client the same change left one packet instead
of twelve, and a measurement showed why — a ping and the next data packet got
the same number, and the second was discarded as a duplicate. The change was
reverted in both places.

### There is no five-packet wall

The packet filter was checked separately (`PacketFilter::processPacket`, which
everything arriving in the socket passes through): it let all 17 of our packets
through and discarded none.

And in a clean experiment the probe calmly goes the whole chain — the level,
the content check, the base, the team, the kit, the spawn point — and receives
the full world stream from the server. So the earlier "the server accepts
exactly five batches" was a consequence of the broken numbering in those
attempts, not a separate limit.

## The connection's state: measured

We read the state field straight out of the connection object on every packet
received:

```
state 0 -> 0 -> 0 -> 1 -> 3
```

- `1` is set by `clientSendPlayerDatabase` during registration;
- `3` is set by `NELoadComplete`;
- `4` is set **only** by `clientSendDatabaseComplete`, and `isClientReady`
  requires exactly more than three.

## There is a five-data-packet limit after all

Measured cleanly: the server processes exactly **five** of our data packets,
after which none reaches `handleDataPacket`. Ping replies do not count and keep
going. The filter (`PacketFilter::processPacket`) lets everything through, so
the packets vanish inside `NetServer::_update` — between the filter and the
parsing. Why exactly is not established yet.

It can be worked around: put **all the events into one packet**. Then the chain
fits into five packets, and `clientSendDatabaseComplete` is finally called.

## Where we stand now

Hard facts, each measured more than once:

- the connection's state grows `0 -> 1 -> 3`; `isClientReady` requires more
  than three, and only `clientSendDatabaseComplete` sets the four;
- the server does write ghosts (dozens of times per session), but **into its
  own local connection**, not to us — because we do not pass `isClientReady`;
- `GameServer::getConnection(0)` works for us: 758 successful lookups in a row.
  Our connection is in the table;
- our data packets stop being processed after the fourth or fifth. The filter
  lets everything through, so they vanish inside `NetServer::_update`.

What has been checked and does **not** explain the loss:

| assumption | result |
|---|---|
| rate limiting | 8-second pauses gave not more but fewer (4 instead of 5) |
| the acknowledgement mask | a zero mask instead of `0xFFFFFFFF` changed nothing |
| the packet number | the server discards only duplicates, our numbers grow correctly |
| the content check | it passes on its own, the hashes do match |

The packet loss is the bottleneck: everything else we took in turn for the
cause — the `NEDatabaseComplete` event, the content check, an empty
`getConnection` — turned out to be a consequence of the needed packet simply
not arriving. Three times in a row a conclusion was drawn from a single
observation and three times it proved wrong; from here on every hypothesis is
worth checking with at least two runs.

The next step: take `NetServer::_update` apart to the end — from the filter to
`handleDataPacket` — and find the branch our packets are discarded by.

## What was learned about the measurement itself

In the end it turned out that part of the observations was an artefact of the
instrumentation. gdb breakpoints stop the process on every hit, and there were
hundreds a second — the server slows down from that and its socket queue
overflows. That is precisely where the packet "disappearances" in some of the
experiments came from.

Without gdb the picture is different: the packets arrive, but the chain still
does not complete.

The second trap was in the temporary scripts. `capture.py --stage player`
registers a player reliably (`admin.listPlayers` shows the entry), while the
scripts I hacked together do not, even though they apparently do the same
thing. So the discrepancy is in them, not in the protocol. The conclusion for
further work: run experiments only through `capture.py`, not through one-off
scripts.

The content check was added to `capture.py --stage spawn` (the first hash is
passed with the `--misc-hash` flag), but an end-to-end run does not yet add up:
the level block does not arrive in time at this stage.

## Spawn groups: the number comes from the server, not from the level

Right after registration the server sends **24** `CreateSpawnGroupEvent` events
(type 57). It is their number that `NESelectSpawnGroup` expects — our control
point numbers from `GamePlayObjects.con` mean nothing to the server.

The layout from `CreateSpawnGroupEvent::deSerialize` (0x424520) is cross-checked
against the constructor, whose signature survived in the symbols:

```
CreateSpawnGroupEvent(unsigned char, unsigned short, int,
                      bool, bool, bool, unsigned char, unsigned char)
```

The wire order differs from the constructor's; it is visible from the sequence
of reads and the offsets they land in:

| bits | offset | what it is |
|---|---|---|
| 8 | +0x10 | the group's number in the server's list |
| 4 | +0x14 | the team (`group->[0x38]()`) |
| 1 | +0x18 | `group->[0x58](0)` |
| 1 | +0x19 | the group's field 0x9a |
| 1 | +0x1a | the group's field 0xa0 |
| 8 | +0x1b | the position, X axis |
| 8 | +0x1c | the position, Z axis |
| 16 | +0x1e | **the network id** — this is what we send |

The event is created by `SpawnManager::createSpawnGroupOnClients` (0x4b96e0).

### Packing the position

`SpawnGroup::getUnsignedWorldPosition` (0x4b94b0):

```
half = GLSWorldSizeX / 2            (1024 by default, the level sets its own)
pos >  half -> 255
pos < -half -> 0
otherwise  byte = (int)((pos + half) / (2 * half) * 255)
```

The multiplier 255 sits as a constant at 0xb355bc. In reverse:
`pos = byte / 255 * worldSize - worldSize / 2`.

### What a live server gives

Dalian Plant, 16 slots:

```
id 515, team 1, position -84 -269     powerplant       (-92.3, -260.8)
id 516, team 2, position -173 -68     constructionsite (-151.8, -58.9)
id 517, team 0, position  76  -60     reactors         (88.0, -40.0)
id 518, team 0, position -237 -245    mainentrance     (-254.0, -210.0)
```

Two independent signs agree: the team field gives 1, 2, 0, 0 — exactly like
`gameLogic.setTeamName` and the flag owners in `Init.con`, and the unpacked
positions land 12..39 m from the flags. The discrepancy is expected: a group's
position is the average of its spawn points, not the flag itself.

The other 20 groups have ids 578..597, a "first" field of 192..211, alternating
teams (1, 2, 1, 2, ...) and a position exactly at the centre — those are the
squad groups.

## The server breaks the connection on two events

For a long time it looked as though there was no ghost stream because of a
parsing error of ours. In fact the server was simply **disconnecting us**, and
we were counting its packet as "other".

The disconnect packet is `05 b0 01 00 00 00 00 10`, kind 5 (`Disconnect`), and
it arrives three times in a row. Measured from the server's side too: in
`admin.listPlayers` our player vanishes on the same second.

Two experiments (`--no-content`, `--no-database` in our client):

| what we send | when the break happens |
|---|---|
| the content check + `NEDatabaseComplete` | right after the check |
| `NEDatabaseComplete` alone | right after it |
| neither | **no break** |

Without those two events the whole spawn chain goes through, the connection
stays alive (14 pings over 30 seconds against 4-5 with them), and the server
keeps the player in the list.

## The challenge number: found, where to take it from

That was the whole blockage. The server picks the number **at random when it
loads the level** — `GameServer::loadPath` (0x45e490) does `srand(time)` and
`rand() % 10`, and then `MapInfo::setChallengeOrdinal`. Then
`onContentCheckEvent` (0x462390) takes `getChallengeOrdinal()` and looks for
exactly that line in the four fingerprint tables. No match — the player is
disconnected.

We were taking the number from the first number of block 5 and always got 1. In
fact block 5 (28 bytes) is simple: `u32`, level name, mode, size. There is no
number in it at all.

The number lies in **block type 2** — that is the real `MapInfo`, the one
`MapInfo::updateNetBuffer` (0x4168b0) assembles. The field order from there:

```
u16 length + string   the game mode
u16 length + string   the path to the levels
u16 length + string   the level's name
1 sign bit + 31 bits  how many slots
1 bit                 whether there is a commander
1 sign bit + 31 bits  the challenge number
```

The numbers are written not as a whole word but as a sign and 31 bits — which
is exactly why they were invisible when the block was read as bytes.

A live block (40 bytes):

```
06 00 "gpm_cq"  07 00 "Levels/"  0c 00 "dalian_plant"  20 00 00 00 11 00 00 00 00
```

The tail `20 00 00 00 11 00 00 00 00` gives, in bits, **16 slots**, **there is a
commander**, **challenge number 4**. The first two match `sv.maxPlayers 16` and
the fact that the commander is enabled on the server — three independent
confirmations on one tail.

With the right number the content check passes, there is no break, and the
server starts sending the world at once: 63 ghost-stream packets, 166 state
updates, 41 objects, and in the very first packet "there is a controlled-object
state" — that is our soldier.

## How it looked while the number was unknown

The ghost-stream flag in a data packet is now read separately (`ghostFlag`),
and it answers unambiguously: in 8 packets out of 9 the server **sets it to zero
itself**. So our parsing is sound, and the world is absent because the server
does not send it.

So the chain `NESelectTeam`/`NESelectKit`/`NESelectSpawnGroup` alone is not
enough for spawning: something else the real client does is missing. The next
step is to find the condition under which `ServerGameLogic` starts sending
state, and what exactly the server dislikes about the content check.

## The spawn condition on the server: fully reversed

`ServerGameLogic::uPlayingSpawning` (0x4ab5a0) is a loop over the players, and
it holds exactly two checks:

```
for every player:
    if player->getIsAlive()          -> skip   (slot +0xd8)
    if player->getSpawnGroup() <= 0  -> skip   (slot +0x2b0)
    group = spawnManager->getSpawnGroup(player->getSpawnGroup())
    point = group->getSpawnPoint(player->getIsAIPlayer())
```

The slot names are taken from `dice::hfe::Player`'s method table (0xb34da0),
not guessed.

`ServerGameLogic::selectSpawnGroup` (0x4a4160) does nothing but
`player->setSpawnGroup(value)` (slot +0x2a8). So the number we send in
`NESelectSpawnGroup` lands in the field **as is**, without translation.

The key into the group map is visible from `SpawnManager::addSpawnPoint`
(0x4ba820): when the group number is not given (-1), it takes
`spawnPoint->[0x60]()` and calls `getCreateSpawnGroup` with it. So the key is
the identifier of the spawn point itself, not the network id from
`CreateSpawnGroupEvent`.

### The group number: the small one, not the network one

Captured traffic of the original client (`sudo tcpdump -i any -w /tmp/bf2.pcap
"udp port 16567"`, parsed with `tools/linuxded/pcap_bf2.py`) answered this in
one go:

```
23.54s  cl->sv  NELoadComplete
24.67s  cl->sv  NEDatabaseComplete
24.96s  sv->cl  NEStartSimulation        <- this the server sends, not the client
25.06s  cl->sv  NESelectKit = 2
32.44s  cl->sv  NESelectKit = 4          <- the player picked the engineer
34.38s  cl->sv  NESelectSpawnGroup = 2   <- DONE was pressed
34.48s  sv->cl  NEPlayerSpawned = 1      <- the server confirms the spawn
```

So `NESelectSpawnGroup` expects a **small number** — the same one that arrives
as the first field of `CreateSpawnGroupEvent` (1..4 for Dalian's four flags).
Neither the group's network id (515..518) nor the level's control point number
(401..404) will do, plausible though both looked.

Two more conclusions from the same dump:

* `NEStartSimulation` is sent by the **server to the client**, not the other way
  round — our `--start-sim` experiment was a wrong guess;
* the original does not send `NESelectTeam` at all in this pass: it accepts the
  team the server assigned.

With the right number everything works: the server answers `NEPlayerSpawned`,
and a new soldier object appears next to the flag.

### Which object is ours

A soldier in BF2 is a controlled object too, and the player "occupies" it just
as they do a vehicle. The server sends the spawn reply in **one packet**, and it
holds everything needed:

```
34.48s  server->client  120b
   CreateObjectEvent: template 3284, id 1794
   EnterVehicleEvent: player 1 -> object 1794
   CreateKitEvent; HandlePickupEvent
   NEPlayerSpawned = 1
```

So: our own player number comes from `CreatePlayerEvent` (the server assembles
the name as "clan tag + space + name", so we compare by the tail), and our own
object from `EnterVehicleEvent` by that number. `ExitVehicleEvent` (type 10)
clears it. No distances to a flag and no guesses.

The same `CreatePlayerEvent` also says the **team** the server assigned. That is
the source of truth: the original client does not send `NESelectTeam` at all in
this pass but takes what it is given. So the spawn screen has to show the
circles on the flags of exactly that team — otherwise DONE asks for another
team's flag, and the server is entitled to refuse.

### Which kit a soldier wears

The rest of that spawn packet names the kit, for every player's spawn alike:

| event | reader (Linux server) | fields |
|---|---|---|
| `CreateKitEvent` (31) | `deSerialize` 0x422b30 | template 32 bits (+0x10), network id 16 (+0x14), position 3 raw floats (+0x18), 4 bits (+0x24), 4 bits stored minus one (+0x28) — the last two purpose not established |
| `HandlePickupEvent` (14) | `deSerialize` 0x428a60 | player 8 bits (+0x10), id 16 (+0x12), id 16 (+0x14) |
| `HandleDropEvent` (13) | `BF2.exe` 0x53d680 | player 8 bits (+0xc), item or kit network ID 16 (+0xe), dropper network ID 16 (+0x10), position 3 raw floats (+0x14) |

`HandlePickupEvent::executeClient` (0x428860) looks both ids up in the network
manager and calls `GameLogic::handlePickup(object +0x12, player, object +0x14,
true)` (vtable 0x1d8). Measured on the live co-op server over 21 pickups: the
+0x12 id was always a kit `CreateKitEvent` had just named, and +0x14 a soldier —
heavy soldiers took AT, Support and Assault kits, light ones Medic, Engineer,
Specops and Sniper, as the levels' `Init.con` pairs them. A soldier that spawned
before we joined has no known kit until it spawns again.

The drop handler resolves both object IDs and the player. If all three exist,
`BF2.exe` 0x53d605..0x53d620 calls the game logic with the item first and the
dropper third, then sets the item's position. OpenBF2 uses the kit creation,
drop, and pickup events to track which kit is on the ground and which soldier
is wearing it. The first-person inventory is rebuilt when the carried kit ID
changes, including a swap between two instances of the same kit template.

`BF2.exe` 0x690704..0x690718 registers `c_PIDrop` as action 34, which is bit
26 in the wire button mask. Retail `Settings/Profiles/Default/Controls/Infantry.con`
binds it to G with `c_CMNonRepetive`. OpenBF2 sends the action for a single tick
and lets the retail dedicated server resolve the pickup. The ground mesh uses
`geometry.dropGeom` from the kit's template (for example, `Kits/US/US_Medic.con`
in `Objects_server.zip`). The controlled-soldier snapshot after pickup supplies
ammunition for the selected weapon and identifies the kit instance.

The retail protocol carries no per-weapon ammunition for a kit on the ground.
The `KitNetworkable` vtable in `BF2.exe` is at 0x8c7040. `getNetUpdate` at
0x635f60 returns success without writing bits. `setNetUpdate` at 0x4d2ab0
returns without reading any. The kit creation and drop events carry the fields
listed above. The kit template describes the loadout, while current ammunition
comes from the controlled soldier's weapon snapshot.

On FuShe Pass, two OpenBF2 clients swapped between MEC Spec Ops kits with the
same template number (3116). Windows received kit 1025 on its existing
soldier 1664 at tick 3944. The rifle had the donor's 19 rounds in the pickup
tick. Selecting the pistol gave the donor's 12 rounds at tick 4556.
Windows reloaded the rifle, then macOS picked up kit 1025 at tick 6332 and
received 30 rifle rounds and four magazines, including the one loaded.

In a separate two-client run on the FuShe Pass retail LAN server, the donor
dropped kit 1025 with 21 rifle rounds. The packet walks for ticks 33107–33432
accounted for all 12,693 declared ghost records across the two captures.
They contained zero kit state records, kit events, or controlled snapshots
for kit 1025. At tick 33433, the receiving client's pickup event and
controlled snapshot named kit 1025, and the snapshot reported 21 rifle rounds.

On the FuShe Pass retail LAN server, the client sent the pickup action near
kit 1473. The server's `HandlePickupEvent` assigned it to the local soldier
1665 and the world removed the kit from the ground. In a separate medic run
on the same server, the defibrillator revived bot 230 on its existing
soldier 1593. The ordered event stream contained category 0, event 14 with
that object ID in a two-byte payload.

In a separate FuShe Pass run, OpenBF2 was the patient. The server sent 65
controlled ragdoll updates for soldier 1665, then sent category 0, event 14
with the same ID when an allied bot revived him. The server kept the
controlled object assigned during man-down, and there was only one local
`NEPlayerSpawned` in the capture. The revive packet at server tick 1807
carried pose 2 and requested pose 2 (prone) with the ragdoll flag clear.
The two-client FuShe Pass run confirmed the same handoff for soldier 1790
at server tick 4901.
OpenBF2 starts in that pose when a live controlled state is delayed. An
observed soldier leaves the ragdoll on the same frame and uses the prone
branch of `soldiers/Common/Animations/AnimationSystem3p.inc` until fresh
pose data arrives. After the revive, control updates for
1665 advanced from action 1760 to 1935, with 102 updates carrying movement
input and 1.723 m of horizontal movement measured from server positions.
`test_session` also covers the resume path when the local session has
already cleared its spawned flag.

### Our own soldier is moved by the client, not by the server

That is the main thing we did not understand. After spawning the server **does
not send us the position of our own soldier**: it is not in the ghost stream's
records at all (verified — object 1794 is absent from the record list), and the
controlled-object state arrives only once.

The explanation is simple and confirmed by the method's name:
`PlayerControlObjectNetworkable::predict(float)`. The client computes its own
soldier's movement **itself** from its own input, and the server only corrects
it when the divergence is too large. So:

* to move, the player-action stream has to be sent (the first bit in a data
  packet is exactly that, and in the client's packets it is set);
* to avoid hanging in the air, that movement has to be computed by us: the
  server puts the soldier on the spawn point, and the fall from it is our
  business.

Both tasks are the same task.

## The controlled-object state: the start of the layout

`GhostManager::readControlObjectState` (0x445c30), called from
`processReceivedPacket` (0x446cc0) right after the stream's header, when the
flag is set in it:

```
12 bits                 a number at the start
1 sign bit + 31 bits    a counter
32, 32, 32              the position — also the compression reference point
16 bits                 the network id of the controlled object
1 bit ...               the rest of the state
```

Two fields are named not by guesswork but by what the function does with them:

* **the triple of numbers is the compression reference point.** Before it comes
  `BitStream::resetCompressionVector` (0x445cf7), after it
  `setCompressionVector` with that same triple (0x445d4b). Further along the
  stream the vectors are written as a difference from it. At the same time it is
  the soldier's position;
* **the 16 bits are our object's id.** The engine hands it straight to
  `NetworkManager::getObject` (0x445dc3), and the result to `getSoldier`
  (0x445e01).

The second closes the debt "recognising one's own soldier is a guess". On a
live server the id from the state matches the one the enter event gave (both
1794), and before spawning the controlled object is a different one — the spawn
screen's camera (257/258 on Dalian, with the position from
`setBeforeSpawnCamera`). So the soldier's position may be corrected by the
controlled-object state only when the ids match: otherwise spawning produced a
232-metre jump — from the camera to the spawn point.

### Why the controls were jittering

Three causes, and none of them in the protocol:

1. **The socket queue was growing.** We took **one** packet from it per frame,
   while the server sends more. The difference accumulated: over 30 seconds we
   managed to parse 41 data packets and 17 controlled-object states instead of
   ~286 and 268. We were looking at the world as it had been several seconds
   earlier, and every correction threw the soldier back.
2. **The prediction step was fixed at 1/60**, regardless of how long the frame
   actually lasted.
3. **We corrected before spawning too** — with the spawn screen camera's
   position.

After the fix the divergence between our prediction and the server is
**0.69 m on average, 1.0 m at most** (it was 16.3 and 232). That is small
enough that there is no need to smooth the position substitution yet — and so
no need to invent a constant for it.

About smoothing in the engine it is known that it exists, but **not for our
soldier**: `PlayerControlObjectNetworkable::predict` is empty (`rep retq` at
0x5d44e0 in the Linux server), and `local-prediction-lerpTime` (1.0 by default)
and `local-prediction-minDelay` (0.15) are read only by
`GenericProjectileNetworkable::predict`. The values were taken from
`Vars::getFloat` in a static initialiser (0x5cd025 and 0x5cd037) with the script
`tools/elf_symbol.py`.

The decoding was verified by an exact match: the first such packet on Dalian
gives `-50.0 185.0 -285.0`, and the level's `Init.con` has
`gameLogic.setBeforeSpawnCamera -50/185/-285`. So before spawning the server
holds us on the spawn screen's camera and sends exactly that.

### The spawn delay was ours

We separated the three selection events with a three-second pause, and after
DONE almost ten seconds passed before spawning. In the captured traffic the
original sends them when the player presses, and the server answers
`NEPlayerSpawned` within 100 ms. A pause is left only between the handshake's
steps — and even there the original sends `NELoadComplete` and the content check
**in one packet**, with `NEDatabaseComplete` 1.1 s later.

### Why we hang above the ground

Exactly and without guesses: all 24 of Dalian's spawn points have
`setSpawnPositionOffset 0/1.25/0`. The server puts the soldier 1.25 m above the
ground, and in the original he falls at once — but the fall is computed by the
client, and we do not compute it yet.

## The player-action stream

This is what the client moves its soldier with, and what our parser used to
stumble on in the client's packets: the first bit after the header is exactly
it.

It is read by `PlayerActionManager::processReceivedPacket` (0x44d670):

```
1 bit                  are there actions
4 bits                 how many sets in the packet
9 bits                 a number (200, 232, 334 in the dump — it varies)
1 sign bit + 31 bits   the input counter, +1 per packet
for every set:
    6 times: 1 sign bit + 15 bits of value
    32 bits  the button mask
    9 bits   (always zero in the dump)
    1 bit    a flag (one in the dump)
```

The set's size in memory is 28 bytes, and the offsets match exactly: six words
at +4..+0xe, a `u32` at +0x10, a `u32` at +0x14, a byte at +0x18.

### One action per tick, and the client plays the quantized one

`BF2.exe`, `FUN_005c0260` — the client's per-tick input step:

1. takes **one** `PlayerInput` off the queue at `+0x80` (or a zeroed one when
   the queue is empty);
2. hands it to the controlled object's interface 0xc4c5, vtable `+0x15c`;
3. `PlayerAction::set` (0x5bc890): every axis goes through 0x5bc5f0 —
   `value * 100.0` (0x8e9474), clamped to `±32767.0` (0x8e9470 / 0x8e9478),
   then `_ftol2` (0x83d84c), which **truncates** — into an int16; the buttons
   whose input is above 0.5 become mask bits (`c_PI*` number − 8);
4. `PlayerAction::get` (0x5bc6a0) turns the int16 straight back into
   `value * 0.01`;
5. that **quantized** input is set on the player (vtable `+0x40`, flag 1).

So the original simulates its own soldier with exactly the numbers the server
will receive, one action per game tick. A client that turns its camera with the
raw mouse, or sends one action per wall-clock interval, drifts from the server:
ours built the action every frame and sent whichever was current every 33 ms,
so at 60 frames half of the mouse movement never reached the server — a 360°
turn on our screen was about 180° in the original client watching us.

### What the axes mean

The captured traffic answered directly. The original sends three sets per packet
(a reserve against loss) thirty times a second, and in the seconds when the
player was running:

```
38.58s  forward 99, buttons 0     started running
38.88s  forward 99, buttons 32    pressed sprint
39.45s  forward 99, buttons 0     released
39.95s  forward 99, buttons 32    sprint again
40.21s  forward 0                 stopped
```

These older infantry fixtures contain forward 99; this is not a protocol
full-scale limit. `PlayerAction::set` above maps unit input to 100. The Retail
1.50 FAAV capture `build/retail-captures/pixel7-fushe-drive-20261118-224627/server.pcap`
contains throttle/yaw +100/+100 at action 2837 and throttle -100 at 2873.
The later infantry measurements and FAAV audit are recorded in
`docs/retail-1.50-gameplay-parity.md`.
**The fifth and sixth** twitch slightly all the time between −169 and 169 — that
is the mouse. **The button mask: bit 5 (value 32) is sprint.** The other three
axes never once departed from zero in the whole dump, so we do not name them.

### And the server began correcting us at once

While we sent no input, the controlled-object state arrived **once** — the spawn
screen's camera. As soon as the action stream started, the server began sending
it again and again (counter 0, 6, 12 ...) with the soldier's real position:
`-149.2 158.6 -47.4` with the constructionsite flag at `-151.8, -58.9`.

And that is what we set the camera to — so the 1.25 m hover disappeared too: the
position from the server has already settled, rather than being the spawn point
with its offset.

### What we still cannot do

Our player **does not spawn** on a live server, even though the conversation
goes through completely: there is no break, the ghost stream flows, the server
keeps us in `admin.listPlayers`. We tried 1, 2, 401, 402, 515, 516 as the group
number — none produced a soldier.

What follows from this: most likely our `PostRemoteEvent` does not reach the
event handler at all, in which case neither the team choice nor the spawn choice
takes effect. An indirect proof is that the server puts us in team 2 regardless
of whether we ask for 1 or 2.

The experiments that remain as flags: `--start-sim` (adds `NEStartSimulation`),
`--block-ready` (acknowledges every assembled block with a `NEDataBlockReady`
event). Neither changed the result, but neither caused a break either.

The next step is to check the delivery itself: send an event whose consequence
is visible from outside (a chat message, say) and look in the original client to
see whether it arrived.

## Ghost-stream records: what is already known for certain

`GhostManager::readData` (0x445820 in the Linux server):

```
2 bits    kind
16 bits   network id
kind 1 — a state update:
    1 bit     whether this is a full state (baseline) rather than a difference
    N bits    the content's length; N is a field of GhostManager itself (+0x4298),
              not a constant. On our server it equals 11
    then      content of exactly that many bits
kind 3 — the object disappears: disableObject + removeActiveDescriptor
kind 2 — the engine treats this as a stream error (puts 2 into its field +0x20)
```

The length in the record is what allows an unknown object to be skipped — that
is exactly what the engine does, and exactly why our parser can walk the whole
stream without understanding the content.

Then the engine takes `NetworkManager::getDescriptor(id)`, the object from the
descriptor, and calls `setNetUpdate` of its networked class.

### Why another soldier's position is not read yet

`SoldierNetworkable::setNetUpdate` (0x5dc640) is not a simple layout:

* the state lies in a ring of **0xa0-byte** structures
  (`getUpdateAndMarkUsed` / `getUpdate` with a `memcpy` between them), that is
  the client keeps several of the latest states and interpolates between them
  (`SoldierNetworkable::setPredictedState`);
* its own fields are not read as one block: 21 bits, 8, 3, 3, and beyond that
  `dice::anim::RagDoll::readCurrentState` runs separately;
* part of the fields is determined by the state mask (`getGhostStateMask`) and
  `BaseLineData` — that is, without a full state the difference cannot be read.

So another player's soldier placeholder still stands where the object was
**created**: we have the position from `CreateObjectEvent`, but not the
movement. The next step is precisely that function, and it is worth starting
from which of the fields the state mask gives.

## The template number: what it is **not**

The server sends a template number in `CreateObjectEvent`, not a name. To draw
real geometry instead of a placeholder, that number has to be translated into a
name.

What has been established:

* **it is not sent as a list.** Over the whole conversation the server sends
  only three data blocks: 0, 2 and 5 (`--connect` prints each). There is no
  "number -> name" table among them;
* **the engine takes the template from
  `ObjectTemplateManager::getTemplate(unsigned)`** (Linux server, 0x6a1110) —
  and that is an ordinary `std::map` by number. So the numbers are handed out
  during loading and must land identically on both sides;
* the client creates an object by calling the factory with that number, and on
  failure says "Failed to create requested object templ id" (`BF2.exe`,
  `CreateObjectEvent::executeClient`, line 0x9f in `CreateObjectEvent.cpp`).

The simplest assumption — "the number is the order of template creation" — has
been **checked and is wrong**: `--calibrate` matches numbers to names by an
object's position, and of 21 pairs **not one** matched (we have 10594
templates).

But the direction is right. It is visible that the numbers run consecutively in
the data's order: Dalian's control points got 5679, 5680, 5681, 5682 — exactly
the order in which they stand in `GamePlayObjects.con`. So what differs is not
the idea but **the set and the order** of what we load.

The measure for the next attempt is simple and checked with one command:

```bash
openbf2 --level dalian_plant --calibrate tests/data/bf2-world.bin
```

it has to show "matched 21, unmatched 0".

## Why another player's soldier does not move

Three things have been established, and one remains.

**A soldier's layout differs from a simple object's.** Its networked class is
its own — `SoldierNetworkable` (0x5dc640):

| | simple object | soldier |
|---|---|---|
| mask width | 19 (`readBits ..., 0x13`) | **21** (`readBits ..., 0x15`) |
| `getGhostStateMask` | 0x5849b (0x5d6990) | 0x1950ff (0x5dabe0) |
| position bit | 1 (`testb $0x2`) | **7** (`testb %dl,%dl; js` at 0x5dc941) |
| the reference | from `BaseLineData` | **`nullVec`**, that is zero (0x5dd367) |
| precision | 0.0005 | **0.01** (0xb6d934) |

The mask's width is not arbitrary: it equals the number of bits in that class's
`getGhostStateMask`.

**Which object is a soldier need not be guessed.** `CreatePlayerEvent` gives the
player's team, `EnterVehicleEvent` the object they occupied.

**And here is what is missing.** We read ghost records only in packets
**without** a controlled-object state — because we cannot skip it. After a
player spawns such a state travels in almost every packet: 389 of 393 in the
measured run. So we throw away nearly the whole stream, and other players'
soldiers stay where they were created.

So the next step is concrete: read
`GhostManager::readControlObjectState` (0x445c30) to the end — not for the
fields' sake but to know **where it ends**. After it come ordinary records,
which we already handle.

## Walking past the controlled-object state

Written out with `tools/linuxded/bitfields.py --blocks
GhostManager::readControlObjectState`, branch by branch:

```
12                 a number at the start
1 + 31             a counter (sign and magnitude; both branches 31)
32, 32, 32         the compression reference point -> setCompressionVector
16                 the network id of the controlled object
1                  flag A; if 1 -> 16 more bits (0x445f93)
1                  flag B (0x445db3, after getObject)
                   if 1 -> 1 bit (0x445f33); if that is 1 -> 16 (0x445f66)
1                  flag C (0x445e52)
3                  both branches read 3 bits (0x445e80 / 0x445fde)
```

Verified with data rather than by eye: on the capture
`tests/data/bf2-spawned.bin` (taken after spawning, with our own input) after
the walk exactly as many records are read as the header named — **199 packets of
200**. One packet takes a branch we have not worked out yet: the function has a
read of 10 bits in a loop (0x44633a). Such a packet simply yields no records.

The consequence is visible at once on a live server: state updates in the
stream went to **521 instead of 48**.

## Why another player is still absent

Now it is known for certain that this is **not** the parsing. The other
player's object (1602) **never once appears in the ghost records**, while our
own (1794) does:

```
player 1 -> object 1602: NOT in the ghost records
player 2 -> object 1794: IS in the ghost records
```

So the server does not send it to us. The next question is not the layout but
the **visibility scope**: under what conditions the engine puts an object into
the stream for a particular client. To be looked for in `GhostManager` (who is
added to the active descriptors and when) and in
`Player::getUpdateFrequencyType` / `Object::getUpdateFrequency`.

## The compressed vector's reference is the object's own previous position

In the soldier's layout the reference argument is `dice::hfe::nullVec`
(0x5dd367), and at first we took it literally. Measurement showed otherwise.

The experiment is simple and repeatable: two of our clients on one server, both
spawned, and the second prints what it read about the first.

```
with zero as the reference:      other soldier 1794 -> -0.3 0.0 13.4
with the stream's reference:     other soldier 1794 -> -50.3 185.0 -272.8
with the previous position:      other soldier 1794 -> -186.3 154.3 -35.5
```

The first is a pure difference in metres. The second is that difference added to
the wrong point (the reference then was the spawn screen's camera). The third
lands on the map and at the same height as the other soldiers (154.3).

So the compressed vector's base is **the last known position of that same
object**, not a single point for the whole stream. Until the object has been
seen, the position from `CreateObjectEvent` serves as the base.

The measure is passed: another player's position arrives from the ghost stream
and lands on the map.

## Correction: we can NOT read another soldier's position yet

The previous section ("the reference is the object's own previous position") was
done from **one** successful sample, and that turned out to be a premature
conclusion. A measurement with two clients, both standing still, showed
otherwise:

```
other soldier 1602 -> -138.0 -128.8 22.1        (the terrain there is 154)
other soldier 1794 -> -6.7e27 0.0 -0.0
```

The cause is visible in the function itself. In
`SoldierNetworkable::setNetUpdate` the position does **not** lie immediately
after the mask: other fields under other mask bits come before it, and at least
one of them is read first —

```
mask 21 bits
if mask & 0x40  -> 8 bits     (0x5dc753)
if mask & 0x20  -> 3 bits     (0x5dc7f3, 0x5dc83f)
...
the position                   (0x5dd35f, under a different bit)
```

`bitfields.py --blocks SoldierNetworkable::setNetUpdate` shows over twenty read
sites, strings among them. So this is not "adjust a bit" but reading the whole
function through — a separate pass under rule 3.

Until that is done, the client **does not show what it cannot read**: a
soldier's position is accepted only if it is finite, lies within the map's
bounds and is no more than a few metres from the ground. How many were rejected
is printed in the report, so the debt does not hide behind the filter.

The measure stays the same: another soldier's track has to have "above the
ground 0.0 m on average", and when he stands still, "travelled 0.0 m".

## The soldier state's layout — from the client

Read through in `BF2.exe`, `SoldierNetworkable::setNetUpdate` (0x62d4e0). The
client's decompilation gives the field order directly, with the branches — as
opposed to reading the disassembly by addresses, which we got wrong twice.

```
mask                       21 bits
if mask & 0x40             8 bits, then 1 bit
if mask & 0x20             3 bits, then 3 bits       (range 0..4)
if mask & 0x8000           a different branch (ragdoll) — not ours from here
if mask & 0x1              THE POSITION: a compressed vector, precision 0.001
if mask & 0x80             velocity (precision 0.001 / 0.01)
if mask & 0x2              12 bits -> yaw, expanded to +-360
if mask & 0x4              12 bits -> pitch, +-90
if mask & 0x8              12 bits -> +-180
if mask & 0x10             12 bits -> +-90
then                       a dozen more fields
```

Two mistakes this fixed:

* **the position is enabled by bit 0, not bit 7.** Bit 7 is velocity. Reading
  from it we were getting numbers like -6.7e27;
* **other fields come before the position.** Without skipping 8+1 bits (mask
  0x40) and 3+3 bits (0x20) the read is shifted.

The reference is the **stream's compression vector**, the same one the
controlled-object state sets: `FUN_0062bd60` reads the vector from the field
`stream+0x54`. It is the neighbouring fields that are passed `nullVec`, not the
position.

A check on a live server: player 1602 gives a stable track —

```
other soldier 1602 -> -177.9 154.2 -106.4
other soldier 1602 -> -177.6 154.2 -106.7
soldier 1602's track: 4 updates, travelled 0.4 m, above the ground 1.00 m on average
```

The numbers are on the map and the height is steady. Exactly 1.00 m above the
terrain is a constant difference, not a drift. The metre is
`coll-soldier-pivot-height` — see "The soldier's position is its pivot" below.

## A life on a live server, measured

Taken with `openbf2 --connect` against the original server on Strike at Karkand,
one unattended run: `--exec-at 700:openbf2.spawnAt 6`,
`--exec-at 1900:spawnManager.commitSuicide`, `--exec-at 2900:openbf2.spawnAt 6`.

| step | what arrives | note |
|---|---|---|
| before the first spawn | control state names object **258** | the spawn screen's camera |
| `NESelectSpawnGroup` 6 | `EnterVehicleEvent` → object **1795**, then `NEPlayerSpawned` (9) with value 1 | |
| first control state for 1795 | the compression reference is the creation position, ~1.2 m above the terrain | the spawn point's offset; the body falls onto the ground |
| client sends `NESuicide` (12) | control state names **258** again, then `NEPlayerDead` (10) | the camera comes back one packet **before** the death event |
| second `NESelectSpawnGroup` | `EnterVehicleEvent` → object **1795 again**, `NEPlayerSpawned` | **the soldier's object is reused across lives**, with a new creation position |

Two consequences, both built into the client:

* **a life ends on `NEPlayerDead`, not on a new object id.** The id does not
  change, so anything keyed on "a different soldier" misses every respawn. The
  predicted body was placed once per connection, behind `!bodyReady`, and on
  respawn the new soldier was simulated from wherever the old one died — the
  "hanging in the air" seen in play. It is now reset on `NEPlayerDead` and placed
  again at the new creation position; the run above shows it settling on the
  terrain in both lives.
* **the camera is not a soldier.** Because 258 returns one packet ahead of
  `NEPlayerDead`, the client briefly took it for its soldier. The controlled
  object seen before the first spawn is remembered and never adopted.

The capture of that run is `tests/data/bf2-karkand-lives.bin`.

## The controlled-object state, read whole

`GhostManager::readControlObjectState`, `BF2.exe` 0x5b9860 (the writer is
0x5b9230). The earlier sections walked it field by field from the Linux server
and never found the end; the client's function says where it is — the very first
field.

```
12 bits            the size of everything after this field, in bits
1 + 31             a counter (FUN_004f9c10(32): sign, then magnitude)
32, 32, 32         the compression reference -> setCompressionVector
16                 the network id of the controlled object
1                  flag A; if 1 -> 16 bits
1                  flag B; if 1 -> 1 bit; if that is 1 -> 16 bits (a vehicle's id)
                   -- only if the object exists on our side --
1                  a baseline flag
3                  a baseline index
                   every networkable of the object, in order, through its vtable
                   +0x30 with type 3 (FUN_005b81c0 / FUN_005b8550) — unframed
10                 a length, then a part read by NetworkManager's vtable +0x194
                   the prediction component
                   "Size differs bits read ... indicated size" when the count is off
```

So a reader that does not understand the contents skips `12 + size` bits and
lands exactly on the ghost records: `tests/test_bf2_events.cpp` walks **200 of
200** packets of `tests/data/bf2-spawned.bin` that way (it was 199 by the field
walk).

For a soldier the first networkable is `SoldierNetworkable`, whose slot +0x30
(vtable 0x8fcba8, slot 12) is `setNetUpdate` 0x62d4e0. Type 3 selects its
**controlled** layout. Both layouts, every field, are in
`src/net/include/obf2/net/soldier_state.h`:

| bit | Ghost | Controlled |
|---|---|---|
| mask | 21 bits | 21 bits |
| 0x40 | 8 bits, 1 bit | same |
| 0x20 | two values 0..4, 3 bits each | same |
| 0x8000 | the ragdoll's state, and the record ends (see "The ragdoll branch" below) | same |
| 0x1 | position, compressed from the stream's reference, 0.001 | same |
| 0x80 | velocity, from zero, 0.01 | velocity, from zero, 0.001 |
| 0x100, 0x200 | — | vectors from zero, 0.0001 — purpose not established |
| 0x40000 | — | vector from zero, 0.001 — purpose not established |
| 0x2, 0x4, 0x8, 0x10 | 12 bits each, expanded to ±360, ±90, ±180, ±90 | 32 bits each, the float itself |
| always | 0..3 (3 bits), 0..1 (2 bits), three single bits | same |
| 0x400, 0x800 | 10 bits, expanded to ±50 | 16 bits, expanded to ±50 |
| always | 1 bit | same |
| 0x4000 | 5 bits / 31 | 7 bits / 127, then 1 bit |
| 0x1000 | 0..(weapon count + 1), minus one: the weapon index | same |
| 0x2000 | 2 bits | same |
| 0x20000 | — | 7 bits, expanded to ±1 |
| 0x10000 | 0..255 (9 bits); if not zero, 12 bits / 4095 | same |
| 0x100000 | 16 bits; if not zero, 12 bits / 4095 | same |
| 0x80000 | 0..15 (5 bits) | same |

Two traps in reading it:

* **the ranged read takes one bit more than the range needs.**
  `FUN_004f9a10(min, max)` takes the smallest n with `2^n - 1 >= max - min + 1`:
  0..1 is two bits, 0..3 three, 0..255 nine. Read as `ceil(log2)` everything
  after the first ranged field is shifted;
* **0x1000's width is not in the stream.** It is the soldier template's
  inventory size, read in the data as `ObjectTemplate.inventorySize`
  (`objects/soldiers/*/*.tweak`, 10 for every soldier of the game):
  * `BF2.exe` 0x62dbcc: `*(object+0x14)` is the template, and the call is the
    interface at template+0x22c, vtable +0x10, with `this` moved onto it;
  * which method that is comes from the server, whose `SoldierTemplate` vtable
    for the same interface (0x74ffa8, offset-to-top −504) reads addRef, getRef,
    release, queryInterface, **`getInventorySize`** (0x558c90, the thunk to
    0x558ca0, `return this[+0x224]`) — slot 4, which is +0x10 on 32 bits;
  * the read is `FUN_004f9a10(0, size + 1)` minus one into +0x6c (0x62dbe7):
    with 10, 0..11 in four bits, −1 when nothing is out.

  **What the value is**: the server takes it in `SoldierNetworkable::setNetUpdate`
  (0x5dd58c): −1 skips the search, otherwise it walks the player control
  object's items (vtable +0xe8) and compares each one's `IItemObject` +0x60 —
  `getItemIndex` (slot 12 in both `GenericFireArm`'s and `Item`'s vtables,
  0x76e810, 0x743b48) — with it; then calls the soldier's +0x520 with the low
  byte. So it is the `itemIndex` of the weapon he has out, the same number the
  kit's weapons carry in their `.tweak`.

  Without the size the reader stops there (`SoldierState::complete` stays false);
  everything before it — position, velocity, angles — is read.

Measured on `tests/data/bf2-karkand-lives.bin` (`tests/test_soldier_state.cpp`):
**47 of 47** controlled states of our soldier, across both lives, put it on the
x and z its `CreateObjectEvent` named, to 5 cm, while the player stood still.

### The ragdoll branch (0x8000)

A dead soldier's record. `BF2.exe` 0x62d6da, after 0x40 and 0x20:

```
if mask & 0x8000:
    ragdoll = soldier[+0x44][+0x254]
    ragdoll ? RagDoll::readCurrentState(ragdoll, stream)   0x7ea290
            : RagDoll::skipCurrentState(stream)            0x7e5440
    jump to the tail (0x62dce4) — nothing else of the record is read
```

`skipCurrentState` reads 9 bits and skips that many (`BitStream` 0x6b6710
advances the read position). `readCurrentState` reads the same 9 bits and
throws them away, then walks the ragdoll's particles (0x58 bytes each, the vector
at +0x8..+0xc of the ragdoll) and, for each one marked at +0x54:

| particle | read | written to |
|---|---|---|
| index 0 | three raw 32-bit floats (0x53c0a0) | +0x30 |
| any other | the wide vector (0x6b6f50) from particle 0's +0x30, precision 0.01 (0x3c23d70a) | +0x30 |

and, while the ragdoll's +0x62 is set (cleared at the end, so the first read
only), copies +0x30 into +0x0 too. Before the walk it sets +0x5c to 0.3
(0x3e99999a), +0x61 and +0x1d to 1, and +0x38 to the value at `*0xa26178` —
purposes not established.

The server's writer, `RagDoll::writeCurrentState` (Linux 0x6bf4c0), says what the
9 bits are: it reserves them, writes the particles, then goes back and writes
the number of bits the particles took. The particles' layout (Linux
`Particle::Particle` 0x6ba720): +0x0 position, +0xc the previous one, +0x48 the
bone, +0x4c the mass, +0x50 the size, +0x54 the network flag. Every constructor
clears +0x54; `RagDoll::reset` (0x6bef00) sets it for bone 1, 6, 15 and 31 by the
bits 1, 2, 4, 8 of `ragdoll_net_boneEnable`, whose default is 15
(docs/functions/ragdoll.md). So the four on the wire are the hips (6), the top of
the left leg (1) and the shoulders (15, 31) — and the live server sends exactly
four.

Ours: `readSoldierState` reads the length, the first particle raw and wide
vectors until the length is used up, and calls the record complete when it ends
exactly there. Measured on the live server (2400 frames, three deaths): **119 of
119** ragdoll records end exactly at their length, and with them every soldier
record of the run; the four particles of a body lie within 0.56 m of each other
at one height. `tests/data/bf2-ragdoll.bin`, `test_bf2_world`.

## The soldier's position is its pivot

The height in that state is **not the feet**. In both lives:

| life | created at y | server's y at rest | terrain |
|---|---|---|---|
| 1 | 164.649 | 164.399 | — |
| 2 | 164.663 | 164.412 | — |
| live run | 164.6 | 164.40 | 163.40 |

The creation point is the spawn point's `setSpawnPositionOffset 0/1.25/0`; the
soldier falls 0.25 m and rests with its position **1.00 m** above the terrain.

The metre is `coll-soldier-pivot-height`. `BF2.exe` registers it at 0x860f00 with
the default 1.0 (the handle at 0xa086f0), and `FUN_006ed4c0`
(`Physics/SoldierResponse.cpp`, soldier against soldier) takes a soldier's
vertical extent as `[matrix.y - pivot, matrix.y + pose height - pivot]`, the pose
height being `coll-soldier-stand/crouch/prone-height`. The same handle is read by
0x6ee040, 0x6ee4d0, 0x6eeef0 and 0x6efc30.

With the pivot taken off, `openbf2 --connect` puts the server's feet on our
predicted body: `correction: server -253.53 163.40 -139.59, us -253.53 163.40
-139.59, ground 163.40 (dy 0.00)`, 28 samples, 0.04 m on average (the one 1.00 m
sample is the first tick, while the body was still falling from the creation
point).

The replay that makes the position usable is the next section.

## Playing our own soldier: actions, the server's answer, the replay

### What a packet of actions is

`PlayerActionManager` in `BF2.exe`: constructor 0x5bffb0 (vtable 0x8e9968), three
28-byte action slots at +0x18, +0x34, +0x50.

* **transmit** 0x5bfbe0: when the manager has actions (`+0x6c`, "numNewActions"),
  1 bit set, 4 bits of count, 9 bits of `+0x80`, then `FUN_004f9bc0(slot[0].tick,
  32)` — the counter is the **first** set's tick — and every set (0x5bfaf0);
  "PlayerActionManager failed to write stream size %d numNewActions %d" on
  failure;
* **processReceivedPacket** 0x5bfea0: reads the same, numbers set i as
  `counter + i` (+0x88, stride 28), then 0x5bf940 plays only the sets whose tick
  is newer than the last one played (`+0x78`) and pushes them into the player's
  action buffer (`FUN_005bc590`).

So a packet carries the last actions oldest first, and a lost packet costs
nothing. We used to send three **copies** of the current action with the counter
+1 per packet; the receiver took them for three consecutive ticks.

### The client's tick

`FUN_005c0260` (one per game tick): one `PlayerInput` off the local queue, into
`PlayerAction::set` (0x5bc890, see above), straight back through
`PlayerAction::get` (0x5bc6a0), and that quantized input is what the soldier is
played with. See "One action per tick" in the action-stream section.

### The server's tick for a remote player

`FUN_004cc400`: the player's action buffer (player vtable +0x94).

* not empty: the head action is played; `+0xec` = its tick; the buffer's
  repeat count `+0x30` is reset;
* **empty: the last action is played again**, `+0xec` = last tick + 1, up to 30
  times (`+0x30 < 0x1e`); after that a zeroed input.

A repeated action repeats its mouse movement too. Measured with `--look-at`:
a 90° turn on our screen became 101.95° on the server, once our ticks were
bursty against its own; the replay below shows that on our screen as a jump of
up to 6°. Whether the original client does anything to keep the buffer from
running dry is **not established**.

### The replay

The controlled-object state ends with the prediction component. For a controlled
soldier, the networkable state is followed by a 10-bit bit count and the
`Player::getStateSync` payload. This payload starts with four flags (hit,
giving resupply, giving ability, repairing), the 8-bit squad invite mask, and
two optional bytes for hit direction and camera shake. Each of the three
weapon slots starts with a presence bit. An active slot carries camera,
flags and fire rate (two bits each), rounds plus one (11 bits), and magazine
count plus one (10 bits). A heat-capable weapon adds a byte. Infantry uses
slot zero. The final 45 bits carry the spawn timer, man-down flag, signed
health byte, and three player flags.

The client uses drops in the controlled infantry's health for the local impact
cue. A lethal health snapshot, a local victim event, or `NEPlayerDead` can
trigger the death cue. The client plays it once until the soldier is revived
or respawns. Weapon selection travels with the following release action so a
retail server repeating the last action during a gap has a release to repeat.

The controlled soldier's `0x20000` field carries the shared ability meter used
by the medikit, ammo bag and wrench. The client uses the server's health and
ability values and applies the ammo snapshot to the named kit and weapon after
pending local weapon actions have been acknowledged. The retail server runs the
healing, resupply and repair effects.

At 0x5b9860 the engine also calls
`(*DAT_0099e348→+0xc)→+0x10(stream, control id, counter, …, 1/30)`, which is
`FUN_004d4b30`:

1. the networkables have already put the server's state on the soldier
   (0x62d4e0 type 3: position, velocity, angles);
2. `FUN_005bc530(counter)` drops every action older than the counter from the
   player's action list and keeps the one equal to it;
3. every action left is played again: `PlayerAction::get`, set on the player,
   the object simulated with the tick (vtable +0x3c), then 0x5b2f30, 0x5b30a0,
   0x5b3130.

Ours does the same (`RemoteWorld::reconcile` in `src/app/main.cpp`): the feet
(position − pivot), the velocity, the look, the sent list trimmed by the counter,
the rest played. Measured on the live server, running forward for 180 frames
through a turn: **the replay lands 0.02 m from the prediction on average**
(it was the full lag before); two lives, a suicide in between, the same.

### Where the angles go

The apply block of 0x62d4e0 writes the four angles into the soldier:

| bit | field | what `FUN_005a8630` does with it |
|---|---|---|
| 0x2 | +0x224 | the body's yaw |
| 0x4 | +0x240 | the aim's yaw offset from the body; the look is `+0x240 + +0x244` (the mouse's, `0x5a99a0` on the +0x15c sub-object), clamped by the handle at 0x9ec2a8 |
| 0x8 | +0x248 | purpose not established |
| 0x10 | +0x238 | the pitch; the look is `+0x238 + +0x23c` (the mouse's), clamped by 0x9ec2a8[1] |

Measured: during a turn the body (0x2) lags and the offset (0x4) carries the rest;
their sum follows the turn and settles when the offset returns to zero. A mouse
movement down of 60° gave 0x10 = +59.95, so the pitch's sign is the opposite of
ours. The spawn's yaw arrives in the first state — 100.52° on one run, where we
used to start at 0.

## Other players: the class decides the layout

A ghost record's layout is the object's networkable class. We decided "soldier"
by `EnterVehicleEvent` — whoever a player entered — and a player drives jeeps.
Recorded with the original client in the gas station's jeep on Karkand
(`tests/data/bf2-karkand-other-player.bin`):

| object | template | full record's mask | position |
|---|---|---|---|
| 1841, the jeep | 5184 | 0x5849b | bit 19, 0.0005 |
| 1731, his soldier | 3283 | 0x1950ff | bit 21, `SoldierNetworkable` ghost layout |

Both masks are the classes' `getGhostStateMask` (Linux server 0x5d6990,
0x5dabe0) — a full record carries the whole mask, so it names the class. A
soldier record with mask 0 is exactly 30 bits: 21 + the nine bits every soldier
state has.

Both positions are packed against the stream's compression vector (`FUN_0062bd60`
reads `stream+0x54`): raw floats while we had no soldier, differences from our
soldier's position after. The jeep lands on its creation spot in 18 updates of
18 either way; read with the soldier's layout, the same bits gave metres of
scatter one packet and 4.9e29 the next.

A second recording showed the other trap: the server had sent `EnterVehicleEvent`
only for an older object of that player, so his live soldier had **no team** on
our side, and was drawn as level property. The class does not depend on that
event.

What is still not read: a soldier record with the 0x1000 bit (the weapon index)
stops the reader there, as in our own state.

## Objects the server creates, measured

The same live server, `CreateObjectEvent` by `CreateObjectEvent`, each matched to
what the level places at that spot (`openbf2 --connect`, the `created:` lines).
The template **number** is stable per template across objects — every
`trestle01_dest` came as 3763, every yellow barrel as 3741 — and the objects fall
into two groups:

| group | examples (number → what stands there) | what to draw |
|---|---|---|
| the level's destructibles | 3741 barrel_yellow, 3763 trestle01_dest, 3762 trafficlight_dest, 3696 lrg_stonebridge, 3770 highway_bridge_low_segment | nothing — the level already draws them |
| what spawners issue | 5184 `…gasstation_Jeep`, 5217 `…gasstation_HeavyTank`, 5134 `…gasstation_APC`, 5007 `…market_HeavyJeep`, 5035 `…market_HeavyTank`, 3970/3972 UAV, 3989/3991 radar | the vehicle the spawner issues |

**The number belongs to the vehicle, not to the spawner.** The same kind of spawner
gives different numbers on different sides: the machine gun on the three MEC
points came as **5553** and the one at the US gas station as **5561**; artillery
5498 on MEC ground and 5575 on US; the AT emplacement 5503 against 5510. So an
object on a spawner's spot is the vehicle `ObjectTemplate.setObjectTemplate`
names for the side holding that spawner's control point. Resolved that way on
the same run, every one came out on the right side:

| MEC points | US gas station |
|---|---|
| `JEP_VODNIK`, `RUTNK_T90`, `MEC_BIPOD` (5553), `ARS_D30` (5498), `ATS_HJ8` (5503), `aircontroltower_mec`, `mobileradar_mech_dest` | `USJEP_HMMWV` (5184), `USTNK_M1A2` (5217), `USAPC_LAV25` (5134), `US_BIPOD` (5561), `USART_LW155` (5575), `ATS_TOW` (5510), `aircontroltower`, `mobileradar_us_dest` |

These pairs are also the first ground truth for the template-number table the
protocol debt asks for: fifteen numbers with names, from the server itself. The
limit of the position rule is the spawner's side: it is the control point's
owner at the round's start, and a point that changes hands would change the
answer until capture events are read.

In our code: `obf2::level::PlacementIndex` (with a test), used by the client's
draw loop — spawned objects get their vehicle's mesh, static ones are left to
the level, anything else keeps the grey placeholder.

## How long the server takes to answer an action: it keeps four

`GameServer::update(int, float)` calls `GameServer::clearPlayerActions()` (Linux
server 0x455780) every pass. For every client it takes the player
(`connection->vtable[0x30]`) and its action buffer (`player->vtable[0x130]`), and
**while the buffer holds more than four actions** it drops the oldest — copying
its payload into the buffer's own head first (the node's `+0x10` int into
buffer `+0x14`, the three qwords at `+0x10`, `+0x18`, `+0x20` into `+0x18`,
`+0x20`, `+0x28`, and the int at `+0x28` into `+0x30`), then unhooking and
deleting the node. After the loop it calls `player->vtable[0x1b8]()`.

Two things follow, and both were open questions:

* the answer to an action cannot come sooner than the buffer ahead of it is
  played, and the server lets that queue stand four deep — 133 ms at 1/30 —
  before it starts dropping. With a control-object state arriving about thirteen
  times a second on top of that, the 186 ms average we measure from the inside
  (and the six to eight unanswered actions) is what the design gives, not a fault
  of our own send path. The original on the same server has the same floor;
* the payload the loop saves is the buffer's "current" action, which is what the
  server plays when nothing is left — the debt row about the server repeating our
  last action. So what it repeats is **the newest action it threw away**, not the
  last one it played.

`ActionBuffer::add` (0x436120) numbers each action with the buffer's own counter
(`buffer+0x10`, post-incremented) as it appends it, so the counter that comes back
in the controlled-object state is the server's own index and not ours.

## How often the server sends: the connection type

`ConnectionTypeEvent` (game event 3): the event type, then the connection type in
3 bits (`ConnectionTypeEvent::serialize`, Linux server 0x422360). On the server
`GameServer::setConnectionType` (0x45f5c0) clamps the value to its
`maxConnectionType` (+0x11c — it calls itself with the maximum, it does not kick)
and copies two numbers of the type's row of `g_connectionTypes` (0xb308c0, six
rows of six u32, read with `tools/elf_symbol.py _ZN4dice3hfe17g_connectionTypesE
--binary …/linuxded-full/… --type u32 --count 36 --columns 6`) into the client's
connection, +0x20 and +0x24:

```
type  +0   +4   +8    +0xc  +0x10 +0x14
0     10    4   160   320   200   200
1     10    4   160   320   200   200
2     30   10   160   350   200   200
3     30   20   320   400   200   200
4     30   20   320   512   200   200
5     30   20   320   640   200   200
```

We never sent it. The player's profile (`Documents/Battlefield 2/Profiles/<default
user>/General.con`) says `GeneralSettings.setConnectionType 5`; sending that after
`ClientInfo`, on the live server, over the same 1500 frames:

| | ghost packets | step between them |
|---|---|---|
| without the event | 58 | 7–8 ticks (~250 ms) |
| with type 5 | 311 | 1–2 ticks |

That the +4 column is an update rate is read from this measurement, not from the
code that uses it. Without a profile the event is not sent.

## Drawing between updates

`SoldierNetworkable::predict` (0x62d130) and `SimpleObjectNetworkable::predict`
(0x62f7d0), in `src/net/include/obf2/net/ghost_track.h` with every address:
a ring of four updates stamped with the server's time (the ghost header's tick,
0x5b9ee0), drawn at `now − GSInterpolationTime` (100 ms) — interpolated between
the two updates around it when they are 0–500 ms apart, extrapolated along the
velocity for at most `GSExtrapolationTime` (1200 ms) past the newest, the newest
otherwise. Defaults registered at 0x4077cd, read into the game object's
+0x50/+0x54 by 0x6a5f60.

### `SoldierNetworkable::predict`, whole

`BF2.exe` 0x62d130, and the same with names in the Linux server at **0x5dc070**,
which is the copy read here. One update slot (`SoldierNetworkable::UPDATE`, 0xa0
bytes, four of them in a ring):

| offset | what |
|---|---|
| +0x00 | the time, in milliseconds of the server's clock |
| +0x08, +0x0c, +0x10 | the position |
| +0x14, +0x18, +0x1c | the velocity, metres a second |
| +0x44 | the yaw |
| +0x50 | the pitch |

```
predict(now):
  if this[+0x30]: return                                  0x5dc099
  head = this[+0x3c]; this[+0x4c] = head
  newest   = getUpdate(head)          null -> return      0x5dc0e3
  previous = getUpdate((head + 3) & 3) null -> return     0x5dc0f0
  gap = newest[+0] - previous[+0]                         0x5dc118
  yawRate = gap > 0 ? (newest[+0x44] - previous[+0x44]) / (gap / 1000) : 0
  now -= networkManager[+0x118]           GSInterpolationTime          0x5dc177

  if now > newest[+0]:                    past the newest — extrapolate
      ahead = now - newest[+0]
      if networkManager[+0x11c] < ahead: -> the newest as it is    0x5dc211
      if gap == 0: gap = that limit                                0x5dc228
      if soldier[+0x50] or soldier[+0x3f0]: -> the newest as it is 0x5dc233
      f = ahead / gap;  seconds = gap / 1000                       0x5dc25c
      position = newest.position + newest.velocity * seconds * f   0x5dc278
      the matrix is the identity with that translation             0x5dc2ac
  else:                                   inside the ring — interpolate
      walk the ring forward from the head for the first update not older than now
      gap = later[+0] - earlier[+0]
      if gap <= 0 or gap >= 500: -> the newest as it is            0x5dc3c6, 0x5dc3cf
      f = gap > 1 ? (now - earlier[+0]) / gap : 1                  0x5dc3f0
      setRotationZXY(mat, lerp(yaw, f), lerp(pitch, f), ...)       0x5dc467
      mat translation = lerp(position, f)                          0x5dc4a4
  predict_setSoldierTransformation(object, mat)                    0x5db080
  setPredictedState(soldier, earlier, later, f)                    0x5dbce0
```

`seconds * f` is `ahead / 1000`, so the gap cancels: **the extrapolation is a
plain line along the velocity for as many milliseconds as we are ahead**, the
vertical included. That is what `obf2::net::bf2::GhostTrack::poseAt` already
does, and the earlier note here — that the engine works in fractions of the gap
and we run a free line — was a misreading of the client's decompilation, where
the fastcall arguments are lost. The two agree.

What does differ, and is written down rather than acted on: in the
**extrapolation** branch the matrix the engine hands the object carries an
identity rotation (0x5dc2ac writes only the diagonal and the translation), while
the interpolation branch builds it from the two updates' yaw and pitch. Whether
the facing comes back through `setPredictedState` is not established — the
client's copy of that function has not been read. Ours keeps the newest yaw while
extrapolating.

**The soldier is not drawn from that matrix directly — his physics is.** At the top
of `predict` the soldier's physics node (`object+0x88`) is asked
`getIsMobile()` (`SoldierPhysicsNode` vtable 0x268, 0x5dc15c), and a mobile one is
handed the newest update before anything else (0x5dc314):

```
physics->setPositionalSpeed(newest.velocity)        vtable 0xd0 (PointPhysicsNode)
physics->setRotationalSpeed((0, yawRate, 0))        vtable 0xd8 (SoldierPhysicsNode)
```

and the matrix built afterwards goes in through `predict_setSoldierTransformation`
as `SoldierPhysicsNode::setPrevTransformation` (vtable 0xa8, Linux 0x6f2310),
which only stores it at `+0xcc..+0x10c` and clears the flag at `+0x10c`. So each
predict puts a remote soldier **where the network says, moving as the network
says**, and the soldier's own physics tick carries him from there — gravity and
the floor included. The animation reads that node's speed too
(`getAbsolutePositionalSpeed`, vtable 0x298, in `updateAnimationSystems`).

That was the difference behind a teammate who drops and pops back: we drew the
predicted line itself, so a downward velocity ran him into the ground until the
next update; the original's physics stops him on it.

`SoldierPhysicsNode::updatePositionalPhysics` (Linux 0x6f1de0), whole:

```
if !this[+0x14]: return                                        not active
F = this[+0x38], A = this[+0xac]   each zeroed when past a limit (0xb94234, 0xb94238)
this->vtable[0xe0](&this[+0x44]); this->vtable[0xe0](&((A + F) * step))    the forces in
old = this[+0x2c]                                               the positional speed
w = min(this[+0x68], 1)                                         the share under water
damp = (1 - w) * g_globalPositionalDamping + w * g_globalPositionalDampingUnderWater
this[+0x2c] = damp * this[+0x2c]
position (vtable 0x90) += (old + this[+0x2c]) * 0.5 * step      set through vtable 0x98
F, A, +0x44 = 0
```

There is no collision in it — the soldier's ground and wall passes run apart —
and `setPositionalSpeed` (0x6ddd80) writes that same +0x2c, capped at `g_maxSpeed`
(1500, 0x6dd7f9) with components under a small epsilon zeroed. The animation reads
a different field, +0x84 (`getAbsolutePositionalSpeed`, 0x6dd440), and that field
is not a velocity anyone sets. `PointPhysicsNode::postFrameUpdate` (0x6ddca0),
whole:

```
position = vtable[0x90]()                       the node's absolute position
+0x84 = (position - +0x78) * 30.0               30.0 at 0xb2efc4 — one tick
        each component under 1e-6 (0xb84754) set to zero
+0x78 = position
```

So the speed the animation is handed is how far the node actually moved over the
last update, per second.

Ours: `obf2::server::carryRemoteSoldier` puts the soldier where and moving as the
prediction says, once per game tick, and runs the node step and the ground and wall
passes our own soldier already takes (`moveSoldier` with `directVelocity`); the
frame blends the last two ticks' results by how far into the tick it is. Measured
over 2400 frames on the live server, frames with a soldier's feet more than 5 cm
under the terrain: about 8500 as predicted, about 130 as drawn. Measured on one soldier
standing on a roof, 800 frames: every frame extrapolated, the drawn height saws
from 159.23 down to 159.13 at −0.48 m/s and snaps back on each update.

`predict_setSoldierTransformation` (0x5db080) calls the object's `vtable[0x118]`
(or `[0x1d8]` when `+0x50` is set), then hands the matrix to the object's physics
at `+0x88` through its `vtable[0xa8]`.

### Who calls `predict`, and with what time

`FUN_004d5460` walks every networkable of the world (skipping two objects it asks
the player manager for — the controlled one and the one being entered) and calls
slot +0x14 of each, `predict`, with **one** number: `FUN_004c4400() * 1000`.

That number is the game clock, and it is two globals:

| address | what |
|---|---|
| `DAT_009a7428` | the game tick, an int |
| `_DAT_009a7420` | the same as seconds: `tick * _DAT_00970398` (the tick time, 1/30) |
| `FUN_004c4400` | reads the seconds — the getter every caller uses |
| `FUN_004c4440(tick)` | sets the tick outright, and the seconds with it |
| `FUN_004c4470(n)` | adds `n` ticks |

Who moves it:

* `FUN_004d4b30` — the answer to a controlled-object state: `FUN_004c4440` at
  0x4d4bc9 sets the clock to **the packet's server tick**, and `FUN_004c4470` at
  0x4d4c15 adds one tick for every action replayed on top of it;
* `FUN_004e0530` and `FUN_004e1f00` — a tick of the client's own loop, one each.

So the client's clock is the newest packet's server tick plus the actions the
server has not played yet, and the ghosts of other players are drawn at that
minus `GSInterpolationTime`. A client whose actions are answered after 6 ticks
therefore draws everyone 100 ms **past** the newest update — extrapolated, by
design. Ours does the same (`world.setGameTick(header->time + sent.size())`), so
this is no longer a stand-in.

### Who gets records: relevance, and what a client without a soldier gets

The rate is not the question — the server keeps its pace whatever the client
does. What changes is **which objects** get records in the packets it is already
sending.

`ServerConnection::updateGhostManager(float)` (Linux server 0x43ca90) runs this
every pass:

1. `this->vtable[0x30]()` — the connection's player;
2. `GhostManager::resetGhostStates(false)` (0x442c80);
3. `this->vtable[0x40]()` — true for a connection that takes everything, and then
   `getAllObjects()` (0x43bd30) and nothing else;
4. **the player is null → return** (0x43cc60, a bare `retq`);
5. `player->vtable[0x300]()` — the player's controlled object.
   **It is null → the same return**;
6. `object->vtable[0x20](0.0f)` — its transform, copied out as the Mat4 the pass
   scores against;
7. `player->vtable[0x188]()` — true takes the squad branch (0x43ccdd): the squad
   leader from `squadManager` (+0xe8, with the player's squad from
   `vtable[0x1d0]`), queried for `IID_ICameraObject`, and **his** transform is
   used instead;
8. `getRelevantObjects(mat, radius)` (0x43c790), which scores every descriptor
   through `calculateObjectPriority` (0x43c220).

So a player who has not spawned has no controlled object, and step 5 returns
before anything is scored at all. Nothing is marked relevant that pass; what the
client still receives is the residue of the ghost manager's own active set,
handed out in rotation.

`ServerConnection::calculateObjectPriority` (0x43c220), as far as it is read:

* counts itself in `connection+0x1e8`;
* a null descriptor, or an object whose owner is this player, scores **0**
  (0x43c31d);
* the object's position comes from `getRootParent` (0x69a1e0) and its
  `vtable[0xd8]`; the player's from the matrix's translation (`mat+0x30`);
* **beyond a radius the score is 0**: the squared distance is tested against the
  call's second-to-last float (0x43c318);
* inside it, the distance is compared with `FLT_EPSILON` (0xb2bfb0), and the
  direction to the object is dotted with the matrix's forward axis (`mat+0x20`) —
  so where the player is looking counts. The constants around that dot are 0.001,
  1000.0, 10.0 and 1.0 (0xb2f3c4, 0xb2f3c8, 0xb2f3cc, 0xb2f3bc); **how they
  combine into the final score is not established**, only that distance and the
  view direction are both in it.

Measured on the live server (900 frames), the same soldier and the same server:

| | the server's pace | the pace's worst gap | updates on one soldier | newest sample at draw | largest step between frames |
|---|---|---|---|---|---|
| not spawned | 9.8 packets a second, 1.9 ticks apart | 53 ticks | ~1 a second, in bursts of 28 | 1.4–3.9 s old | 10–22 m |
| spawned (`--group 4`) | 14.2 a second, 1.5 ticks apart | 5 ticks | ~20 a second | 167–233 ms old | 0.33–0.40 m |

1.5 ticks between packets is the twenty a second the connection type asks for, and
the client gets it either way. It is the records inside them that the relevance
pass decides, and 0.33 m is a sprinting soldier's 7 m/s over one frame — the
measure the debt row asks for. The extrapolation stays (the clock above says it
should) and it stops jumping, because the updates arrive.

A simple object's own rotation (a quaternion in its update slot, slerped by
0x6d9290 in its `predict`) is not read from its record: moving vehicles keep
their spawner's rotation.

## A vehicle's update, read whole: `SimpleObjectNetworkable::setNetUpdate`

`BF2.exe` 0x6306b0 (the path `…\Networkables\SimpleObjectNetworkable.cpp` in its
error call, line 0x20b). It writes into the object's ring slot (0xbc bytes at
`+0x58`, slot `+0x38`; copied from the previous slot first, 0x2f ints), stamps
the slot's time (+0), and reads, for a ghost record (`param_5` — a baseline
buffer — is 0 there; with a buffer the vectors are read against it instead, and
the buffer's cursor `+0x400` advances by 0x24):

| order | condition | read | slot field | applied as |
|---|---|---|---|---|
| mask | always | 19 bits | | |
| 1 | 0x2 | compressed vector from the stream's vector (`param_2+0x54`), 0.0005 (0x3a03126f) | +0xc position | `FUN_0062ed00` (the object's position) |
| 2 | 0x4, **physical** | compressed vector from zero (0x9f6768), 0.001 | +0x38 | physics +100 (linear velocity) |
| 3 | 0x8, **physical** | type 3: compressed vector 0.001; otherwise the **wide** vector (0x6b6f50) from zero, 0.01 | +0x5c | physics +0x68 (angular velocity) |
| 4 | 0x1 | quaternion, `FUN_006b7270(14)` | +0x18 rotation | |
| 5 | 0x4000, **physical** | compressed vector 0.001, then another | +0x80, +0x8c | physics +0x184, +0x18c |
| 6 | 0x20, **physical** | compressed vector 0.0001 (0x38d1b717) | +0x44 | physics +0x74 |
| 7 | 0x40, **physical** | compressed vector 0.0001 | +0x68 | physics +0x78 |
| 8 | 0x100, **physical** | compressed vector 0.0001 | +0x50 | physics +0x7c |
| 9 | 0x200, **physical** | compressed vector 0.0001 | +0x74 | physics +0x80 |
| 10 | 0x80, **physical** | 1 bit | +0x9c | asleep: physics +300 / +0x120(-1) |
| 11 | 0x8000, **physical** | 1 bit | +0xb0 | `FUN_005fe210` when the template class is 0x9c47 |
| 12 | 0x10, the object has the interface at `+0x3c` | `FUN_004f9a10(min, max)` with the range from that interface (+0x88, +0x84) | +0x98 | +0x38 of that interface (a health-like value; purpose not established) |
| 13 | 0x400 | 2 bits | +0x9d | object +0x14c |
| 14 | an object up the chain answers 0xc4c5 (a player control object), template class ≠ 0xc5a8 | 0x800, 0x1000, 0x20000: `ranged(0, 8) − 1` each; 0x10000: `ranged(0, 15)`; 0x40000: 1 bit | +0xa0, +0xa4, +0xa8, +0xb4, +0xb8 | control object +0x78(slot N) per index, +0x150, +300 |
| 15 | the same, template class = 0xc5a8 | 0x2000: `ranged(0, 7)` | +0xac | object +0x158 → +0x10 |

**physical** is `(*(object+0x44))->vtable+0x130()`, asked of the object on the
client; the stream does not say it. Fields 12–15 depend on the object too.

The readers:

* **the quaternion** `FUN_006b7270(n)`: four values, each `n` bits over
  `2^n − 1` (`FUN_004f9c70`) mapped to `2u − 1` — `n = 32` reads raw floats
  instead; read in the order w, x, y, z, stored as (x, y, z, w) and normalised by
  0x62ebc0 (a length under 1.19e-7 becomes the identity);
* **the wide vector** `FUN_006b6f50(base, precision)`: a 3-bit level; 0 — three
  raw floats; 7 — the base itself; 1..6 — sign and magnitude of 24, 20, 16, 12,
  10, 8 bits per component (the table at 0x9791c4 starts with 28 at level 0), times
  the precision, plus the base.

Checked on data (the live Karkand server, one run, 568 rotations): read as
physical, every vehicle's quaternion (jeep, tank, LAV) is 1 long; the radars,
the guns and the bipods are 1 long only read as **not** physical — their full
record carries 0x8 in the mask and no angular velocity. So whether 0x4 and 0x8 are
there is the object's, as the client asks it; ours tells it by that length
(`readSimpleObjectState`), and then all 568 were 1 long. The convention: the
quaternion is a row-vector one — read straight, its yaw is the spawner's with the
sign turned on all 20 objects compared; conjugated, it is the spawner's to the
degree. Ours draws a vehicle and places its collision by it.

### What follows the head: the rest of the record is more networkables

A vehicle's record is longer than its simple-object update. Measured on the live
Karkand server (full records, mask 0x5849b, bits after the head — `readBits` is
the head, the rest is the tail):

| object | head | tail |
|---|---|---|
| radars, towers (`mobileradar_*_dest`, `aircontroltower*`) | 137–173 | 19 |
| a jeep (1824) | 140 | 119 |
| a tank (1830, T90) | 200 | 130 |
| an M1A2 (1847), a Hum-Vee (1841) | 176 | 130, 107 |
| a LAV (1832) | 140 | 213 |
| guns, bipods, other props | 137–173 | 70–81 |

A delta record (a mask with fewer bits) carries a tail of 29–90 bits on the jeep
and tank. The tail is the object's other networkables, each with **its own mask**
before its fields: `FUN_005b81c0` (0x5b81c0) calls `+0x30` (`setNetUpdate`) of
every networkable of the descriptor in order, and the descriptor is built from the
template tree by `FUN_006aaa10` (0x6aaa10, the `NetworkManager.cpp` error 0x34a:
"Object … has too many statemasks (n) … and will crash the network" — more than 12
unique networkable objects per descriptor). The classes in the client:
`SimpleObject`, `PlayerControlObject`, `RotationalBundle` (a turret, a barrel, a
spring), `Engine`, `Spring`, `DestroyableObject`, `DestroyableWindowsBundle`,
`TargetObject`, `TriggerableTarget`, `Item`, `GenericProjectile`, `ControlPoint`,
`Soldier`, the cameras (`Networkables\*.cpp`). Their layouts are in the Linux
server (`bitfields.py --blocks <Class>::setNetUpdate`, 40 blocks for
`RotationalBundleNetworkable` alone: a 16-bit field at 0x5d5e70, a string at
0x5d5d88). **Two of the classes, read whole in the client** (`BF2.exe`, ev_09ba8b51…,
ev_3688829f…):

`RotationalBundleNetworkable::setNetUpdate` (0x6322e0), a turret, a barrel, a hud
spring — a record's slot is 0x30 bytes at +0x58 of the networkable:

| order | condition | read | slot field |
|---|---|---|---|
| mask | always | **7 bits** | |
| 1 | 0x1 | `FUN_004fda60(n)` × 180 | +0x14, rotation about X, degrees |
| 2 | 0x2 | the same | +0x18, about Y |
| 3 | 0x4 | the same | +0x1c, about Z |
| 4 | 0x8 | the same × `|template +0x250| × 16` | +0x08, a rate (the template's limit) |
| 5 | 0x10 | the same × `|+0x254| × 16` | +0x0c |
| 6 | 0x20 | the same × `|+0x258| × 16` | +0x10 |
| 7 | 0x40 | 16 bits over 65535 mapped to −1..1 (under 3.05e-5 is 0) × 41 | +0x20 |

`n` is 12 bits, 16 when the update is a baseline (`param_5 == 3`);
`FUN_004fda60(n)` is `2 × (u / (2^n − 1)) − 1` with anything within
`2 / (2^n − 1)` of zero taken as zero (0x4fda60; `n = 0x20` reads a raw float).
Values under 0.001 are then zeroed. The object takes the three angles (its
+0x158..), the three rates (+0x164..) and the 0x40 value (+0x180), through
`FUN_0066cff0`. The Linux mask is 0x3f (6 bits): the client's 0x40 is the one
field the server's full mask does not carry.

`PlayerControlObjectNetworkable::setNetUpdate` (0x635b40): it finds the control
object up the chain (the interface 0xc4c5). With no seat list on that object it
reads **11 bits**, a network id, and hands the update on to that child's own
networkable (when the object's +0x140 allows); with seats, a **4-bit** mask:
0x1, 0x2, 0x4 each a 4-bit ranged value (`ranged(0, 8) − 1`) choosing an item for
seat 0, 1, 2 (`+0x6c(i)` list, `+0x78` to set it), and 0x8 one bit (`+0x12c`).

**How the descriptor is made** (`FUN_006aaa10`, 0x6aaa10, with 0x6a8600 and
0x6a8970): the tree is walked for every object that answers 0xc4c5 — each is a
**group** — and for a group the walk goes down its children **except other
control objects** (those are groups of their own), each object that has a
networkable adding its class, in tree order (first child +0xec, siblings +0x2c).
So a vehicle is a group per seat plus the root's, and the record is their
networkables one after another, each reading its own mask (as above).
**Not read:** which classes a given template class adds (the interface 0xc378's
`+0xd4`, `+0x10`), so the tail cannot yet be cut into networkables for a
particular vehicle; the wheel springs and the engine (`EngineNetworkable` mask
0x327, `SpringNetworkable`) are unread. The tail passes by the record's length.

### Shared networkables (22 November 2026)

`BF2.exe` 0x6aaa10 (NetworkManager.cpp, "PCO of template … is not
networkable") builds a control object's descriptor. Walk 0x6a8970 pushes
`{template vtbl+0x10 (class id), object}` for every object whose vtbl+0xd4
answers, depth first (children `+0xec`, siblings `+0x2c`, skipping child
control objects, interface 0xc4c5); 0x6a8700 is a plain `push_back`. Then the
entries are **grouped**: for each entry (unless it answers interface 0x94c1
with `+0x28` set, or its networkable info's vtbl+0x3c is true and it is not
the root and has `+0x28`), when its info's vtbl+0x34 is false it is compared
with the first entry of each group so far by FUN_006a5e20, joins the first
group that matches, else opens a new group. Only a group's first object is
sent; the others take its state.

FUN_006a5e20(a, b) matches when:

| test | where |
|---|---|
| same template (`object +0x14`) | 0x6a5e2a |
| or: same class id, or one 0x947d and the other 0x9472 (the ids at 0x91c200 / 0x91c1dc), and a's template answers IsA 0x947d (vtbl+0x4c), and all of: | 0x6a5e44 |
| byte `template +0x298` equal | 0x6a5e8e; property **not mapped** |
| `+0x28c` equal (0x4be0d0) | inputToYaw (Linux getInputToYaw, 0x254) |
| `+0x290` equal (0x63cb20) | inputToPitch (Linux 0x258) |
| `+0x294` equal (0x63cb30) | inputToRoll (Linux 0x25c) |
| Vec3 `+0x238`, `+0x22c`, `+0x250`, `+0x268` equal (0x53c200) | +0x250 is the rate limit read for mask 0x8 (maxSpeed); +0x268 is acceleration (Linux setAcceleration, +0x230). +0x22c / +0x238 are taken as min/maxRotation, **not mapped** to their setters |

**Checked against the game data** (`Objects_server.zip`, the `.tweak` of each):
every measured missing bundle has the same inputTo*, min/maxRotation,
maxSpeed and acceleration as an earlier sibling, and the first bundle does
not: M1A2 `Barrel_Base` = `Hud_Spring` (PIMouseLookY, 0/−25/0..0/5/0, 0/30/0,
0/400/0), T90 `hud_Spring` = `Barrel_Base` (0/−20/0..), FAAV `nav_LF` =
`nav_RF` (PIYaw, −30..30, 1/0/0, 100/0/0); the turrets (PIMouseLookX) differ.
`game::vehicleDescriptorMembers` keeps such a bundle as `sharing` on its
group's member; the view turns it by that member's angles. The +0x298 byte
and the 0x94c1 / vtbl+0x34 / vtbl+0x3c conditions are not modelled
(docs/debt.md).

**M1A2 driver, measured** (`work/wheels/m1a2-6`, bits after Hud_Spring): the
third member is `USTNK_M1A2_Engine` — mask 0x7FF, a **2-bit** gear (the
template sets no gear count; `EngineTemplate::EngineTemplate`, Linux
0x632538, stores 1 at +0x448), three 16-bit 0x7FFF and three 12-bit 0x7FF
(both zero), the two 0x200 flags: 99 bits. Driver barrel pitch with the
mouse after the change: `work/wheels/pitch-2/fp-down.png`, `fp-up.png`.

**On screen, 23 November** (`OBF2_TRACE_WHEELS=1`, two Mac clients on
`bf2-qa2`, `work/wheels/observe-12`): the observer draws the driven FAAV's two
front wheels (x +0.73 and −0.73) from the same bundle, 1, at the same angle
throughout: 0 → +29.9 with steering right, −30.0 with steering left, then
reversing right and left. Two other parked vehicles (objects 1837 and 1840, front wheels at
x ±0.95; type not checked) also map both front wheels to one bundle. When the driver lets go of the steering, the angle
drops from ±30 to 0 in one line, while it climbs to ±30 over several (a
rate). The drop is in the data, not ours: `JEEP_FAAV_nav_RF` sets
`snapToZeroOnNoInput 1` (and `setAutomaticReset 1`).
`RotationalBundleTemplate::makeScript` (Linux 0x588720) writes that flag from
template byte +0x261 (+0x260 is `setAutomaticReset`, +0x262
`setUseDeAcceleration`). `RotationalBundle::calculateAndClipAngle` (0x585a40)
then sets the axis angle (+0x240) to 0 when the axis input (+0x258) is under
0.05 toward the angle's side. The server runs this and sends the 0; the observer
draws the networked angle. The one thing left open is whether `BF2.exe`
smooths a remote bundle's networked angle between records (debt row
"vehicles", interpolation).

On the default `rot-use-old` path (1, Linux 0x5854b0) `setAutomaticReset`
does not reset: it makes the input a position. The target is input ×
maxRotation (+0x200) instead of input × maxSpeed (+0x218), and the angle
itself moves toward it at |acceleration| (+0x230) per second, |deceleration|
(+0x23c) going down with `setUseDeAcceleration`, without velocity or continuous
rotation. The clip then takes the maximum when above it, else the minimum
when below; with both zero only an angle above 180 wraps by −360.
`rememberExcessInput` (+0x266, 17 aircraft control surfaces such as
`AIR_F35B_ElevatorR`, all with `setAutomaticReset`): the axis input is added
to a store at bundle +0x264, held to ±40; this tick's input is the store held
to ±1 and the rest stays, so a large or released input keeps driving the
surface over later ticks. An input against the stored sign empties the store
and is used raw; with the flag off the store is emptied every tick.
`stepRotationalBundle` (`rotational_bundle.cpp`) does all three flags.

**Wing** (23 November): `WingTemplate` has class id 0x9483
(`CID_WingTemplate`, Linux .rodata 0xc7d06c; RotationalBundle 0x947d at
0xc7d07c, Camera 0x9472). A Wing has no networkable of its own. Its vtable
takes `RotationalBundle::initNetworkableComp`, `handlePlayerInput` and
`preHandlePlayerInput`, so it is sent as a rotational bundle and stepped by the
same `calculateAndClipAngle`. In the grouping (FUN_006a5e20 above) two Wings
compare their rotation settings (same class id; a Wing IsA RotationalBundle),
but a Wing and a RotationalBundle never do. `object_info --descriptor air_f35b`:
FlapL, FlapR, engine (RotationalBundle), ElevatorR (+ElevatorL), RudderR
(+RudderL), JetEngine, then a GenericFireArm stops the cut; 46 bits with every
mask clear. **Not measured on the wire**: no aircraft record has been traced. The vehicle we
drive steps each steered joint's bundle on our key input at the 1/30 tick
(`world_view.cpp`), in place of an eased lerp that had no source. Measured on
the driver (`observe-13`, "(ours)" trace lines): both FAAV front wheels move
3.3 per tick to ±30 and drop to 0 on release, the server's numbers above.


### Engine and Spring networkables (22 November 2026)

Read from the Linux 1.5 server (named symbols); the client cuts them in
`readDescriptorMembers` (`src/net/src/bf2_events.cpp`), the member list comes
from `game::vehicleDescriptorMembers`.

`EngineNetworkable::setNetUpdate` (Linux 0x5c9bd0, REA dossier
`linux-EngineNetworkable-setNetUpdate.json`): an **11-bit** mask, then

| mask | bits | value |
|---|---|---|
| 0x1 | — | nothing read |
| 0x2 | ranged: smallest n with 2^n − 1 ≥ gears + 1 (template +0x448, the gear count `getGearRatio` 0x630ee0 bounds) | gear |
| 0x4, 0x8, 0x10 | 16 each | 2u/65535 − 1 (under 3.05e-5 is 0) × max(\|t+0x1fc\|, \|t+0x208\|) or (\|t+0x1f4\|, \|t+0x200\|) × 1.25 |
| 0x20, 0x40, 0x80 | 12 each | 2u/4095 − 1 (under 4.88e-4 is 0) × 1.25 |
| 0x100 | 16 | only when `getEngineType()` (vtbl+0x358) & 0x20 |
| 0x200 | 1 + 1 | two flags |
| 0x400 | 1, 16, 8, 1, 2 | only when `getEngineType()` bit 7 |

Where each lands on the EngineBase, and how ours keeps it:
`engine-sound.md`, "Where a ghost's rpm comes from" (0x20 is the rpm
`EngineSound` reads). `readEngineNetworkable` decodes every field.

Engine types (`operator<<(EngineType)`, Linux 0x630fa0; the template's
`setEngineType`): Plane 0x1, Car 0x2, Tank 0x6, Ship 0x9, Rocket 0x11, Torpedo
0x19, Helicopter 0x21, NewCar 0x42, NewTank 0x46, NewCar2 0xc2. The writer
(`getNetUpdate` 0x5cab90) tests the same type before 0x100 and 0x400. The FAAV
(NewCar2) sends mask 0x327 with no 0x100 field, as the type says.

`SpringNetworkable::setNetUpdate` (Linux 0x5e0080): **1 bit**; when set, two
`readHighCompressedVector` at precision 0.002 (0xb6db18), then, when the
networkable's +0x74 is set, one bit and on 1 a 16-bit value (2u/65535 − 1)
stored at the spring's +0x26c. +0x74 is set by `reset` (0x5dfa20) when the
spring's engine (`Spring::getEngine`, vtbl+0x300 → 0x63b740) has type bit 7 and
the object at +0x90 answers vtbl+0x100 & 8; that second slot is **not named**.

23 November (REA dossiers `linux-SpringNetworkable-reset.json`,
`linux-SpringNetworkable-updateStateMask.json`,
`linux-SpringTemplate-setPhysicsNodeComponent.json`):

* The spring object's **+0x88** is its physics node, a `PhysicsSpring`
  (`SpringTemplate::setPhysicsNodeComponent` 0x63bd80 creates it, 0x278 bytes,
  and attaches it as component 0xc422). `updateStateMask` (0x5dfe80) records
  the node's +0x25c/+0x260/+0x264 vector each tick, and the extra field's
  value is the node's **+0x26c**.
* The same test (+0x74, then +0x90's vtbl+0x100 & 8) is repeated every tick in
  `updateStateMask` and in `getNetUpdate`/`setNetUpdate`. A clear test sends 0.
* **+0x90 is still not named.** It is not a `world::Object` (slot 0x100 there is
  `setRotationSecondary`), an `ObjectTemplate` (`setPhysicsNodeComponent`) or a
  `PhysicsSpring` (`setPositionalFriction`): none of them returns flags at
  0x100. The only other code that makes the call is `PhysicsSpring::updatePhysics`
  (0x638c60).

28 December: the spring's fields are **read** now, not skipped
(`readSpringNetworkable`, `SpringNetState`), and the world keeps each vehicle's
springs (`WorldView::vehicleSprings`); a wheel whose spring has a record is
drawn at that position in its parent (`app/world_view`, the wheel loop). What
the fields are, from OpenBF2's `SpringNetworkable` and `PhysicsSpring`, checked
against the Linux symbols:

| field | what it is |
|---|---|
| the bit | set by `updateStateMask` (0x5dfe80) only when the spring object's translation (relative to its parent, absolute without one) differs from the previous record's by more than 1.1920929e-7 |
| vector 1 | that translation; the client applies it at once with `setRelativePosition` when `globalUseSpringFix` (Linux 0xf6793c, 1) — `predict` is empty |
| vector 2 | the `PhysicsSpring`'s deflection (the node's +0x25c vector above): anchor − wheel, in world axes; the client copies it into its own spring |
| the extra 16 bits | the wheel's spin (2t/65535 − 1) × 256, applied at once |

**Measured: the bit never comes.** On the live Karkand server, 1415 records of
the Humvee/Vodnik layout (`RERSSSS`) in one run and ~400 in another, 706 of
them with the hull moving (mask 0xb), every cut ending on the record's last
bit — and not one spring with its bit set (`OBF2_TRACE_MEMBERS=1`, "springs
moved"). The reason is in `PhysicsSpring::updatePhysics` (Linux 0x638c30):
every tick it measures the deflection and then puts the wheel back at its rest
relation (`setRelativeTransformation` with the relation's translation), so at
`updateStateMask` the translation is always the same. The suspension a client
shows is therefore its **own** wheel physics — the client's copy of
`updatePhysics` and whatever pushes the wheel out of the ground between ticks
— and that is **not reversed**. Until a record comes, our wheel is lifted out
of the terrain by its tread (ours, marked so in the code).

Per-vehicle layouts, from `object_info <mod> --descriptor <vehicle>` (bits
with every mask clear: rotational 7, engine 11, spring 1):

| vehicle | driver descriptor | mask-only bits | measured |
|---|---|---|---|
| USJEP_HMMWV | SteeringWheel, Engine (NewCar2, 3-bit gear, 0x400), nav_RF (+nav_LF), Spring ×4 | 29 | **29**: a parked Karkand Humvee, 113 records of 114 (tails above) |
| jep_vodnik | the same as the Humvee | 29 | not measured |
| JEEP_FAAV | SteeringWheel, Engine, Spring ×2, nav_RF (+nav_LF), Spring ×2 | 29 | **29** (`observe-5`) |
| USAPC_LAV25 | Turret, BarrelBase, then `USAPC_LAV25_Barrel` (GenericFireArm) | — | the record continues: tails of 90 bits and up |
| apc_btr90 | Turret, BarrelBase, then the barrel's GenericFireArm | — | not measured |

The LAV-25 and BTR-90 stop where the cut stops: the turret's firearm
networkable is not read. The LAV-25's tree after it still has the TOW tube,
hud_Spring, smoke launcher, Engine with four nav bundles and six springs, four
passenger gun bases, a Wing (rudder) and a second Engine (water). The Humvee's
tree ends with `Car_horn` (GenericFireArm, the driver's seat). The measured 29
bits leave no room for it, so either it has no networkable or the descriptor
leaves it out. **Not established.**

**Measured on the FAAV** (two Mac clients on `bf2-qa2`,
`work/wheels/faav-12`, `observe-5`): the root group's ghost record after the
SimpleObject tail is SteeringWheel (bundle), Engine, Spring, Spring, **one**
steering bundle, Spring, Spring, and nothing else: a parked FAAV is 29 bits
(7 + 11 + 4 × 1 + 7), and every parsed record ends on its last bit. So
`JEEP_FAAV_nav_LF` has no networkable on the wire although its template sets
`BasicInfo`: it shares nav_RF's (below, "Shared networkables"). The bundle that is sent swings its yaw
0 → +30 → −30 with the driver's steering, and the steering wheel's roll ±60.
A ghost cut that does not end on the record's last bit falls back to the
leading rotational bundles, so other vehicles keep what they had. The
controlled record continues past the descriptor and keeps the rotational
prefix only.

**The tails, measured** (`openbf2 --connect … --trace-tails <id>` prints every record's bits
after the head, `GhostRecord::tail`; Karkand's Humvee 1841, jeep 1824, T90 1830, LAV 1832):

* a parked Humvee's record is **head 19 bits (mask 0) + a tail of exactly 29 bits, all zero**,
  113 times of 114: with nothing changed the tail is only its networkables' own masks, so the
  masks of a Humvee's descriptor add up to 29 bits. The same Humvee's full record carries a
  107-bit tail: 78 bits of fields;
* the other vehicles' tails grow in **steps of 12 bits** (jeep 41, 53, 65, 81; tank 41, 53,
  65, 77, 89, 105…; LAV 90, 102, 106, 118…) with +4 and +16 steps between — the 12-bit
  fields of `RotationalBundleNetworkable` (above) and 4-bit ones;
* the **first seven bits** of a moving tank's, LAV's or jeep's tails are 1 or 9 in nine
  records of ten (`1` = bit 0 alone, `9` = bits 0 and 3): read as a `RotationalBundle` mask
  that is "rotation about X" with or without its rate — not what a turret does, so
  **the first networkable of the tail is not the turret's** (or not a `RotationalBundle`).

What this leaves is the **composition**: which networkable classes a template's descriptor holds
and in which order. `FUN_006aa300..0x6aaa10` builds it from the template tree
(`FUN_006a8970` collects every object whose slot `+0xd4` is not null — class id from
`template->+0x10` — and `FUN_006a5e20` merges equal ones: the same class and the same
wheel parameters (`0x947d`/`0x9472`) share one entry). With the per-class layouts
(`EngineNetworkable` has 40-odd blocks including a string; `SpringNetworkable`, the target and
destroyable ones are unread) the totals above are the check: every record has to end exactly.


## The client's clock and its tick budget

Found the caller the previous section did not:

* `FUN_004d5740` — the client's frame. `param_2` is the number of ticks due.
  With an allowance at `+0x148`: more ticks due than allowed → run **one**, the
  allowance drops to 1, the rest are dropped; otherwise the allowance grows by one
  per frame up to 3. Each tick runs `FUN_005c0460`. It also reads
  `GSUseClientSidePrediction` (default 1) into `+0xfd`.
* `FUN_005c0460` — one client tick: … `FUN_005c0260` (our actions) … then
  `FUN_004d5460`, which calls `predict(gameTime * 1000)` (slot +0x14 of the
  networkable's interface, 0x8fcb8c for a soldier) on every active descriptor
  except our controlled object and its vehicle.
* the game time: `FUN_004c4400` returns 0x9a7420 = the game tick (0x9a7428) ×
  1/30 (0x970398). `FUN_004c4440` sets the tick, `FUN_004c4470` adds to it;
  `FUN_004ee9f0` resets it to 0 at a level's start.
* `FUN_004d4b30` (the replay) sets the tick to the packet's server tick
  (`GhostManager +0x1080`, the 4th argument, 0x4d4bc9) and adds one per action
  played again (0x4d4c15, network mode 1).

Measured on the live server with that clock: the game tick runs 5–9 ticks ahead
of the newest packet, which is the number of our actions the server has not
answered (5–7, steady — not growing). The replay lands 0.00 m from the prediction
over 504 corrections while running. Frame blending between ticks is ours
(`BF2FrameInterpolator` exists, not reversed).

## Template numbers, reproduced

`tools/template_order.py --walk lower` and `obf2::game::TemplateNumbers`
(`tools/template_numbers/template_numbers <modDir> [name…]`) give the server's
numbers for the mod's templates; both agree line by line (6294), and with every
pair measured on the live Karkand server at offset 0:

| name | server | ours |
|---|---|---|
| us_heavy_soldier / us_light_soldier | 3283 / 3284 | 3283 / 3284 |
| lrg_stonebridge, barrel_yellow, trafficlight_dest, trestle01_dest, highway_bridge_low_segment | 3696, 3741, 3762, 3763, 3770 | the same |
| aircontroltower(_mec), mobileradar_mech/us_dest | 3970, 3972, 3989, 3991 | the same |
| jep_vodnik, RUTNK_T90, USAPC_LAV25, USJEP_HMMWV, USTNK_M1A2 | 5007, 5035, 5134, 5184, 5217 | the same |
| ARS_D30, ATS_HJ8, ATS_TOW, MEC_BIPOD, US_BIPOD, USART_LW155 | 5498, 5503, 5510, 5553, 5561, 5575 | the same |

The rules, each found by what it fixed:

1. archives in `ServerArchives.con` order, each walked on its own;
2. directory entries sorted by lower-case name — `_asia` before `ambient…` (the
   zip's order put `_asia` and `_middle-east`, 266 templates, after `military`:
   offset +241 against −25);
3. a name created again takes no new number (25 repeats before the soldiers,
   one before `ARS_D30`: exactly the −25 and −26);
4. the files are run at the script runner's **highest level**: `BF2.exe`
   0x69ec30 compares keywords with `_stricmp` (0x737eb0) and, at scope depth 0
   (`+0x89c`, pushed by `if` at 0x69eb90, popped at 0x69ebe0), refuses `beginRem`
   ("\"beginRem\" not allowed on the highest level!", 0x69eed7) and `if` (0x69f625)
   — the line is dropped, the block runs. Three templates inside `beginrem` blocks
   (`em_vExp_Su30_Fuselage`, `p_vExp_Su30_Fuselage`, `em_vexp_mig29_fuselage`)
   are numbered by the server; skipping them left us 3 short.

Not covered: the level's own templates (control points, 5720/5721 on Karkand) and
where `Common_server.zip` and `Booster_server.zip` fall relative to them.

## Between ticks: `BF2FrameInterpolator` and the camera

The client's frame, `FUN_0040ca80`:

1. the ticks due this frame (`FUN_006a41c0` of the timer);
2. when there are any, `storeObjectStates(ticks)` (`FUN_0045bbb0`, the path
   `…\Main\BF2FrameInterpolator.cpp` in its checks) stores every visible object's
   transform and the tick count (`+4`) **before** the ticks run
   (`FUN_0045b1f0` per object tree);
3. the ticks (`DAT_0099e348 +0x2c(ticks, 1/30)`);
4. before drawing, `interpolateObjectStates` (`FUN_0045c190(now, tick start)`):
   `f = (now − tick start) / (ticks × 1/30)`, clamped to −0.1..1.1 (0xbdcccccd,
   0x3f8ccccd), each stored object blended by `FUN_0045bfc0(object, f)`; the
   soldier's camera (class 0x9493) is not blended — it gets this frame's mouse
   movement from the input device (+0x38) through its component 0xc4d7 (`+0x94`);
5. draw, then `FUN_0045c4b0` restores the states.

Measured with `--trace-frames` while turning and running: before, the look and the
eye stood still for 3–5 frames and jumped each tick; with the body blended by `f`
and the unsent mouse added to the look every frame, the yaw grows by exactly 0.5°
a frame (5 px × 0.02 × 5) and the eye moves every frame. Steps of 0.5–1° remain
where a server state corrects the look; where they come from (the mouse offset at
`+0x244`, which the state does not carry) is not established.

## Two replay details and whose death it is

**The counter's own action is dropped too.** `FUN_004d4b30` calls `FUN_005bc530`
(drops actions older than the counter) and then `FUN_004cbf60` on the same buffer
(0x4d4bce), which takes the head off as well. The counter is the tick of the
action the server has **played**: `FUN_005b7390` writes `+0x20e4` from the
player's action buffer `+0x10`, which `FUN_004cbf60` sets when it pops an action
to play (`FUN_004cc400`); a counter already sent goes as −1 (against `+0x20e8`).
Keeping the counter's action played it twice: on the live server a fast turn
(`--look-at …:25:0`, 2.5° a frame) left 4–9 actions unanswered and corrected the
look by degrees; dropping it, 1 action is unanswered and the replay lands on the
prediction exactly (`look: … ours X -> X`), 482 corrections at 0.01 m.

**`NEPlayerSpawned` and `NEPlayerDead` go to every client.** On a co-op server
with bots, every bot's death reset our body. `GameLogic::killPlayer` (Linux server
0x47a6b0) posts `PostRemoteEvent(6, 10, data, 8)` (0x47a91c): +0 the player's
`vtable+0xa8` (the id — bots 244..255 on the live server, ours 2), +4 a byte
from the third argument (purpose not established). `NEPlayerSpawned` carries the
id in its four bytes. Only events naming our player id are ours.

Still not found: once in a while a ghost header's tick reads as garbage
(4067420318) — not in a 563-packet capture, so rare; the packet it comes from is
not identified.

## "Pressed DONE quickly and did not appear": we took someone else's id

Reproduced with `--click-at <frame>:727:546` (it now reaches the spawn screen
too): 2 of 4 runs did not spawn. In both, the server listed two players of ours —
`OpenBF2` (id 2), the previous run's session not yet timed out, and `OpenBF2_0`
(id 0), this one, renamed because the name was taken. We found ourselves by the
name's tail, took id 2, and ignored `NEPlayerSpawned = 0` — which arrived right
after our `NESelectSpawnGroup`: the server had spawned us.

Our player id is our connection's: `ConnectAccept`'s connection id equalled the
player id in every one of seven runs (0, 2, 3), the renamed one included. After
the change both failing cases spawn.

While looking, `ServerGameLogic::uPlayingSpawning` (Linux 0x4ab5a0) turned out to
hold a third check the notes above missed: when the group is missing or
`group->vtable+0x58(isAI)` refuses, the server clears the player's group
(`setSpawnGroup(0)`, 0x4ab66a) and sends that player `PostRemoteEvent(6, 6)` —
`NESelectSpawnGroup` without data, "choose again" (0x4ab696). It did not occur in these runs; it is handled now (below).

## A flag's group is never a run-time one

The maintainer's run on the co-op server: the right player id, DONE on the gas
station, `step: spawn point 197 (at 29 m …)` — and no spawn. The server had sent
26 groups: the level's (1..6, flags `101`) and run-time ones from 192 (`000` at
the map's centre while empty, or at a vehicle, like 194..197). The LAV's group 197
stood 29 m from the flag, the flag's own group 3 36 m, and the nearest won.

`SpawnManager::createDynamicSpawnGroup` (Linux 0x4ba5a0) numbers the groups it
makes at run time from 192 (`movl $0xc0`) to 255 (`cmpl $0x100`), the first free
one. A flag's group is the level's, so below 192: `nearestSpawnGroup` skips the
rest (`kDynamicSpawnGroupFirst`). Two runs after the change: group 3, spawned.

`CreateSpawnGroupEvent`'s fields, from its construction in
`SpawnManager::createSpawnGroupOnClients` (0x4b96e0): the group's number
(`+0xa4`), the network id (`+0x10`), the team (`vtable+0x38`), then three flags —
the first is `group->vtable+0x58(false)`, the same "can a human spawn here" the
spawn loop asks; the second `+0x9a` and the third `+0xa0`, purposes not
established — and the packed position.

When that check refuses later, the server clears the player's group and sends
`NESelectSpawnGroup` without data (0x4ab66a / 0x4ab696). The client's answer
(`GameClient::handleEvent` case 6, OpenBF2) is only `postEvent(ECGame, 7)` for the
local player; no HUD listener of `ECGame 7` is reconstructed there
(`BF2HudManager::handleGameEvent` takes 6, 8 and 11), so what the screen shows is
not established. Ours reopens the join the way a round reset does
(`JoinSequence::reopen`): our DONE had left it at `Done`, where a second DONE sent
nothing — the player could not spawn at all.


## The end of a round and the next map

From OpenBF2 (`ServerGameLogic::endGame`, `GameServer::loadPath`,
`GameServer::waitForClients`, `GameClient::handleDataBlock`,
`EndOfRoundEvent.cpp`, `MapList.cpp`), checked against the live co-op server.

1. **The round ends.** `EndOfRoundEvent` (48): three 32-bit numbers — the rounds
   still to play on this map (`roundsPerMap - roundsPlayed - 1`), the winning team
   and the victory type (`deSerialize`, Linux 0x8070a00). The client resets its free
   camera, gives the winner and the type to the score manager and the rounds left
   to the end-of-round movie. The game status goes to 2 (end of game) and block 8
   (`EndOfRoundInfo`, compressed) follows: the movie's data and its delay. Live:
   637 and 786 bytes.
2. **About thirty seconds later the server loads the next map** (the same map
   again when the rotation has one). `loadPath` sends every client its `MapInfo`
   (block 2, `clientLoadLevel(-1)`), then `NEEndOfRoundGuard` (6, 20), and waits
   up to ten seconds for each client to have it. **The client sends nothing for
   the guard**: `PostRemoteEvent::eventReceivedByRemote` counts it on the server
   as soon as the packet carrying it is acknowledged.
3. **The client unloads and loads.** Live, two `MapInfo` come: the first with an
   empty name — `handleDataBlock` case 2 takes that as the unload (`m_isRunning =
   false`, `gameLogic->unload()`) — then the named one, with a new challenge
   number. The client loads the level and answers `NELoadComplete` and its content
   check, exactly as on joining; the server pushes the database again and the
   round resets (`NEReset`) once more.

Block 5 is the server's rotation (`MapList`): a u16 count, a u16 index of the map
being played, then per entry a u16-length name, a u16-length mode and a u16 size,
little-endian. It is sent once, at authentication (`GameServer::authOk`), with the
server info. We had read its first entry as "the level", which only held because
our server's rotation has one map; the level is block 2's.

Ours: `RemoteWorld::leaveLevel` on a second `MapInfo` (the old level's objects,
groups and soldier go — `WorldView::leaveLevel`; the players and squads are the
connection's and stay), `loadServerLevel` on the named one, and the application
ends the level's session and opens the next in the same window
(`JoinSequence::restartForLevel`). Live: an `admin.runNextLevel` during our load
and the server's own change after a round — both rejoined, both spawned. The
current client presents a shared results screen until the round reset or map unload.
See [multiplayer round results and match controls](phase-5-multiplayer.md).

## Leaving the server

`NetClient::sendDisconnect` (OpenBF2): the basic header of type 5, then a 32-bit
reason; `GameClient::disconnect` closes with 13, and `closeConnection` sends it
three times. Ours sent the header alone, which the server did not take for a
goodbye: every run left its player on the server until the time-out (seen as
`OpenBF2_1`, `OpenBF2_2` … on later joins). `writeDisconnect` sends the reason now;
the player is gone from `admin.listPlayers` right after the run.

## The wait before a respawn

After a death the server lets the player spawn no sooner than `sv.spawnTime`
later (15 s on our rig): our player's state carries the tick (0x20,
`spawnAtTick`), the spawn screen counts it down ("TIME TO SPAWN"), and the log
says `server: we may spawn at tick N (… s away)`. Measured: suicide at 25.1 s, DONE
straight after, spawned at 40.2 s — the server's 15 s, not ours. The first spawn
after joining takes 0.3 s from DONE.


## Delivery: how our packets and events reach the server (`net::bf2::Link`)

Taken from OpenBF2's `SWConnection`, `NetClient`, `ClientConnection` and
`GameEventManager`; the spawn loop checked against the Linux server
(`ServerGameLogic::uPlayingSpawning` 0x4ab5a0: spawn when the player's
`getSpawnAtTick` (vtable +0x1d8) is not ahead of `WorldPref::getTickCount`, every
third tick).

* **Numbers.** Every data packet takes the next 6-bit number, from 1. A ping
  response carries the last one sent, not a new one. Each packet names the last
  number received from the server and a 32-bit mask of the ones before it; the
  mask shifts by the gap and takes a 1 per data packet received, a 0 per ping
  with its flag set. A data packet repeating the last number, or more than 31
  behind, is dropped whole.
* **Answers.** The server's acknowledgement turns into one delivered-or-lost per
  data packet we sent, oldest first.
* **Events.** They wait in a queue; a data packet carries one block: every event
  queued (up to 255), or the oldest lost block whole, under its own 5-bit number,
  with the resend bit. At most 15 blocks stand unconfirmed. The receiver executes
  blocks strictly in order.
* **Pace.** The original sends a data packet 20 times a second (`ClientConnection`
  +0x14) — the actions carry the acknowledgement. With no soldier we send an empty
  one at that pace for the same reason.

What we did before, and what it cost: every event in a packet of its own, sent
once, our mask always "everything received", and no data packets at all between
events before a spawn. The server's window of 15 unconfirmed blocks to us then
filled with the bots' deaths and spawns, and our `NEPlayerSpawned` and soldier
waited for the next acknowledgement — the ~3 s between DONE and appearing.
Measured on the live server, DONE to `NEPlayerSpawned`: 3.04, 3.05, 3.00 s before;
0.10, 0.05, 0.08 s after.

The choice itself is the original's too: DONE sends `NESelectSpawnGroup` alone
(`BF2HudManager::setDone`); the kit goes the moment it is clicked and only when it
differs from the player's (`HudKitSelection::selectKit`); the team only on a change
(`selectTeam`). What is still ours: a kit not yet sent by DONE (the screen opens on
kit 0, the server's player may hold another) goes at DONE in the same packet.

The log: `event block N (k events, packet S) confirmed|LOST after T ms`, and the
end-of-run `delivery:` line.
