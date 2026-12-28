#include "obf2/app/end_of_round.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace obf2::app {
namespace {

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

}  // namespace

swf::EndOfRound buildEndOfRound(const net::bf2::EndOfRoundInfo& summary, const EndOfRoundInput& input) {
  swf::EndOfRound info;
  // The winner and the victory type are the score manager's, low byte each
  // (0x4994c0 → `getWinner` +0x18, `getVictoryType` +0x24), which
  // `EndOfRoundEvent::executeClient` set.
  info.winner = input.winner & 0xff;
  info.victoryType = input.victoryType & 0xff;

  // The block's score rows land in the players' score data before anything
  // reads them (`EndOfRoundInfo::setFromDataBlock`: kills +0x14, skill +0x08,
  // deaths +0x10, score +0x00, teamwork +0x04, commander +0x0c, in that wire
  // order); a row whose player we do not know is dropped.
  std::vector<hud::ScoreboardPlayer> players = input.players;
  for (const auto& row : summary.players) {
    for (auto& p : players) {
      if (p.index != row.player) continue;
      hud::PlayerScore score = p.score.value_or(hud::PlayerScore{});
      score.kills = row.scores[0];
      score.skill = row.scores[1];
      score.deaths = row.scores[2];
      score.score = row.scores[3];
      score.teamwork = row.scores[4];
      score.commander = row.scores[5];
      p.score = score;
    }
  }
  for (const auto& round : summary.history) {
    info.ticketHistory.push_back({round.map, {round.teams[0].tickets, round.teams[1].tickets}});
  }

  const hud::ScoreboardPlayer* local = nullptr;
  for (const auto& p : players) {
    if (p.index == input.localIndex) local = &p;
  }
  // `rankOfPlayerNamed` (0x488160): an empty or unknown name, or a rank of -1, is 0.
  const auto rankOf = [&](const std::string& name) {
    if (name.empty()) return 0;
    for (const auto& p : players) {
      if (p.name == name) return p.score && p.score->rank != -1 ? p.score->rank : 0;
    }
    return 0;
  };
  const auto named = [&](swf::EndOfRound::Scorer& scorer, const std::string& name) {
    scorer.name = name;
    scorer.rank = rankOf(name);
    scorer.isLocalPlayer = local != nullptr && !name.empty() && local->name == name;
  };

  // The summary's text: keys without regard to case, an unknown key's value
  // used up. Times per kit and vehicle for players 0..8, types 0..6; only the
  // three top players' are read back (the rest of 0x4994c0's 9 × 7 tables).
  int kitTimes[9][7] = {};
  int vehicleTimes[9][7] = {};
  for (const auto& [rawKey, value] : summary.stats) {
    const std::string key = lower(rawKey);
    const int number = std::atoi(value.c_str());
    // np<i> tsp<i> ssp<i> csp<i> bfp<i> bhp<i>, i = 0..2.
    if (key.size() >= 3 && key.back() >= '0' && key.back() <= '2') {
      const int i = key.back() - '0';
      const std::string field = key.substr(0, key.size() - 1);
      auto& top = info.topPlayers[static_cast<std::size_t>(i)];
      if (field == "np") {
        top.name = value;
        top.rank = rankOf(value);
        top.isLocalPlayer = local != nullptr && local->name == value;  // `isLocalPlayerName` 0x4881a0
        continue;
      }
      if (field == "tsp") { top.teamScore = number; continue; }
      if (field == "ssp") { top.skillScore = number; continue; }
      if (field == "csp") { top.cmdScore = number; continue; }
      if (field == "bfp") { top.bulletsFired = number; continue; }
      if (field == "bhp") { top.bulletsHit = number; continue; }
    }
    // tk<k>p<p> and tv<v>p<p>, k/v and p single digits.
    int type = 0, player = 0;
    char kind = 0;
    char tail = 0;
    if (std::sscanf(key.c_str(), "t%c%dp%d%c", &kind, &type, &player, &tail) == 3 &&
        (kind == 'k' || kind == 'v') && type >= 0 && type < 7 && player >= 0 && player < 9 &&
        key == std::string("t") + kind + std::to_string(type) + "p" + std::to_string(player)) {
      (kind == 'k' ? kitTimes : vehicleTimes)[player][type] = number;
    }
    // The eleven awards: `<stat>` the score, `<stat>n` the winner's name.
    bool taken = false;
    for (std::size_t a = 0; a < swf::kEndOfRoundAwardStats.size() && !taken; ++a) {
      const std::string stat = swf::kEndOfRoundAwardStats[a];
      if (key == stat) {
        info.awards[a].score = number;
        taken = true;
      } else if (key == stat + "n") {
        named(info.awards[a], value);
        taken = true;
      }
    }
    if (taken) continue;
    // A kit's and a vehicle type's high scorer: sk<k>/skn<k>, sv<v>/svn<v>, 0..6.
    if ((key.size() == 3 || key.size() == 4) && key[0] == 's' && (key[1] == 'k' || key[1] == 'v') &&
        key.back() >= '0' && key.back() <= '6' && (key.size() == 3 || key[2] == 'n')) {
      auto& leader = (key[1] == 'k' ? info.kitLeaders : info.vehicleLeaders)[static_cast<std::size_t>(key.back() - '0')];
      if (key.size() == 3) {
        leader.score = number;
      } else {
        named(leader, value);
      }
    }
  }

  // 0x49b399..0x49b4ef: the favourite kit and vehicle (strictly longer wins, so
  // the first of a tie) and the accuracy of every named top player.
  for (int p = 0; p < 3; ++p) {
    auto& top = info.topPlayers[static_cast<std::size_t>(p)];
    if (top.name.empty()) continue;
    int kitTime = 0, vehicleTime = 0;
    for (int t = 0; t < 7; ++t) {
      if (kitTimes[p][t]) {
        if (kitTimes[p][t] > kitTime) {
          top.favouriteKit = t;
          kitTime = kitTimes[p][t];
        }
        top.kits.push_back(t);
      }
      if (vehicleTimes[p][t] && vehicleTimes[p][t] > vehicleTime) {
        top.favouriteVehicle = t;
        vehicleTime = vehicleTimes[p][t];
      }
    }
    const float inverse = top.bulletsFired ? 1.0f / static_cast<float>(top.bulletsFired) : 0.0f;
    top.accuracy = static_cast<float>(top.bulletsHit) * inverse * 100.0f;
  }

  // 0x49b565..0x49bbcd: the two teams, their players by score
  // (`getPlayersSortedByScore`; the order of a tie is not read — ours keeps the
  // list's order).
  std::vector<const hud::ScoreboardPlayer*> sorted;
  for (const auto& p : players) sorted.push_back(&p);
  std::stable_sort(sorted.begin(), sorted.end(), [](const auto* a, const auto* b) {
    return (a->score ? a->score->score : 0) > (b->score ? b->score->score : 0);
  });
  for (int i = 0; i < 2; ++i) {
    auto& team = info.teams[static_cast<std::size_t>(i)];
    team.name = input.teamNames[static_cast<std::size_t>(i)];
    team.roundsWon = input.roundsWon[static_cast<std::size_t>(i)];
    for (const auto* p : sorted) {
      if (p->team - 1 != i) continue;
      swf::EndOfRound::Player row;
      row.name = p->name;
      if (p->score) {
        row.rank = p->score->rank;
        row.kills = p->score->kills;
        row.deaths = p->score->deaths;
        row.score = p->score->score;
        row.teamScore = p->score->teamwork;
        row.cmdScore = p->score->commander;
      }
      for (auto& top : info.topPlayers) {
        if (row.name == top.name) top.team = team.name;
      }
      row.isSquadMate = p->squad != 0 && local != nullptr && p->squad == local->squad &&
                        p->team == local->team;
      row.isCommander = p->commander;
      row.isLocalPlayer = local != nullptr && p == local;
      team.players.push_back(std::move(row));
    }
    // 0x49b85f..0x49bb4e: the best squad — the highest summed score over the
    // squads in id order from a floor of -10000, strictly greater, so the lowest
    // id wins a tie; then its leader and its other members in score order.
    std::map<int, int> squadScores;
    for (const auto* p : sorted) {
      if (p->team - 1 != i || p->squad == 0) continue;
      squadScores[p->squad] += p->score ? p->score->score : 0;
    }
    int bestSquad = 0;
    int bestScore = -10000;
    for (const auto& [squad, sum] : squadScores) {
      if (sum > bestScore) {
        bestSquad = squad;
        bestScore = sum;
      }
    }
    const hud::ScoreboardPlayer* leader = nullptr;
    for (const auto* p : sorted) {
      if (p->team - 1 == i && p->squad == bestSquad &&
          std::find(input.squadLeaders.begin(), input.squadLeaders.end(), p->index) != input.squadLeaders.end()) {
        leader = p;
      }
    }
    const std::string squadName = bestSquad > 0 && bestSquad < 10
                                       ? input.squadNames[static_cast<std::size_t>(i)][static_cast<std::size_t>(bestSquad)]
                                       : std::string();
    // Without a leader or a squad the team keeps no best squad (the leader is
    // tested first, then the squad's info).
    if (bestSquad != 0 && leader != nullptr && !squadName.empty()) {
      team.bestSquadName = squadName;
      team.bestSquadScore = bestScore;
      const auto scorer = [&](const hud::ScoreboardPlayer& p) {
        swf::EndOfRound::Scorer s;
        named(s, p.name);
        s.score = p.score ? p.score->score : 0;
        return s;
      };
      team.squadLeader = scorer(*leader);
      for (const auto* p : sorted) {
        if (p->team - 1 != i || p->squad != bestSquad || p == leader) continue;
        team.squadMembers.push_back(scorer(*p));
      }
    }
  }
  return info;
}

}  // namespace obf2::app
