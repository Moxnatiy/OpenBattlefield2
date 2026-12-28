#pragma once
// The end-of-round record from what a live round hands us: the server's summary
// block and our own list of players — `SwiffHost::setEndOfRoundInfo` (BF2.exe
// 0x4994c0; OpenBF2 Menu/SwiffHostEndOfRound.cpp). Notes:
// docs/functions/end-of-round.md.
#include <array>
#include <string>
#include <vector>

#include "obf2/hud/scoreboard.h"
#include "obf2/net/end_of_round.h"
#include "obf2/swf/end_of_round.h"

namespace obf2::app {

struct EndOfRoundInput {
  int winner = 0;       // `EndOfRoundEvent`'s, 1-based (`forceSetWinner`)
  int victoryType = 0;  // `EndOfRoundEvent`'s (`setVictoryType`)
  std::array<std::string, 2> teamNames;  // `getTeamName(1)`, `getTeamName(2)`
  std::array<int, 2> roundsWon{};        // `TeamScore::m_roundsWon`
  std::vector<hud::ScoreboardPlayer> players;
  int localIndex = -1;  // our player's index, -1 when none
};

swf::EndOfRound buildEndOfRound(const net::bf2::EndOfRoundInfo& summary, const EndOfRoundInput& input);

}  // namespace obf2::app
