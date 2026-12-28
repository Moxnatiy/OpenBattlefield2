# The end of a round: the record and the screen between rounds

Sources: OpenBF2 (B2BF, GPL-3.0, read for hints only) with the BF2.exe addresses
it names; the movie `Menu/External/FlashMenu/endOfRound.swf` read with
`tools/swf_read.py` and `tools/swf_disasm.py`; a live run on the Docker server.

## The chain

1. The server's `EndOfRoundEvent` (winner, victory type, rounds left). Its client
   side (`executeClient`, OpenBF2 Game/GameEvents/EndOfRoundEvent.cpp; BF2.exe tail
   0x542a30) sets the score manager's winner (`forceSetWinner` +0x1c) and victory
   type (`setVictoryType` +0x20).
2. Data block 8, the summary (`EndOfRoundInfo::setFromDataBlock`, OpenBF2
   Game/EndOfRoundInfo.cpp; ours `net::bf2::parseEndOfRoundInfo`). It carries:
   * a zlib text of `\key\value` pairs, from `stats/endofround.py`;
   * the delay;
   * a score row per player: kills +0x14, skill +0x08, deaths +0x10, score +0x00,
     teamwork +0x04, commander +0x0c, in that wire order. They are written into the
     players' score data;
   * the game logic's ticket history, which is replaced whole.
3. `GameClient` hands the text and the delay to `SwiffHost::setEndOfRoundInfo`
   (BF2.exe 0x4994c0; OpenBF2 Menu/SwiffHostEndOfRound.cpp). It builds the record
   below, keeps it at host +0x7bc, and posts `ECMenuMenuEvent_EnableBetweenRounds`
   (category 10, id 9) with the delay.
4. That event's handler (OpenBF2 Core/ModuleRegistry.cpp) makes a
   `BetweenRoundsLogic` (BF2.exe 0x4a37e0). It loads `endOfRound.swf` in place of the
   game's frame. `RemoveLoadingScreen` (5) and `DisableBetweenRounds` (10) release it.

Ours: `app/end_of_round` builds the record, `LoadingScreen::openBetweenRounds`
opens the movie with it, and the frame loop (`app/game`) draws it instead of the
world once the delay has passed. It stays up until the map changes.

On the live server, `admin.runNextLevel` 40 s into a round gave this:

```
END OF ROUND: winner team 2, victory type 3
END-OF-ROUND SUMMARY: 716 bytes, decoded
between rounds: the end-of-round movie is open after 15.0 s (delay 15), winner 2, victory type 3, rows 6 + 7
```

`--screenshot-at` now also saves a between-rounds frame.

## The record (`swf::EndOfRound`)

| part | from | notes |
|---|---|---|
| winner, victory type | the score manager, low byte each | `getWinner` +0x18, `getVictoryType` +0x24 |
| top players 0..2 | `np<i>`, `tsp<i>`, `ssp<i>`, `csp<i>`, `bfp<i>`, `bhp<i>` | keys compared without case; an unknown key's value is used up |
| favourite kit or vehicle | `tk<k>p<i>`, `tv<v>p<i>` for types 0..6 and players 0..8 | the strictly longest time wins, so the first of a tie; only players 0..2 are read back |
| accuracy | hits × (1 / fired) × 100 | single precision |
| a top player's rank | the named player's score data | `rankOfPlayerNamed` 0x488160: an empty or unknown name, or rank -1, gives 0 |
| team name | `gameLogic->getTeamName(team)` | ours: the level's `gameLogic.setTeamName` |
| rounds won | `TeamScore::m_roundsWon` (+0x88) | the score manager's ghost, mask bit 0x800 (`net::bf2::Score`). endOfRound.swf never asks for it: its `getNumVictories` (0x100124d0 by OpenBF2) reads another summary, and the movie has no such call |
| team rows | `getPlayersSortedByScore(team)` | a row is name, raw rank, kills, deaths, score, teamwork, commander score, squad mate, commander, local. A tie's order is **not read**; ours keeps the list's order |
| previous map | the host's current map when the record is made (0x49b4f5..0x49b55f) | the movie compares it with `getMapPath`: the same map opens the score list, another one opens the briefing |
| ticket history | the block's rounds | map, both teams' tickets |
| awards | eleven pairs `<stat>` / `<stat>n`: `ts`, `ss`, `cpc`, `cpa`, `cpd`, `ka`, `he`, `rev`, `rsp`, `rep`, `drs` | teamwork, combat, flag capture, capture assist, defend, kill assist, heal, revive, resupply, repair, driver. The winner's rank by name, as for a top player |
| kit and vehicle leaders | `sk<k>` / `skn<k>`, `sv<v>` / `svn<v>`, types 0..6 | the same shape as an award |
| the best squad (0x49b85f..0x49bb4e) | per team, the squads' summed scores | walked in squad order from a floor of -10000, strictly greater, so the lowest id wins a tie and a squad summing 0 still wins. Its leader (`getSquadLeader`) must be known; then its name, the sum, the leader and the other members in score order. Ours: the squad's name is the server's `ChangeSquadNameEvent` name, else the default table's (`defaultSquadName`); the leader is the player whose state says so |

