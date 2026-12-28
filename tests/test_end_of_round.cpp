// The end-of-round record (app/end_of_round.h): the summary's text and our
// players into what the movie asks for — `SwiffHost::setEndOfRoundInfo`
// (BF2.exe 0x4994c0).
#include <string>

#include "check.h"
#include "obf2/app/end_of_round.h"

using namespace obf2;

namespace {

hud::ScoreboardPlayer player(int index, const std::string& name, int team, int squad, int score) {
  hud::ScoreboardPlayer p;
  p.index = index;
  p.name = name;
  p.team = team;
  p.squad = squad;
  hud::PlayerScore s;
  s.score = score;
  s.teamwork = score / 2;
  s.kills = score / 3;
  s.deaths = 1;
  s.rank = index == 2 ? -1 : 4;
  p.score = s;
  return p;
}

void testRecord() {
  net::bf2::EndOfRoundInfo summary;
  // Keys arrive in any case (`compareIgnoreCase`).
  summary.stats = {{"np0", "Alpha"}, {"TSP0", "12"}, {"ssp0", "30"}, {"csp0", "0"},
                   {"bfp0", "40"}, {"bhp0", "10"}, {"tk1p0", "100"}, {"tk3p0", "250"},
                   {"tk4p0", "250"}, {"tv2p0", "5"}, {"np1", "Charlie"}, {"ts", "99"}};
  // Delta's row in the block: kills, skill, deaths, score, teamwork, commander.
  net::bf2::EndOfRoundInfo::PlayerResult row;
  row.player = 3;
  row.scores = {7, 8, 2, 90, 11, 3};
  summary.players.push_back(row);
  net::bf2::EndOfRoundInfo::RoundResult round;
  round.map = "strike_at_karkand";
  round.teams[0].tickets = 0;
  round.teams[1].tickets = 120;
  summary.history.push_back(round);
  app::EndOfRoundInput input;
  input.winner = 2;
  input.victoryType = 3;
  input.teamNames = {"MEC", "US"};
  input.players = {player(0, "Bravo", 1, 0, 5), player(1, "Alpha", 2, 3, 50),
                   player(2, "Charlie", 2, 3, 70), player(3, "Delta", 2, 1, 60)};
  input.players[3].commander = true;
  input.localIndex = 1;

  const swf::EndOfRound r = app::buildEndOfRound(summary, input);
  CHECK_EQ(r.winner, 2);
  CHECK_EQ(r.victoryType, 3);

  const auto& top = r.topPlayers[0];
  CHECK_EQ(top.name, std::string("Alpha"));
  CHECK_EQ(top.team, std::string("US"));
  CHECK_EQ(top.rank, 4);
  CHECK(top.isLocalPlayer);
  CHECK_EQ(top.teamScore, 12);
  CHECK_EQ(top.skillScore, 30);
  // The first of a tie wins (strictly longer): kit 3 over kit 4.
  CHECK_EQ(top.favouriteKit, 3);
  CHECK_EQ(top.favouriteVehicle, 2);
  CHECK_EQ(top.kits.size(), std::size_t{3});
  CHECK_EQ(top.accuracy, 25.0f);
  // A rank of -1 is 0 by name.
  CHECK_EQ(r.topPlayers[1].rank, 0);
  CHECK(r.topPlayers[2].name.empty());

  CHECK_EQ(r.teams[0].name, std::string("MEC"));
  CHECK_EQ(r.teams[0].players.size(), std::size_t{1});
  const auto& us = r.teams[1].players;
  CHECK_EQ(us.size(), std::size_t{3});
  // By score, Delta's from the block.
  CHECK_EQ(us[0].name, std::string("Delta"));
  CHECK_EQ(us[1].name, std::string("Charlie"));
  CHECK_EQ(us[2].name, std::string("Alpha"));
  CHECK_EQ(us[0].score, 90);
  CHECK_EQ(us[0].kills, 7);
  CHECK_EQ(us[0].deaths, 2);
  CHECK_EQ(us[0].teamScore, 11);
  CHECK_EQ(us[0].cmdScore, 3);
  CHECK_EQ(r.ticketHistory.size(), std::size_t{1});
  CHECK_EQ(r.ticketHistory[0].tickets[1], 120);
  // The raw rank here, -1 kept.
  CHECK_EQ(us[1].rank, -1);
  CHECK(us[1].isSquadMate);
  CHECK(!us[0].isSquadMate);
  CHECK(us[0].isCommander);
  CHECK(us[2].isLocalPlayer);
  CHECK(us[2].isSquadMate);

  // `ts` alone: a score with no winner's name.
  CHECK_EQ(r.awards[0].score, 99);
  CHECK(r.awards[0].name.empty());
  // No squad leader known: no best squad.
  CHECK(r.teams[1].bestSquadName.empty());
}

void testAwardsAndBestSquad() {
  net::bf2::EndOfRoundInfo summary;
  summary.stats = {{"rev", "6"}, {"REVN", "Alpha"}, {"drs", "3"}, {"drsn", "Bravo"},
                   {"sk3", "40"}, {"skn3", "Charlie"}, {"sv0", "12"}, {"svn0", "Alpha"}};
  app::EndOfRoundInput input;
  input.teamNames = {"MEC", "US"};
  // Squad 3 sums 50 + 70 = 120 over squad 1's 60 (+ 5 for Echo's 65 total
  // in squad 2 on the other team).
  input.players = {player(0, "Bravo", 1, 2, 5), player(1, "Alpha", 2, 3, 50),
                   player(2, "Charlie", 2, 3, 70), player(3, "Delta", 2, 1, 60),
                   player(4, "Echo", 1, 2, 60)};
  input.localIndex = 1;
  input.squadNames[1][3] = "Charlie";
  input.squadNames[0][2] = "Bravo";
  input.squadLeaders = {1, 3};  // Alpha leads 3, Delta leads 1; team 1's squad has none

  const swf::EndOfRound r = app::buildEndOfRound(summary, input);
  // revive is award 7, driver 10.
  CHECK_EQ(r.awards[7].name, std::string("Alpha"));
  CHECK_EQ(r.awards[7].score, 6);
  CHECK_EQ(r.awards[7].rank, 4);
  CHECK(r.awards[7].isLocalPlayer);
  CHECK_EQ(r.awards[10].name, std::string("Bravo"));
  CHECK(!r.awards[10].isLocalPlayer);
  CHECK_EQ(r.kitLeaders[3].name, std::string("Charlie"));
  CHECK_EQ(r.kitLeaders[3].score, 40);
  CHECK_EQ(r.kitLeaders[3].rank, 0);  // a rank of -1 by name is 0
  CHECK_EQ(r.vehicleLeaders[0].score, 12);

  const auto& us = r.teams[1];
  CHECK_EQ(us.bestSquadName, std::string("Charlie"));
  CHECK_EQ(us.bestSquadScore, 120);
  CHECK_EQ(us.squadLeader.name, std::string("Alpha"));
  CHECK_EQ(us.squadLeader.score, 50);
  CHECK_EQ(us.squadMembers.size(), std::size_t{1});
  CHECK_EQ(us.squadMembers[0].name, std::string("Charlie"));
  // A squad without a leader is no best squad.
  CHECK(r.teams[0].bestSquadName.empty());
}

}  // namespace

TEST_MAIN({
  testRecord();
  testAwardsAndBestSquad();
})
