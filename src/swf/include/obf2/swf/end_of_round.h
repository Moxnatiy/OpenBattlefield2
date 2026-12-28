#pragma once
// The round's result as the end-of-round movie asks for it — the record
// `SwiffHost::setEndOfRoundInfo` (BF2.exe 0x4994c0; OpenBF2
// Menu/SwiffHostEndOfRound.cpp) builds from the server's summary block and the
// client's own players, and `General.getListEntries` / `EndOfRound.*` in
// SwiffPlayer.dll answer from. Notes: docs/functions/end-of-round.md.
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace obf2::swf {

struct EndOfRound {
  // One row of a team (`SwiffEndOfRoundPlayer`): the player's score data.
  struct Player {
    std::string name;
    int rank = 0;        // the score data's rank, a -1 kept as -1
    int kills = 0;
    int deaths = 0;
    int score = 0;
    int teamScore = 0;   // rplScore
    int cmdScore = 0;
    bool isSquadMate = false;
    bool isCommander = false;
    bool isLocalPlayer = false;
  };
  // One of the three top players (`np<i>`, `tsp<i>`, … in the summary's text).
  struct TopPlayer {
    std::string name;
    std::string team;    // his team's name, when he is among the rows
    int rank = 0;
    bool isLocalPlayer = false;
    int teamScore = 0;
    int skillScore = 0;
    int cmdScore = 0;
    int bulletsFired = 0;
    int bulletsHit = 0;
    int favouriteKit = -1;      // the kit with the longest `tk<k>p<i>`, -1 when none
    int favouriteVehicle = -1;  // the same for `tv<v>p<i>`
    float accuracy = 0.0f;      // hits / fired * 100, in single precision
    std::vector<int> kits;      // every kit with a time, in kit order
  };
  // A named winner with a score: an award, a kit's or a vehicle type's high
  // scorer (`ts`/`tsn`, `sk<k>`/`skn<k>`, `sv<v>`/`svn<v>` in the summary's
  // text), or a member of a team's best squad.
  struct Scorer {
    std::string name;
    int rank = 0;    // `rankOfPlayerNamed`: 0 for an unknown name or a rank of -1
    int score = 0;
    bool isLocalPlayer = false;  // the host's `isLocalPlayerName` (+0x2e8) on the name
  };
  struct Team {
    std::string name;
    int roundsWon = 0;
    std::vector<Player> players;  // sorted by score
    // The best squad (0x49b85f..0x49bb4e): empty name when the team had none.
    std::string bestSquadName;
    int bestSquadScore = 0;       // its members' summed score
    Scorer squadLeader;
    std::vector<Scorer> squadMembers;  // the others, by score
  };

  // The map the round was played on, through the host's own questions at the
  // time (0x49b4f5..0x49b55f: `getCurrentMapName`, `…GameMode`, `…MaxPlayers`,
  // `…Size`) — `EndOfRound.getPreviousMap*`.
  std::string mapName;
  std::string gameMode;
  int mapSize = 0;

  // The game logic's ticket history as the summary block left it
  // (`EndOfRoundInfo::setFromDataBlock`, OpenBF2 Game/EndOfRoundInfo.cpp): a
  // round per row, its map and both teams' tickets.
  struct Round {
    std::string map;
    std::array<int, 2> tickets{};
  };
  std::vector<Round> ticketHistory;

  int winner = 0;       // the score manager's, 1-based
  int victoryType = 0;  // 3 when a team won
  std::array<TopPlayer, 3> topPlayers;
  std::array<Team, 2> teams;
  // The eleven category awards in `kEndOfRoundAwardKeys` order, and the high
  // scorer of each kit and vehicle type.
  std::array<Scorer, 11> awards;
  std::array<Scorer, 7> kitLeaders;
  std::array<Scorer, 7> vehicleLeaders;

  // Not the engine's record: the live server's settings that `eorsinfo` asks
  // the host for (`getServerInfo*`, SwiffHost +0x380..+0x3ac by OpenBF2 — the
  // client's `serverInfo` block 0), carried beside it for the same screen.
  // Absent when the block did not carry them.
  struct ServerSettings {
    bool alwaysTrue = false;  // the friendly-fire row
    int roundsPerMap = 0;
    int spawnTime = 0;
    int timeLimit = 0;        // seconds
    int ticketRatio = 0;
    int teamRatioPercent = 0;
    bool autoBalanceTeam = false;
    bool useGlobalUnlocks = false;
    bool noVehicles = false;
  };
  std::optional<ServerSettings> server;
};

// The awards' localisation keys in record order (SwiffPlayer.dll's table
// 0x100f33d8, OpenBF2 SwiffPlayer.cpp `kEndOfRoundAwardKeys`; every key is in
// mods/bf2/Localization/English/English.utxt). The summary names them
// ts, ss, cpc, cpa, cpd, ka, he, rev, rsp, rep, drs (`kEndOfRoundAwardStats`).
inline constexpr std::array<const char*, 11> kEndOfRoundAwardKeys = {
    "BFHQ_eor_teamworkscore", "BFHQ_eor_skillscore", "BFHQ_eor_captures", "BFHQ_eor_assists",
    "BFHQ_eor_defends",       "BFHQ_eor_killassist", "BFHQ_eor_heal",     "BFHQ_eor_revive",
    "BFHQ_eor_replenish",     "BFHQ_eor_repairs",    "BFHQ_eor_driver"};
// The summary's key of each award's score; its winner's name is the key with
// an `n` appended (0x4994c0's compare chain, OpenBF2
// Menu/SwiffHostEndOfRound.cpp; the pairs are endofround.py's `findTop`).
inline constexpr std::array<const char*, 11> kEndOfRoundAwardStats = {
    "ts", "ss", "cpc", "cpa", "cpd", "ka", "he", "rev", "rsp", "rep", "drs"};

// The localisation keys of a kit and a vehicle type by number (SwiffPlayer.dll's
// tables beside the favourite-equipment lists; OpenBF2 SwiffPlayer.cpp
// `kFavouriteKitKeys`, `kFavouriteVehicleKeys`).
inline constexpr std::array<const char*, 7> kEndOfRoundKitKeys = {
    "BFHQ_antitank", "BFHQ_assault", "BFHQ_engineer", "BFHQ_medic",
    "BFHQ_specops", "BFHQ_support", "BFHQ_sniper"};
inline constexpr std::array<const char*, 7> kEndOfRoundVehicleKeys = {
    "BFHQ_armor", "BFHQ_aviator", "BFHQ_airdefence", "BFHQ_helicopter",
    "BFHQ_transport", "BFHQ_artillery", "BFHQ_grounddefense"};

}  // namespace obf2::swf