## What the movie asks, and what we answer

All of these follow OpenBF2's SwiffPlayer.cpp. Its `sub_` addresses are cited
where it names them.

* `EndOfRound`:
  * `getWinningTeam` (0x10011150): winner − 1 when the victory type is 3, else -1.
  * `getMyTeam` (0x10011e20): the team whose rows hold the local player.
  * `getPreviousTeamName` (0x10011090), `getTeamNameOfPlayerAtPosition`
    (0x10010380).
  * `getPreviousMapPath`, `getPreviousMapSize`, `getPreviousMapGameMode`.
  * `getPreviousMapName` (0x10010c50): the mod's name of the map, "Unknown Map"
    without one. `getPreviousMapGameModeName` (0x10010f20): the mode's name.
  * `getSquadTeamName` (0x10010490): `EOR_bestussquad`, `EOR_bestmecsquad`,
    `EOR_bestchinesesquad` for US, MEC, CH, else `EOR_best<name>squad`.
  * `getTicketHistorySum`.
* `General.getListEntries`:
  * `teamScore <team> <mode>`: mode 0 is the rows less the commander, 1 the
    commander, 2 the local player.
  * `topPlayers <position> <mode>`: seven label/value rows, or the kits played.
  * `ticketHistory`.
  * `topSquads <team> <mode>` (0x1002eaa6..0x1002ef35): mode 0 the squad's name
    and sum, 1 its leader, 2 its other members. A team without a best squad
    answers modes 0..2 with one "N/A" row.
  * `hscores <group>` (0x1002f448..0x1002f721): the awards in groups — 0
    teamwork, 1 combat, 2 the three flag awards, any other the six from kill
    assist to driver. A row is the label and "N/A" unless the winner has a name
    and a score above zero.
  * `hscoreKits`, `hscoreVehicles`: the same per kit and vehicle type. The
    vehicle type 5 (artillery) is left out.
* `Client.getEORType`: 1 when the host's game status is 1, else 0.

  * `eorsinfo <selector>` (0x1002f767..): the server's settings for the SERVER
    INFO box of MAP BRIEFING, a label and a value per row. A value is the live
    server's — the tail of block 0, read whole by `parseServerInfo` (OpenBF2
    `ServerInfo::updateFromDataBlock`) — when non-zero, else the server
    browser's record. Selector 0: friendly fire (the block's always-true flag),
    rounds per map, spawn time, time limit in minutes, ticket ratio, team ratio.
    Selector 1: auto-balance, global unlocks, then in co-op the bots' ratio,
    count and difficulty **from the browser record only**, otherwise no
    vehicles. Its totals are 6 and 2, the second as shipped whatever the rows.

Not made yet:

* the server browser's record. A live session connects by address and keeps
  none, so `eorsinfo`'s fallback is 0 and the co-op bot rows are always 0.
  Whether the original has a record after a direct connect is **not measured**.

A server's block carries `useGlobalUnlocks` as `ranked || (internet && the
setting)` (OpenBF2 `ServerSettings::getUseGlobalUnlocks`), so a LAN server sends
0 whatever its config says. The local server's config has it at 1 and sends 0.

## Seen on screen

On the live server, with the round ended by `admin.runNextLevel` after 150 s and
`--click-at` on the tabs (frames 16 420 to 17 411 between rounds):

* SCORE LIST: both teams' rows by score, non-zero and negative scores from the
  block (F. Lindblom 2, J. Persson -3), our player highlighted, "USMC WON THE
  ROUND", the map's name and "Co-op" over the minimap, ROUND RESULTS and TOTAL
  TICKETS.
* TOP PLAYERS: the three top players with their kits, and both teams' best
  squads. USMC's Alpha shows 15, the sum of its leader's 0 and its members' 9, 6
  and 0; MEC's shows 0, the sum of 0, 2, 1 and -3.
* TOP SCORES: the awards, kits and vehicles, each with its winner and score or
  "N/A".

* MAP BRIEFING: SERVER INFO with the local server's settings — rounds per map 3,
  spawn time 15, time limit 0, ticket ratio 2000, team ratio 100, as its
  `serversettings.con` has them; the bot rows 0 (above).

The USMC squad's rows are drawn greyed and the MEC squad's are not. That is the
movie's own styling; why it differs is **not established**.

The caption at the top reads "MAP LOADED, SELECT THE JOIN GAME BUTTON…", because
nothing is loading yet. What the original shows there between rounds is **not
measured**.

A live session without the menu has never booted the engine's level list. The
screen adds the level being played, so the movie can name it.
