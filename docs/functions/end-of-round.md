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
| rounds won | `TeamScore::m_roundsWon` | **not read on our side: 0** |
| team rows | `getPlayersSortedByScore(team)` | a row is name, raw rank, kills, deaths, score, teamwork, commander score, squad mate, commander, local. A tie's order is **not read**; ours keeps the list's order |
| previous map | the host's current map when the record is made (0x49b4f5..0x49b55f) | the movie compares it with `getMapPath`: the same map opens the score list, another one opens the briefing |
| ticket history | the block's rounds | map, both teams' tickets |
| awards (`ts`, `tsn`, `ss`, … eleven pairs) | | **not taken** |
| the best squad (0x49b85f..0x49bb4e) | | **not built** |

## What the movie asks, and what we answer

All of these follow OpenBF2's SwiffPlayer.cpp. Its `sub_` addresses are cited
where it names them.

* `EndOfRound`:
  * `getWinningTeam` (0x10011150): winner − 1 when the victory type is 3, else -1.
  * `getMyTeam` (0x10011e20): the team whose rows hold the local player.
  * `getPreviousTeamName` (0x10011090), `getTeamNameOfPlayerAtPosition`
    (0x10010380).
  * `getPreviousMapPath`, `getPreviousMapSize`, `getPreviousMapGameMode`.
  * `getTicketHistorySum`.
* `General.getListEntries`:
  * `teamScore <team> <mode>`: mode 0 is the rows less the commander, 1 the
    commander, 2 the local player.
  * `topPlayers <position> <mode>`: seven label/value rows, or the kits played.
  * `ticketHistory`.
* `Client.getEORType`: 1 when the host's game status is 1, else 0.

Not made yet:

* the `topSquads`, `hscores`, `hscoreKits`, `hscoreVehicles` and `eorsinfo` lists
  (the TOP SCORES page and the awards);
* `getSquadTeamName`;
* `getPreviousMapName` and `getPreviousMapGameModeName`.

## Seen on screen

On the live server, frame 4640 of the run above shows the SCORE LIST page. It has
both teams' rows, our player highlighted in his team and on the "me" line, and
"USMC WON THE ROUND". ROUND RESULTS lists the history with the maps' names, and
TOTAL TICKETS is filled.

The scores were all 0. The round lasted seconds, so a non-zero row from the block
has **not been seen on screen**. The caption at the top reads "MAP LOADED, SELECT
THE JOIN GAME BUTTON…", because nothing is loading yet. What the original shows
there between rounds is **not measured**.

A live session without the menu has never booted the engine's level list. The
screen adds the level being played, so the movie can name it.
