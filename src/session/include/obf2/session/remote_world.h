#pragma once
// The live link to a real BF2 server: the handshake, the world it keeps and the
// stream of our own actions.
//
// It was `RemoteWorld` in `src/app/main.cpp`, where it had grown to 1382 lines of
// the entry point (CLAUDE.md, rule 11). It does not live under `net/` the way the
// plan there says, and for a plain reason: it needs `obf2::server` for the
// soldier's physics, and `obf2_server` already links `obf2_net`, so putting it
// there would close a cycle. It sits above all of them instead.
// What of the server's conversation this session reads, acts on, or still only
// walks past is listed item by item in docs/todo/network.md — the map to keep
// current whenever something here changes.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "obf2/core/math.h"
#include "obf2/core/path.h"
#include "obf2/core/platform.h"
#include "obf2/engine/console.h"
#include "obf2/engine/settings.h"
#include "obf2/game/object_mesh.h"
#include "obf2/game/object_template.h"
#include "obf2/game/scene.h"
#include "obf2/game/template_numbers.h"
#include "obf2/game/weapon_recoil.h"
#include "obf2/level/gameplay.h"
#include "obf2/level/level.h"
#include "obf2/net/bf2_events.h"
#include "obf2/net/bf2_join.h"
#include "obf2/net/bf2_link.h"
#include "obf2/net/bf2_protocol.h"
#include "obf2/net/bf2_world.h"
#include "obf2/net/chat_string.h"
#include "obf2/net/end_of_round.h"
#include "obf2/net/md5.h"
#include "obf2/net/udp.h"
#include "obf2/server/collision_objects.h"
#include "obf2/server/materials.h"
#include "obf2/server/collision_world.h"
#include "obf2/server/physics.h"
#include "obf2/server/soldier_move.h"
#include "obf2/server/soldier_pose.h"
#include "obf2/server/soldier_look.h"
#include "obf2/server/soldier_sprint.h"
#include "obf2/vfs/filesystem.h"

namespace obf2::session {

// What the session takes from the command line. It used to read the whole `Args`
// of `main.cpp`; these ten fields are all of it that ever mattered.
struct Settings {
  std::string connectTo;
  std::string connectPassword;
  std::string playerName;
  std::int32_t profileId = 0;
  std::function<std::optional<net::bf2::ChallengeResponse>(std::string_view)> answerChallenge;
  std::filesystem::path modDir;
  std::string recordTo;      // --record: where to write the captured traffic
  int ordinal = -1;          // --ordinal: which fingerprint of the archive list
  bool blockReady = false;
  bool skipContent = false;
  bool skipDatabase = false;
  bool startSimulation = false;
  // --trace-own-state: every controlled-object state of our soldier, with the
  // physics node's fields it carries and our prediction of the same tick.
  bool traceOwnState = false;
};

struct KnownObject {
  std::string name;
  obf2::Vec3f position;
};

// Why an object is or is not drawn. It belongs to the geometry rather than to
// the network, so it lives with the mesh assembly (`obf2/game/object_mesh.h`);
// the session only reports what it is told.
using game::DrawStage;
using game::drawStageName;

struct ContentHashes {
  std::array<std::byte, 16> misc{};
  std::array<std::byte, 16> archives{};
  std::array<std::byte, 16> level{};
};
std::vector<KnownObject> buildKnownObjects(FileSystem& files, const std::string& levelName,
                                          std::string* error,
                                          const std::optional<level::GameplayObjects>* selected = nullptr);
// The named object standing at a point, if one does within `tolerance` metres.
const KnownObject* nearestKnown(const std::vector<KnownObject>& known, const Vec3f& at,
                                float tolerance = 2.0f);
std::optional<ContentHashes> contentHashes(FileSystem& files, const std::string& levelName,
                                           int ordinal);
game::Registry buildRegistry(FileSystem& files);


// The link to a real BF2 server, living together with the window: one and the same
// connection first carries the handshake through and then runs in the frame loop.
// That is what the original does too — a session does not end at the server
// accepting us.
struct RemoteWorld {
  RemoteWorld(Settings a, FileSystem& f) : args(std::move(a)), files(f) {
    world.setOwnName(args.playerName);
    world.setSeatRotationLayout([this](std::uint16_t id)
        -> std::optional<net::bf2::WorldView::SeatRotationLayout> {
      const auto seat = vehicleSeatOf(id);
      const auto parent = seat ? seat->parent : id;
      const auto root = world.objects().find(parent);
      const auto* name = root == world.objects().end()
          ? nullptr : templateNumbers.nameOf(root->second.templateId);
      if (!name) return std::nullopt;
      const auto key = *name + "#" + std::to_string(id - parent);
      auto [entry, added] = turretBundleCounts.try_emplace(key);
      if (added) {
        auto& layout = entry->second;
        layout.root = parent;
        bool other = false;
        for (const auto& member : game::vehicleDescriptorMembers(registry, *name, id - parent)) {
          using Kind = net::bf2::DescriptorMember::Kind;
          net::bf2::DescriptorMember wire;
          wire.kind = member.kind == game::DescriptorMember::Kind::Engine ? Kind::Engine
              : member.kind == game::DescriptorMember::Kind::Spring ? Kind::Spring : Kind::Rotational;
          wire.gearBits = member.gearBits;
          wire.engineField100 = member.engineField100;
          wire.engineBlock400 = member.engineBlock400;
          wire.springExtra = member.springExtra;
          if (wire.kind == Kind::Rotational) ++layout.bundles;
          else other = true;
          layout.members.push_back(wire);
        }
        // Only rotational members: the old count path reads the same bits.
        if (!other) layout.members.clear();
      }
      if (!entry->second.bundles) return std::nullopt;
      auto layout = entry->second;
      layout.root = parent;
      return layout;
    });
    world.setVehicleArmor([this](std::uint32_t id) -> std::optional<net::bf2::VehicleArmor> {
      const auto* name = templateNumbers.nameOf(id);
      const auto* object = name ? registry.find(*name) : nullptr;
      if (!object || object->className != "PlayerControlObject") return std::nullopt;
      const auto* armor = object->component("armor");
      if (!armor) return std::nullopt;
      const auto value = [&](const char* key) {
        const auto found = armor->properties.find(key);
        return found == armor->properties.end() || found->second.empty() ? 0 :
            found->second.back().asInt(0).value_or(0);
      };
      return net::bf2::VehicleArmor{value("maxhitpoints"), value("wreckhitpoints"),
          object->number("hasMobilePhysics").value_or(1.0f) != 0};
    });
    {
      obf2::engine::Console console;
      obf2::engine::Settings profile;
      profile.bind(console);
      const std::string documents = obf2::userDocumentsDirectory();
      const std::string read =
          documents.empty() ? std::string()
                            : obf2::engine::loadDefaultProfile(
                                  documents + "/Battlefield 2/Profiles", console);
      if (!read.empty() && profile.general.connectionType > 0) {
        connectionType = static_cast<std::uint32_t>(profile.general.connectionType);
        std::printf("  profile %s: connection type %u\n", read.c_str(), connectionType);
      } else {
        std::printf("  no profile: connection type %u (broadband)\n", connectionType);
      }
    }
    if (!args.recordTo.empty()) {
      recording = std::fopen(args.recordTo.c_str(), "wb");
      if (recording == nullptr) {
        std::printf("  could not write the capture into %s\n", args.recordTo.c_str());
      }
    }
  }
  ~RemoteWorld() {
    if (recording != nullptr) std::fclose(recording);
  }
  // Whether a template's geometry assembles, for the report. It is the caller's,
  // because answering needs the mesh loaders and the flags they read
  // (`--geometry`, `--lod`), which belong to the application.
  std::function<DrawStage(const std::string&)> drawabilityOf;
  std::function<void(const std::string&, const std::string&, int)> mapAnnounced;
  RemoteWorld(const RemoteWorld&) = delete;
  RemoteWorld& operator=(const RemoteWorld&) = delete;

  // Where to write the captured traffic (--record). Empty means we do not write.
  std::FILE* recording = nullptr;

  // By value, not by reference: the session outlives the block that built the
  // settings, and a reference there is the first of the rakes in CLAUDE.md.
  Settings args;
  obf2::FileSystem& files;
  std::unique_ptr<obf2::net::UdpSocket> socket;
  std::uint8_t id = 0;


  // After that we keep the link up: the server sends pings, and without an answer
  // it will disconnect us. At the same time we count what actually arrives.

  // The level comes from the server, as in the original: it sends it as a data
  // block of type 5 right after registration. Then we watch which of the received
  // objects reach the screen — the server gives a number and a position, the
  // position gives the template's name, and then the same path as in the game.
  std::vector<KnownObject> known;
  std::map<std::uint16_t, obf2::Vec3f> objects;  // id -> where it stands
  obf2::game::Registry registry;
  obf2::game::TemplateNumbers templateNumbers;
  std::map<std::string, DrawStage> checked;
  std::map<DrawStage, int> stageCounts;
  obf2::net::bf2::DataBlockAssembler blocks;
  bool levelReady = false;
  bool serverDisconnected = false;
  std::chrono::steady_clock::time_point lastKeepAlive = std::chrono::steady_clock::now();

  // The join sequence lives separately and has a test of its own: every rule about
  // pauses, waiting for the load and stopping at the spawn screen is there
  // (`obf2/net/bf2_join.h`). Only assembling the packets is left here.
  obf2::net::bf2::JoinSequence join;
  std::string levelName;
  int blockOrdinal = 0;
  bool receivedContentOrdinal = false;
  std::string failure;
  std::chrono::steady_clock::time_point lastPacketAt = std::chrono::steady_clock::now();
  int pings = 0, dataPackets = 0, other = 0, challenges = 0;
  int eventCount = 0, objectCount = 0;
  // When the first packet arrived, so the report can give a rate rather than a
  // count. The server's send rate is the connection type's own number
  // (`g_connectionTypes` column +4, 20 a second for type 5 — Linux server
  // `GameServer::setConnectionType` 0x45f5c0), and a count alone cannot be held
  // against it.
  float firstPacketMs = 0.0f;
  float lastPacketMs = 0.0f;
  // The stream as the server actually paces it: the gap in **its** ticks between
  // the packets we receive, because that is what the ghost samples are stamped
  // with (ghost_track.h).
  std::uint32_t previousPacketTick = 0;
  int packetGapSum = 0, packetGaps = 0, packetGapMax = 0;
  // The level's GLSWorldSizeX, which the server packs group positions with; set
  // once the level is known (2048 is the engine's default).
  float spawnWorldSize = 2048.0f;
  int ghostPackets = 0, ghostRecords = 0;
  int ghostFlagSet = 0, ghostFlagClear = 0, ghostUnparsed = 0;
  // When `NEDatabaseComplete` went out, for the stall report in the packet loop.
  std::optional<std::chrono::steady_clock::time_point> databaseSentAt;
  bool ghostStallReported = false;
  int ghostControlled = 0;
  int controlStates = 0;
  std::set<std::uint16_t> ghostObjects;
  std::set<std::uint32_t> seenBlocks;
  bool allowExternalViews = false;
  std::optional<net::bf2::ServerMatchOptions> serverMatchOptions;
  std::optional<unsigned> voiceSession;
  std::optional<net::bf2::Vote> mapVote, kickVote;
  // The players whose voice we do not play (the scoreboard's manage page,
  // column 4), by id with the name he had: kept across rounds, and a player id
  // the server hands to someone new does not carry the mute over.
  std::map<std::uint32_t, std::string> mutedPlayers;
  bool muted(std::uint32_t player) const {
    const auto found = mutedPlayers.find(player);
    if (found == mutedPlayers.end()) return false;
    const auto present = world.players().find(player);
    return present != world.players().end() && present->second.name == found->second;
  }
  // Column 4's click: mute him, or unmute him. Returns whether he is now muted.
  // We stop playing his voice, and tell the server so: `VoipPlayerMuteEvent`
  // (38), docs/functions/voip-mute.md.
  bool toggleMute(std::uint32_t player) {
    const auto present = world.players().find(player);
    const int own = world.ownPlayer();
    if (present == world.players().end() || static_cast<int>(player) == own || player > 255) return false;
    const bool mute = !muted(player);
    if (mute) {
      mutedPlayers[player] = present->second.name;
    } else {
      mutedPlayers.erase(player);
    }
    if (socket && own >= 0 && own <= 255) {
      net::bf2::EventBits event;
      event.put(38, net::bf2::kEventTypeBits).put(mute, 1).put(static_cast<unsigned>(own), 8).put(player, 8);
      link.queue(std::move(event));
    }
    return mute;
  }
  std::chrono::steady_clock::time_point lastVoteIssued{};
  std::array<std::array<unsigned, 7>, 2> chosenUnlocks{};
  void receiveVote(const net::bf2::Vote& vote);
  std::string manageVote(std::string_view command);
  // A click on the scoreboard's kick-vote column (7 or 8) of this player's row.
  std::string scoreboardKick(std::uint32_t player, int column);
  std::size_t dataBytes = 0;
  bool answered = false;
  bool sentConnectionType = false;
  obf2::net::bf2::Link link;
  int droppedDuplicates = 0;
  std::chrono::steady_clock::time_point connectedAt{};
  std::chrono::steady_clock::time_point lastDataSentAt{};
  bool sentClientInfo = false;
  // Connection type 5 is the profile's broadband row (`GeneralSettings`).
  static constexpr std::uint32_t kBroadbandConnectionType = 5;
  // What `ConnectionTypeEvent` sends: the player's profile's connection type
  // (`GeneralSettings.setConnectionType`, as the original sends it), or broadband
  // when no profile is found (no BF2 documents folder on this machine). Which
  // row the original falls back to without a profile is not read.
  std::uint32_t connectionType = kBroadbandConnectionType;

  void replyToPing(const obf2::net::bf2::Incoming& packet) {
    if (!packet.pingTime) return;
    if (packet.extended) link.acceptPing(*packet.extended, packet.pingHaveSent);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - connectedAt);
    socket->send(obf2::net::bf2::writePingResponse(
        id, link.pingHeader(), *packet.pingTime, static_cast<std::uint32_t>(elapsed.count())));
    ++pings;
  }

  void sendClientInfoIfReady() {
    namespace bf2 = obf2::net::bf2;
    if (!answered || sentClientInfo || !seenBlocks.contains(bf2::kServerInfoBlock)) return;

    bf2::ClientInfo info;
    info.name = args.playerName;
    info.nameHash = bf2::clientInfoNameHash(info.name);
    info.profileId = args.profileId;
    const auto blob = bf2::buildClientInfo(info);
    const std::span<const std::byte> bytes(blob);
    // The Windows trace's block 0 uses chunks of at most 63 bytes.
    constexpr std::size_t kChunkSize = 63;
    link.queue(bf2::dataBlockHeaderEvent(bf2::kClientInfoBlock,
                                         static_cast<std::uint32_t>(bytes.size())));
    for (std::size_t at = 0; at < bytes.size(); at += kChunkSize) {
      link.queue(bf2::dataBlockChunkEvent(bytes.subspan(at, std::min(bytes.size() - at, kChunkSize))));
    }
    sentClientInfo = true;
    std::printf("  ClientInfo sent: %zu bytes\n", bytes.size());
  }

  // The player pressed DONE and pointed at a flag. We deliberately do not know the
  // group's number yet: the groups arrive as events after the level loads, while
  // the button can be pressed earlier. So we remember the **position** and pick the
  // number at the moment of sending — when the list certainly exists.
  void askSpawn(int team, int kit, float worldX, float worldZ, float worldSize) {
    if (endOfRound) return;
    chosenX = worldX;
    chosenZ = worldZ;
    chosenWorld = worldSize;
    havePoint = true;
    join.ask(obf2::net::bf2::JoinChoice{team, kit, 0});
  }

  // The same, but with the group's number given directly. This is for a headless
  // run: there is no spawn screen there, and the number comes from the command line.
  void askSpawnGroup(int team, int kit, int group) {
    if (endOfRound) return;
    havePoint = false;
    directGroup = group;
    join.ask(obf2::net::bf2::JoinChoice{team, kit, group});
  }

  // The group's number for the chosen position. Zero means no position was chosen
  // or the server has not yet told us about its groups.
  std::uint16_t chosenGroupId(float* away = nullptr) const {
    if (!havePoint) return static_cast<std::uint16_t>(directGroup);
    // Our own groups only: another team's the server simply ignores, and the player does not spawn.
    return obf2::net::bf2::nearestSpawnGroup(world.spawnGroups(), chosenX, chosenZ, chosenWorld,
                                             away, world.ownTeam());
  }

  int directGroup = 0;

  // Whether the spawn group we asked for still takes us: it exists, it is active
  // and it is our team's — the test `BF2HudManager::update` makes before it
  // counts down to reopening the spawn screen after a death (OpenBF2
  // BF2HudManagerUpdate.cpp: `!group || !getActive || getTeam != player team`).
  bool chosenGroupValid() const {
    const std::uint16_t id = chosenGroupId();
    if (id == 0) return false;
    for (const auto& group : world.spawnGroups()) {
      if (group.id != id) continue;
      return group.active && static_cast<int>(group.team) == world.ownTeam();
    }
    return false;
  }

  // `ClientGameLogic::selectSpawnGroup(player, 0)` (OpenBF2: PostRemote 6 with the
  // group): the HUD's own reopening of the spawn screen takes the choice back.
  void clearSpawnGroup() {
    link.queue(obf2::net::bf2::postRemoteEvent(obf2::net::bf2::kNetworkCategory,
                                               obf2::net::bf2::kNetSelectSpawnGroup, 0));
    std::printf("  [%6.2f s] spawn group taken back (0)\n", elapsed());
  }

  // Ticks counted for the `actions:` report only.
  std::uint64_t actionReportTicks = 0;

  // The round as the server tells it. `gameStatus` is the game logic's status
  // (category 0, event 1: 1 playing, 3 pre-game, 2 end of game — `GameStatus`,
  // python/bf2/__init__.py); -1 until it comes. `beginRoundState` is the last
  // `BeginRoundEvent`'s (0 not begun, 1 waiting for players, 2 countdown, 3 on).
  int gameStatus = -1;
  int beginRoundState = -1;
  std::uint32_t beginRoundNextTick = 0;
  // How many round resets the server made while we were connected (`NEReset`).
  int roundResets = 0;
  // How many times the server cleared our spawn group and asked us to choose
  // again (its `NESelectSpawnGroup`, see the event handling). The application
  // reopens the spawn screen's choice when it grows.
  int spawnRefusals = 0;
  int detonationsLogged = 0;  // projectiles' detonations said in the log
  // HUD events the server sent that nothing acts on: the kinds seen, and how many.
  std::set<std::uint32_t> unhandledHud;
  int unhandledHudCount = 0;
  // Packets whose event walk broke off, and the types it broke on.
  std::set<std::uint32_t> brokenEventTypes;
  int brokenWalks = 0;
  // When the last packet with the ghost flag set came.
  std::optional<std::chrono::steady_clock::time_point> lastGhostAt;

  // A seat of a vehicle: the vehicle's root object and the seat's template, by
  // the consecutive ids `NetworkManager::analyseObject` gives a control-object
  // tree (vehicleSeatOf).
  struct VehicleSeat {
    std::uint16_t parent;
    std::string_view templateName;
  };
  std::optional<VehicleSeat> vehicleSeatOf(std::uint16_t id) const;
  mutable std::map<std::uint32_t, std::vector<std::string>> vehicleSeats;

  // The game mode and the size the server plays — which `GamePlayObjects.con`
  // its spawners come from (`gamemodes/<mode>/<size>`).
  std::string serverGameMode;
  bool commanderEnabled = false;
  bool commanderOffer = false;
  std::optional<Vec3f> commanderViewTarget;
  struct CommanderEffect {
    net::bf2::CommanderTool tool;
    Vec3f position;
    std::uint32_t expires;
    // The tick the event arrived on: the map's UAV circle counts its time
    // from here (BF2.exe 0x77a0d0 zeroes +0xaac).
    std::uint32_t start = 0;
  };
  struct PendingSupport {
    net::bf2::SquadOrder request;
    Vec3f position;
    std::uint32_t expires;
  };
  std::vector<CommanderEffect> commanderEffects;
  // The map node's timed marks on objects: the +0x9fc list, adder BF2.exe
  // 0x781ff0 (docs/functions/hud-map.md, "Spot kinds"). An object holds one
  // mark: the adder returns when the id is already listed. The flash timer
  // counts down first, then the duration (0x77a900); the mark goes when both
  // are spent. Kind 0 and 3 (spot reports) stay in `WorldView::visibleSpots`.
  //   kind 1  a teammate's radio message (HUD event 60, posted by 0x440c00)
  //   kind 2  an enemy under the UAV's sweeping beam (0x782710)
  //   kind 4  a specialist call (HUD events 46..50, 0x782990 and 0x783440)
  struct MapMark {
    std::uint16_t object = 0;
    int kind = 0;
    std::uint32_t start = 0;  // the game tick it was added on
    float duration = 0.0f;    // entry +0x14 and +0x1c
    float flash = 0.0f;       // entry +0x18
    std::string texture;      // entry +0x0; empty keeps the object's own icon
  };
  std::vector<MapMark> mapMarks;
  void addMapMark(std::uint16_t object, int kind, float duration, float flash,
                  std::string texture = {});
  const MapMark* mapMarkOf(std::uint16_t object) const;
  // The duration left over its whole, 1 while the flash timer runs: kind 2's
  // alpha (0x77a9a0).
  float mapMarkFade(const MapMark& mark) const;
  void receiveSpecialistCall(const net::bf2::RemoteEvent& event);
  // A voice frame from `player` arrived (app/match_voice.cpp):
  // Player::setIsTalking(true) stamps the time.
  void noteVoice(std::uint32_t player);
  std::map<std::uint32_t, std::uint32_t> lastTalkTick;
  // The map node's own per-frame state (BF2.exe; hud-map.md "Kind 2").
  float mapSpin = 0.0f;       // +0xabc, zeroed by the constructor and by a UAV start
  float mapSpinStep = 0.0f;   // +0xac4, this frame's dt × 4
  struct SatelliteScan {
    float active = 0.0f;      // +0xa84, getSatelliteScanActiveTime when started
    float elapsed = 0.0f;     // +0xa88
    float line = 0.0f;        // +0xa98
    float previous = 0.0f;    // +0xa9c, the last line x a test used
    float reload = 0.0f;      // +0xaa4
    bool on = false;          // +0xa7d
  } satelliteScan;
  // +0x7c (medic/revive), +0x7d (ammo), +0x7e (repair): the local player's
  // own call, until the next map draw.
  bool ownCallMedic = false, ownCallAmmo = false, ownCallRepair = false;
  // One map frame (the node update 0x77b280 and 0x772680, then the soldier and
  // vehicle draws' adds, then 0x785200). `drawnWidth` is +0xb64, nullopt when
  // no map is drawn; `worldSize` is GLSWorldSizeX. Returns how many times
  // `HUD_Satellite_target` was asked for.
  int stepMap(float dt, std::optional<float> drawnWidth, float worldSize);
  std::array<std::uint32_t, 8> commanderReloadUntil{};
  std::optional<float> vehicleDropRemaining;
  std::optional<PendingSupport> pendingSupport;
  bool commanderAssetReady(net::bf2::CommanderTool tool) const;
  void receiveCommanderHud(const net::bf2::RemoteEvent& event);
  void sendSupportReply(const net::bf2::SquadOrder& request, bool accepted);
  std::string commanderRole(net::bf2::CommanderAction action);
  std::string commanderTool(net::bf2::CommanderTool tool, Vec3f position, unsigned squad = 0);
  std::string commanderRespond(unsigned squad, unsigned id, bool accept);
  bool isCommander() const;
  std::optional<Vec3f> commanderTarget(float u, float v) const;
  std::optional<Vec3f> commanderCameraTarget() const;
  std::optional<Vec3f> commanderCameraEye() const;
  std::uint32_t commanderScanUntil = 0;
  void resetCommanderState();
  std::string setCommanderCamera(std::optional<Vec3f> target);
  bool teamSwitchRefused = false;
  std::string serverName;  // block 0's game name (`parseServerInfo`)
  std::vector<std::string> serverWelcome;
  bool votingEnabled = false;
  // Block 0's settings (rounds per map, spawn time, ratios, the co-op bots).
  std::optional<net::bf2::ServerInfoHead::Settings> serverSettings;
  std::string serverHost;
  int serverPort = 0;
  int serverSize = 0;
  std::optional<level::GameplayObjects> roundGameplay;

  // The spawn screen's SUICIDE button (`spawnManager.commitSuicide`). Sent on the
  // next turn of the conversation.
  bool suicideRequested = false;
  void commitSuicide() { suicideRequested = true; }

  // Seconds since the session began, for the log lines whose timing matters
  // (the join's steps, the spawn): the frame count says nothing while loading.
  std::chrono::steady_clock::time_point startedAt = std::chrono::steady_clock::now();
  double elapsed() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt).count();
  }

  std::uint32_t reportedSpawnAt = 0;
  // Our own squad and leader bit as last logged (our player's state, 0x2000).
  int reportedSquad = 0;
  bool reportedLeader = false;

  int kitAsked = -1;
  int kitAskedTeam = 0;
  // The highest unlock level the server gave us for a kit (UnlockEvent 42).
  unsigned availableUnlock(int kit, int team = 0) const {
    if (!team) team = world.ownTeam();
    const auto self = world.players().find(static_cast<std::uint32_t>(world.ownPlayer()));
    if (kit < 0 || kit >= 7 || team < 1 || team > 2 || self == world.players().end() ||
        !self->second.availableUnlocks) return 0;
    return self->second.availableUnlocks->levels[team - 1][kit];
  }
  unsigned selectedUnlock(int kit, int team = 0) const {
    if (!team) team = world.ownTeam();
    if (kit < 0 || kit >= 7 || team < 1 || team > 2) return 0;
    return std::min(chosenUnlocks[team - 1][kit], availableUnlock(kit, team));
  }
  // The kit row's unlock arrow (BF2.exe 0x7a20b0): the next level, back to 0
  // (the standard weapon) past the highest the player has; then the kit is
  // asked for with it, as `[0x99ef80]->vtbl[0x7c](player, kit, level)` does.
  unsigned cycleUnlock(int kit) {
    const int team = world.ownTeam();
    if (kit < 0 || kit >= 7 || team < 1 || team > 2) return 0;
    unsigned next = selectedUnlock(kit, team) + 1;
    if (next > availableUnlock(kit, team)) next = 0;
    chosenUnlocks[team - 1][kit] = next;
    selectKit(kit, team);
    return next;
  }
  void selectKit(int kit, int team = 0) {
    if (kit < 0 || kit >= 7 || endOfRound) return;
    if (!team) team = world.ownTeam();
    int current = -1;
    unsigned level = 0;
    if (const auto self = world.players().find(static_cast<std::uint32_t>(world.ownPlayer()));
        self != world.players().end()) {
      if (self->second.kit && team == self->second.team) {
        current = (self->second.unlockLevel.value_or(0) << 4) | *self->second.kit;
      }
      if (team >= 1 && team <= 2 && self->second.availableUnlocks) {
        level = chosenUnlocks[team - 1][kit];
        if (level > self->second.availableUnlocks->levels[team - 1][kit]) level = 0;
      }
    }
    const int wire = (level << 4) | kit;
    if (wire == current || (team == kitAskedTeam && wire == kitAsked)) return;
    kitAsked = wire;
    kitAskedTeam = team;
    link.queue(net::bf2::postRemoteEvent(net::bf2::kNetworkCategory, net::bf2::kNetSelectKit, wire));
    std::printf("  [%6.2f s] kit %d unlock %u asked for\n", elapsed(), kit, level);
  }

  // `NEStartSimulation` came: the server counts us as running.
  bool simulationStarted = false;

  // The round was reset under us (`ServerGameLogic::reset`, OpenBF2
  // ServerGameLogic.cpp): `Player::reset` cleared our spawn group and our soldier
  // is gone, so the spawn screen is answered again — and nothing of the old life
  // is replayed into the next one.
  void resetRound() {
    endOfRound.reset();
    endOfRoundInfo.reset();
    mapVote.reset();
    kickVote.reset();
    world.clearSpots();
    world.clearSquadTactics();
    chats.clear();
    radioSamples.clear();
    world.resetMotion();
    world.detonations().clear();
    controlledVehicleBaselines = {};
    controlledVehicleTick = 0;
    controlledHullTrack = {};
    std::printf("  round reset: the soldier is gone, the spawn screen is open again\n");
    playerSpawned = false;
    bodyReady = false;
    swim = {};
    bodyTicks = 0;
    ourSoldier = 0;
    infantryObject = 0;
    vehicleDismountPending = false;
    ownCombatFeedback = {};
    world.retainLocalSoldier(0);
    action = {};
    clearInput();
    sent.clear();
    kitAsked = -1;
    spawnSelectionRejected = false;
    resetCommanderState();
    join.reopen();
  }

  // The level's control points (`GamePlayObjects.con` for the server's mode).
  std::vector<obf2::level::ControlPoint> levelControlPoints;

  // A created object that is one of the level's control points. The engine knows
  // it by its template's class (`ControlPoint`); our numbering of the level's own
  // templates is not reversed (template_numbers.h stops at the mod's), so we know
  // it by the place the server created it — the point's `absolutePosition` in the
  // same `GamePlayObjects.con` [CHOSEN, not recovered]. A record read to exactly
  // its length is the check that the guess holds (the report's `control points:`).
  void markIfControlPoint(std::uint16_t id, const obf2::Vec3f& at) {
    for (const auto& point : levelControlPoints) {
      const float dx = point.position.x - at.x, dy = point.position.y - at.y,
                  dz = point.position.z - at.z;
      if (dx * dx + dy * dy + dz * dz > 0.05f * 0.05f) continue;
      world.markControlPoint(id, point.id, point.templateName);
      std::printf("  control point: object %u is %s (level id %d)\n", id,
                  point.templateName.c_str(), point.id);
      return;
    }
  }

  // The server's rotation (block 5), for the size of the map it plays.
  obf2::net::bf2::MapList mapList;
  // The server moved to another map while we played: the application ends its
  // session on this level and opens the next one when `levelReady` is back.
  bool levelChanged = false;
  int mapChanges = 0;
  // The kills the server announced (`KilledByEvent`), for the HUD's kill feed;
  // the application takes them each frame.
  std::vector<obf2::net::bf2::Event::KilledBy> kills;
  std::function<void(const obf2::net::bf2::Event::KilledBy&)> onKill;
  // The player who killed us last (`IPlayer::getTracePlayerId`), for the death
  // camera; empty for a suicide or no killer.
  std::optional<std::uint32_t> tracePlayer;
  // The chat strings the server sent, assembled; the application takes them.
  obf2::net::bf2::ChatAssembler chatStrings;
  std::vector<obf2::net::bf2::ChatString> chats;
  // `ECHudHEControlPointTaken` (64) and `…Lost` (65) as they came: the server's
  // `ControlPoint::setTeam` sends the point's `controlPointId` and the player
  // who took it (+0x178) as eight bytes (OpenBF2 ControlPoint.cpp). The
  // application hands them to the HUD (live_hud.h).
  struct ControlPointHudEvent {
    bool taken = false;   // 64; 65 is lost
    int controlPointId = 0;
    int player = -1;
  };
  std::vector<ControlPointHudEvent> controlPointHudEvents;
  struct RadioMessage {
    std::string name, caption, sample, localSample;
    int localFlags = 0;
  };
  std::vector<RadioMessage> radioMessages;
  std::vector<std::string> radioSamples;
  bool radioLoaded = false;
  // `gamelogic.messages.addHelpMessage <name> <sample>`
  // (Sound/VoiceMessages_Help.con), name in lower case (see helpVoiceName).
  std::vector<std::pair<std::string, std::string>> helpVoices;
  // The help voice-over's file, "" when the name is not listed. The folder is
  // `common/sound/<GSLanguage>/` (0x4edb6c..0x4edc6c: the language setting,
  // Engine::language), and `English` when
  // `<language>/Help_VO/HUD_HELP_BATTLERECORDER_controlsQ.ogg` is missing
  // (the file system's +0x38 at 0x4edc49; English at 0x4edc64). The data has
  // Help_VO for English, French and German only (Common_client.zip).
  std::string helpVoicePath(std::string_view name, const std::string& language);
  void loadRadioMessages();
  void receiveRadio(const net::bf2::RadioCall& call);
  std::string communicate(std::string_view command, Vec3f eye, Vec3f direction,
                          std::optional<Vec3f> selectedPoint = {});
  void noteSquadEvent(const net::bf2::Event& event);
  int killCount = 0;
  // Results belong to the current round. The server controls when it resets.
  std::optional<obf2::net::bf2::Event::EndOfRound> endOfRound;
  // Our own awards and promotions as they arrive (MedalEvent 41, RankEvent 26),
  // for the HUD to show and take: a medal's id and level, or the new rank.
  struct AwardNotice {
    bool rank = false;
    unsigned id = 0, level = 0;
    int newRank = 0;
  };
  std::vector<AwardNotice> awardNotices;
  std::optional<obf2::net::bf2::EndOfRoundInfo> endOfRoundInfo;

  // Mount the level the server named (block 2) and read what the session needs
  // of it. The size is the rotation's entry for that level and mode; the
  // rotation's current entry stands in when the names differ in form.
  void loadServerLevel(const std::string& name, const std::string& mode) {
    const auto same = [](const std::string& a, const std::string& b) {
      if (a.size() != b.size()) return false;
      for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
          return false;
        }
      }
      return true;
    };
    int size = 0;
    const obf2::net::bf2::MapListEntry* entry = nullptr;
    for (const auto& candidate : mapList.entries) {
      if (same(candidate.levelName, name) && same(candidate.gameMode, mode)) entry = &candidate;
    }
    if (entry == nullptr) entry = mapList.currentEntry();
    if (entry != nullptr) size = entry->size;
    std::printf("  the server plays %s, mode %s, size %d%s\n", name.c_str(), mode.c_str(), size,
                entry == nullptr ? " (no rotation entry: size not known)" : "");
    serverGameMode = mode;
    serverSize = size;
    if (mapAnnounced) mapAnnounced(name, mode, size);
    std::string levelError;
    if (!obf2::level::mountLevel(files, args.modDir, name, &levelError)) {
      std::printf("  the level was not mounted: %s\n", levelError.c_str());
      return;
    } else {
      roundGameplay = level::loadGameplayObjects(files, name, normalizeAssetPath(mode), size);
      known = buildKnownObjects(files, name, &levelError, &roundGameplay);
      registry = buildRegistry(files);
      std::printf("  the level was read: known objects %zu\n", known.size());
      // The server's template numbers (obf2/game/template_numbers.h).
      if (const auto listed = files.read("ServerArchives.con")) {
        const std::string text(reinterpret_cast<const char*>(listed->data()),
                               listed->size());
        std::vector<std::vector<std::string>> archives;
        for (const auto& archive : obf2::game::archivesFromCon(text)) {
          archives.push_back(files.archiveEntries(archive));
        }
        templateNumbers = obf2::game::TemplateNumbers::build(files, archives);
        const auto lav = templateNumbers.numberOf("USAPC_LAV25");
        std::printf("  template numbers: %zu, USAPC_LAV25 is %d\n",
                    templateNumbers.size(), lav ? static_cast<int>(*lav) : -1);
        // The width of a soldier's weapon index (0x1000): his
        // template's `inventorySize` (soldier_state.h).
        world.setInventorySize([this](std::uint32_t templateId) {
          const std::string* name = templateNumbers.nameOf(templateId);
          const obf2::game::ObjectTemplate* soldier =
              name != nullptr ? registry.find(*name) : nullptr;
          const auto size =
              soldier != nullptr ? soldier->number("inventorysize") : std::nullopt;
          return size ? static_cast<int>(*size) : -1;
        });
        // A projectile's template, and its armor (projectile_state.h): the
        // client reads the 0x10 field only when the object has an armor
        // component (0x636ac0, +0x3c) — `createComponent Armor` in its tweak.
        world.setTemplateNet([this](std::uint32_t templateId)
                                 -> std::optional<obf2::net::bf2::WorldView::TemplateNet> {
          const std::string* name = templateNumbers.nameOf(templateId);
          const obf2::game::ObjectTemplate* found =
              name != nullptr ? registry.find(*name) : nullptr;
          if (found == nullptr) return std::nullopt;
          obf2::net::bf2::WorldView::TemplateNet net;
          // The class as the file spells it; the interpreter ignores case.
          std::string kind = found->className;
          for (char& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
          net.projectile = kind == "genericprojectile";
          net.soldier = kind == "soldier";
          net.overheadCamera = kind == "overheadcamera";
          if (const obf2::game::Component* armor = found->component("Armor")) {
            obf2::net::bf2::ProjectileArmor range;
            const auto value = [&](const char* key) -> std::optional<float> {
              const auto it = armor->properties.find(key);
              if (it == armor->properties.end() || it->second.empty()) return std::nullopt;
              return it->second.back().asFloat();
            };
            // `0x4f9a10` takes the rounded values (0x636ac0's ROUNDs).
            if (const auto max = value("maxhitpoints")) {
              range.maxHitPoints = static_cast<int>(std::lround(*max));
            }
            if (const auto wreck = value("wreckhitpoints")) {
              range.maxWreckHitPoints = static_cast<int>(std::lround(*wreck));
            }
            net.armor = range;
          }
          return net;
        });
      }
    }
    // The level's control points for the server's mode and size — the same
    // `GamePlayObjects.con` the server ran — to know its objects by.
    {
      const auto& gameplay = roundGameplay;
      levelControlPoints = gameplay ? gameplay->controlPoints
                                    : std::vector<obf2::level::ControlPoint>{};
      std::printf("  the level's control points for %s/%d: %zu%s\n", mode.c_str(), size,
                  levelControlPoints.size(), gameplay ? "" : " (no layout for this mode and size)");
    }
    levelReady = true;
    join.setLevelReady();
    join.setSkipContent(args.skipContent);
    join.setSkipDatabase(args.skipDatabase);
    join.setSkipSimulation(!args.startSimulation);
    levelName = name;
  }

  // A new `MapInfo` while a level is up. The server sends one to a client only
  // as it joins (`clientLoadLevel(id)`) and to everyone when it loads a level
  // (`GameServer::loadPath` → `clientLoadLevel(-1)`), so a second one is always a
  // load — the same map again included. The old level's objects go
  // (`WorldView::leaveLevel`), the soldier with them, and the join starts over
  // from `NELoadComplete` once the application has the new level on the card.
  void leaveLevel(const std::string& next) {
    ++mapChanges;
    std::printf("  [%6.2f s] MAP CHANGE: %s is left%s%s\n", elapsed(), levelName.c_str(),
                next.empty() ? "" : ", next ", next.c_str());
    resetRound();
    world.leaveLevel();
    vehicleSeats.clear();
    roundGameplay.reset();
    levelControlPoints.clear();
    world.setGroundProbe({});  // it held the old level's terrain
    objects.clear();
    known.clear();
    join.restartForLevel();
    databaseSentAt.reset();
    terrain = nullptr;
    collision = nullptr;
    projectileCollision = nullptr;
    collisionLibrary = nullptr;
    levelReady = false;
    levelChanged = true;
  }

  bool havePoint = false;
  float chosenX = 0.0f, chosenZ = 0.0f, chosenWorld = 2048.0f;
  // The action of the current tick: what was sent and what the body moved with.
  obf2::net::bf2::PlayerAction action;
  std::uint32_t actionTick = 0;

  // Prediction of our own movement.
  //
  // The server does not send us our own soldier's position every tick — it only
  // corrects it occasionally (`PlayerControlObjectNetworkable::predict`). Waiting
  // for those corrections makes the movement look like jerks a few tenths of a
  // second apart, with the soldier standing in mid-air between them where the
  // previous one left him. So we compute the movement ourselves — with the same
  // physics as our server — and take the server's corrections as the truth.
  obf2::server::BodyState body;
  obf2::server::SwimState swim;
  obf2::server::TickAccumulator tick;
  bool bodyReady = false;
  int corrections = 0;
  float correctionSum = 0.0f;
  float correctionMax = 0.0f;
  obf2::Vec3f correctionAxis{};
  const obf2::level::Level* terrain = nullptr;
  obf2::server::CollisionWorld* collision = nullptr;
  // The same objects' Projectile lod: what a sound's obstruction ray meets
  // (docs/functions/sound-template.md, "Obstruction ray"). May be null.
  obf2::server::CollisionWorld* projectileCollision = nullptr;
  // Where a created object's collision comes from; nothing is added without it.
  obf2::server::CollisionLibrary* collisionLibrary = nullptr;
  obf2::server::PhysicsConstants physics;
  // The game's materials (materialManagerDefine.con); `physics.materials` points
  // here, so the terrain contact's friction is its cell's.
  obf2::server::MaterialTable materials;

  // The objects the server created that the level's placement does not already
  // hold — a vehicle an ObjectSpawner made — kept in the collision world as long
  // as the server keeps them, at the place their newest update gives.
  struct MovableCollision {
    std::optional<std::uint32_t> handle;            // in `collision`
    std::optional<std::uint32_t> projectileHandle;  // in `projectileCollision`
    obf2::Vec3f position;
    std::optional<std::array<float, 4>> rotation;
  };
  std::map<std::uint16_t, MovableCollision> movableCollision;
  // Networked ids decided to have nothing to add, so they are not asked again.
  std::set<std::uint16_t> noMovableCollision;

  // The template a server object is, by its number — or nothing when ours cannot
  // say. Two rules over `templateNumbers`:
  //   * the level's own templates are numbered after the mod's
  //     (obf2/game/template_numbers.h) and ours only to the mod's end. Counted
  //     past it, ours named Karkand's control points (5720..5723)
  //     `p_a10_fuselage` and `p_a10_hullpart`: a wreck was drawn, and collided,
  //     where the flag stands. The control points we know by place mark where the
  //     level's numbers begin; no number from there on is named;
  //   * a control point is its template's first child — Karkand's `addTemplate
  //     flagpole` (`GamePlayObjects.con`); the point itself has no geometry. Only
  //     the first is taken (each point of Karkand's has one).
  const std::string* objectTemplateName(std::uint16_t id) const {
    const auto& objects = world.objects();
    const auto object = objects.find(id);
    if (object == objects.end() || object->second.templateId == 0) return nullptr;
    if (const auto point = world.controlPoints().find(id); point != world.controlPoints().end()) {
      for (const auto& level : levelControlPoints) {
        if (level.id == point->second.levelId && !level.children.empty()) {
          return &level.children.front();
        }
      }
      return nullptr;
    }
    std::uint32_t levelFrom = UINT32_MAX;
    for (const auto& [pointId, point] : world.controlPoints()) {
      if (const auto created = objects.find(pointId);
          created != objects.end() && created->second.templateId != 0) {
        levelFrom = std::min(levelFrom, created->second.templateId);
      }
    }
    if (object->second.templateId >= levelFrom) return nullptr;
    return templateNumbers.nameOf(object->second.templateId);
  }

  void syncMovableCollision() {
    if (collision == nullptr || collisionLibrary == nullptr) return;
    const auto& objects = world.objects();
    for (auto it = movableCollision.begin(); it != movableCollision.end();) {
      if (objects.count(it->first) == 0) {
        if (it->second.handle) collision->removeMovable(*it->second.handle);
        if (it->second.projectileHandle && projectileCollision)
          projectileCollision->removeMovable(*it->second.projectileHandle);
        it = movableCollision.erase(it);
      }
      else {
        ++it;
      }
    }
    for (auto it = noMovableCollision.begin(); it != noMovableCollision.end();) {
      it = objects.count(*it) == 0 ? noMovableCollision.erase(it) : std::next(it);
    }
    // The control points first: the event loop marks them after this runs, and a
    // point not yet marked would be named by our numbers (`objectTemplateName`).
    for (const auto& [id, object] : objects) {
      if (object.templateId != 0 && object.hasCreationPosition &&
          world.controlPoints().count(id) == 0 && movableCollision.count(id) == 0 &&
          noMovableCollision.count(id) == 0) {
        markIfControlPoint(id, object.createdAt);
      }
    }
    for (const auto& [id, object] : objects) {
      if (object.templateId == 0 || noMovableCollision.count(id) != 0) continue;
      // A soldier meets another soldier by `checkSoldierVsSoldier` (Linux 0x6f4150),
      // not by his mesh.
      if (object.netClass == obf2::net::bf2::GhostClass::Soldier) {
        noMovableCollision.insert(id);
        continue;
      }
      const obf2::Mat4 transform = [&] {
        obf2::Mat4 m = obf2::translation(object.position);
        // The object's own quaternion (0x1 in its update, conjugated: the engine's
        // are row-vector ones — obf2/core/math.h), else the create event's
        // rotation in the level's yaw/pitch/roll form (bf2_events.h).
        if (object.rotation) {
          const auto& r = *object.rotation;
          m = m * obf2::rotationFromQuaternion({-r[0], -r[1], -r[2], r[3]});
        } else if (object.createdRotation) {
          m = m * obf2::rotationYawPitchRoll(object.createdRotation->x, object.createdRotation->y,
                                             object.createdRotation->z);
        }
        return m;
      }();
      const auto found = movableCollision.find(id);
      if (found != movableCollision.end()) {
        const obf2::Vec3f& was = found->second.position;
        if (was.x != object.position.x || was.y != object.position.y ||
            was.z != object.position.z || found->second.rotation != object.rotation) {
          if (found->second.handle) collision->placeMovable(*found->second.handle, transform);
          if (found->second.projectileHandle && projectileCollision)
            projectileCollision->placeMovable(*found->second.projectileHandle, transform);
          found->second.position = object.position;
          found->second.rotation = object.rotation;
        }
        continue;
      }
      const std::string* name = objectTemplateName(id);
      if (name == nullptr) continue;  // not built yet, or a number ours cannot name
      // A placed static the server networks (a destructible fence) is in the grid
      // already, from the level's placement.
      const KnownObject* placed = nearestKnown(known, object.createdAt);
      const auto sameName = [](const std::string& a, const std::string& b) {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                 return std::tolower(static_cast<unsigned char>(x)) ==
                        std::tolower(static_cast<unsigned char>(y));
               });
      };
      if (placed != nullptr && sameName(placed->name, *name)) {
        noMovableCollision.insert(id);
        continue;
      }
      const auto& pieces = collisionLibrary->soldierPieces(*name);
      // Only what has flag 0x100 (`hasCollisionPhysics`): the sound's predicator
      // (collision_objects.h).
      const auto projectilePieces =
          projectileCollision ? obf2::server::collisionPhysicsPieces(collisionLibrary->pieces(
                                    *name, obf2::mesh::ColType::Projectile))
                              : std::vector<obf2::server::CollisionPiece>{};
      if (pieces.empty() && (projectileCollision == nullptr || projectilePieces.empty())) {
        noMovableCollision.insert(id);
        continue;
      }
      MovableCollision added{std::nullopt, std::nullopt, object.position, object.rotation};
      if (!pieces.empty()) added.handle = collision->addMovable(pieces, transform);
      if (projectileCollision && !projectilePieces.empty())
        added.projectileHandle = projectileCollision->addMovable(projectilePieces, transform);
      movableCollision[id] = added;
      std::printf("  collision: object %u %s at %.2f %.2f %.2f rotation %.1f %.1f %.1f, %zu pieces\n",
                  id, name->c_str(), object.position.x, object.position.y, object.position.z,
                  object.createdRotation ? object.createdRotation->x : 0.0f,
                  object.createdRotation ? object.createdRotation->y : 0.0f,
                  object.createdRotation ? object.createdRotation->z : 0.0f, pieces.size());
    }
  }
  float maxSpeed = 3.9f;  // phy-soldier-run-speed; filled in from the game's data

  // What the soldier's input reads besides the action: whether the weapon is
  // zoomed (`isWalking`, the walk speed) and the look's `getMouseSpeedMod`. The
  // frame sets `actionContext`; each action keeps the one it was first played
  // with, so a replay after a correction plays it the same way. (The pose is the
  // body's own, `BodyState::pose`.)
  struct ActionContext {
    bool zoomed = false;
    float mouseSpeedMod = 1.0f;
    obf2::game::RecoilDelta recoil;
  };
  ActionContext actionContext;
  std::array<ActionContext, 256> contextAt{};
  // Health and support ability, normalized from the controlled-soldier state.
  std::optional<float> ownHealth;
  std::optional<float> ownAbility;
  std::optional<obf2::net::bf2::SoldierPlayerSync> ownPlayerSync;
  struct CombatCues {
    bool hit = false;
    bool death = false;
    bool down = false;
  };
  CombatCues ownCombatFeedback;
  // The hit direction, as `Player::setStateSync` (`BF2.exe` 0x5018a0) keeps it:
  // +0x1b8 the angle `getHitFromDirection` (vtable +0x1e0) returns, and +0x1bc a
  // counter. A sync with a direction raises HUD event 0x34 (`*0x9ff964 +0x10
  // (2, 0x34, 0, 0)`) only while the counter is 0, then sets it to 2; every sync
  // takes one off. So a hit in each of two syncs running cues once.
  float ownHitFromDirection = 0.0f;
  int hitDirectionSyncs = 0;
  // Raised for each HUD event 0x34; the HUD's hit-direction layer takes it.
  int hitDirectionCues = 0;
  // Raised for each kill event that names our player the victim of another
  // living player: the HUD's case 3 (0x753de0) then puts
  // HUD_TEXT_MENU_YOU_WERE_KILLED into `DeathMessage` (0x754347).
  int ownKilledByOthers = 0;
  std::unordered_map<std::string, net::bf2::WorldView::SeatRotationLayout> turretBundleCounts;

  bool combatAlive() const {
    return playerSpawned && !incapacitated();
  }
  bool incapacitated() const {
    return ownCombatFeedback.down || (ownHealth && *ownHealth <= 0);
  }

  void announceOwnDeath() {
    if (ownCombatFeedback.down) return;
    ownCombatFeedback = {false, true, true};
  }
  struct EquippedWeaponSync {
    std::uint16_t kit;
    int item;
    std::uint32_t action;
    obf2::net::bf2::SoldierWeaponState ammo;
  };
  std::optional<EquippedWeaponSync> ownWeaponSync;
  std::array<std::optional<int>, 8> soldierWeaponBaselines{};

  int soldierInventorySize(std::uint16_t id) const {
    const auto object = world.objects().find(id);
    const auto* name = object == world.objects().end()
        ? nullptr : templateNumbers.nameOf(object->second.templateId);
    const auto* soldier = name ? registry.find(*name) : nullptr;
    return soldier ? static_cast<int>(soldier->number("inventorysize").value_or(-1.0f)) : -1;
  }

  void applySoldierSync(const obf2::net::bf2::ControlObjectState& control) {
    const auto& soldier = *control.soldier;
    const auto previousHealth = ownHealth;
    if (soldier.value40) ownHealth = static_cast<float>(*soldier.value40) / 255.0f;
    if (soldier.ability) ownAbility = std::clamp(*soldier.ability, 0.0f, 1.0f);
    auto& baseline = soldierWeaponBaselines[control.baselineSlot];
    if (!control.delta) baseline = soldier.weaponIndex;
    if (!control.playerSync) return;
    ownPlayerSync = control.playerSync;
    if (control.playerSync->hitFromDirection) {
      ownHitFromDirection = *control.playerSync->hitFromDirection;
      if (hitDirectionSyncs == 0) ++hitDirectionCues;
      hitDirectionSyncs = 2;
    }
    if (hitDirectionSyncs != 0) --hitDirectionSyncs;
    ownHealth = control.playerSync->health;
    // The player's own man-down flag (+0xe8, BF2.exe getIsManDown 0x504a90) is what
    // the HUD reads. A sync that says alive, not man down and with health back
    // means the revive has landed even when the GameLogic 14 event was missed or
    // named another object (docs/functions/man-down.md).
    if (playerSpawned && ownCombatFeedback.down && !control.playerSync->manDown &&
        *ownHealth > 0.0f) {
      ownCombatFeedback.down = false;
      std::printf("  THE PLAYER WAS REVIVED (player sync: man down cleared, health %.2f)\n",
                  *ownHealth);
    }
    if (playerSpawned && !ownCombatFeedback.down && previousHealth &&
        *previousHealth > 0.0f && *ownHealth < *previousHealth) {
      if (*ownHealth == 0.0f) announceOwnDeath();
      else ownCombatFeedback.hit = true;
    }
    const auto item = soldier.weaponIndex ? soldier.weaponIndex : baseline;
    if (item && control.playerSync->weapon && control.counter >= 0) {
      ownWeaponSync = EquippedWeaponSync{control.kitId, *item,
          static_cast<std::uint32_t>(control.counter), *control.playerSync->weapon};
    }
  }

  // The eye over the pivot: the soldier template's `poseCameraPosition` for each
  // pose (standing, crouching, prone), set by the caller once the template is
  // known, and the camera's own position, which `updateCameraTransformation`
  // moves `camera-movement-speed-on-*` of the way to its pose's every input tick
  // (B2BF's reading of Linux 0x5527a0; the follow factors are Linux 0x548058..
  // 0x54808a and the game's data). A camera is the client's own, so it moves
  // once per tick played for the first time, not again on a replay.
  std::array<obf2::Vec3f, 4> poseCamera{{
      {}, {}, {}, {0.0f, 0.30f, 0.0f},
  }};
  bool poseCameraKnown = false;
  obf2::Vec3f eyeOffset{};
  // The eye at the start of the displayed tick, and the eye a frame shows: the
  // same blend the body gets (`drawFraction`). The approach moves the eye once a
  // tick, so drawn as it stands it stepped 8 cm every tick of a crouch, 2 frames
  // still and then a jump. **Inferred**: that the engine's frame interpolator
  // carries the camera's offset with the soldier's state is not read.
  obf2::Vec3f eyeFrom{};
  obf2::Vec3f drawnEyeOffset() const {
    return eyeFrom + (eyeOffset - eyeFrom) * drawFraction();
  }
  bool eyeKnown = false;
  void advanceEye() {
    if (!poseCameraKnown) return;
    const int pose = std::clamp(body.pose, 0, obf2::server::kPoseSwim);
    const obf2::Vec3f target = poseCamera[static_cast<std::size_t>(pose)];
    if (!eyeKnown) {
      eyeOffset = target;
      eyeKnown = true;
      return;
    }
    eyeOffset = eyeOffset + (target - eyeOffset) * obf2::server::poseCameraFollow(pose, physics);
  }

  // A correction from the server: we put the body where the server sees it.
  void placeSoldier(const obf2::Vec3f& pivot) {
    vehicleDismountPending = false;
    placedSoldier = ourSoldier;
    infantryObject = ourSoldier;
    world.retainLocalSoldier(infantryObject);
    body = obf2::server::BodyState{};
    bodyAt.fill(BodyRecord{});
    eyeKnown = false;
    ownHealth.reset();
    ownAbility.reset();
    ownPlayerSync.reset();
    ownWeaponSync.reset();
    soldierWeaponBaselines.fill(std::nullopt);
    correct(pivot - obf2::Vec3f{0.0f, physics.pivotHeight, 0.0f});
    std::printf("  the body was placed at %.1f %.1f %.1f\n", pivot.x, pivot.y, pivot.z);
  }

  void resumeDismountedSoldier(const obf2::net::bf2::ControlObjectState& control) {
    if (!playerSpawned || !vehicleDismountPending || infantryObject == 0 ||
        control.networkId != infantryObject || !control.soldier || control.soldier->ragdoll ||
        !control.soldier->position || world.explicitlyDestroyed(infantryObject)) return;
    ourSoldier = infantryObject;
    placeSoldier(*control.soldier->position);
    applySoldierSync(control);
    reconcile(*control.soldier, control.counter);
    std::printf("  dismounted soldier %u at server action %d\n", ourSoldier, control.counter);
  }

  void resumeRevivedSoldier(
      std::uint16_t id, const std::optional<obf2::net::bf2::ControlObjectState>& control) {
    std::printf("  GameLogic 14 (revive) for soldier %u (ours %u, infantry %u, destroyed %d)\n",
                static_cast<unsigned>(id), static_cast<unsigned>(ourSoldier),
                static_cast<unsigned>(infantryObject), world.explicitlyDestroyed(id) ? 1 : 0);
    if (id == 0 || (id != ourSoldier && id != infantryObject) ||
        world.explicitlyDestroyed(id)) return;
    ownCombatFeedback.down = false;
    // The health we last heard was the wounded 0, and the server may send no new
    // control state for a while after a revive (seen on a 1.50 dedicated server):
    // `incapacitated()` would hold the soldier down on that stale 0. Drop it; the
    // next player sync sets the restored health.
    if (ownHealth && *ownHealth <= 0.0f) ownHealth.reset();
    const auto* state = control && control->networkId == id && control->soldier &&
        !control->soldier->ragdoll ? &*control->soldier : nullptr;
    const auto restoreStance = [&] {
      const auto pose = state ? state->pose.value_or(obf2::net::bf2::kRevivedSoldierPose)
                              : obf2::net::bf2::kRevivedSoldierPose;
      body.pose = static_cast<int>(pose);
      body.requestedPose = static_cast<int>(state ? state->requestedPose.value_or(pose) : pose);
      swim.swimming = body.pose == obf2::server::kPoseSwim;
    };
    if (playerSpawned) {
      // The server can keep the same control object through man-down. Keep
      // the replayed stance when a complete motion correction already ran.
      if (ourSoldier == id && (!state || !state->position || !state->pose)) restoreStance();
      return;
    }
    ourSoldier = id;
    playerSpawned = true;
    bodyReady = false;
    tracePlayer.reset();
    // A revive reuses the soldier (BF2.exe 0x4e1ffa), so keep the last position
    // from this life until the retail server supplies a controlled state.
    auto pivot = body.position + obf2::Vec3f{0.0f, physics.pivotHeight, 0.0f};
    if (state && state->position) pivot = *state->position;
    placeSoldier(pivot);
    restoreStance();
    if (state) {
      applySoldierSync(*control);
      reconcile(*state, control->counter);
    }
    std::printf("  THE PLAYER WAS REVIVED (soldier %u)\n", static_cast<unsigned>(id));
  }

  void correct(const obf2::Vec3f& position) {
    observe(position);
    body.position = position;
    if (!bodyReady) body.velocity = obf2::Vec3f{};
    bodyReady = true;
  }

  // Where the server sees our feet, against where the prediction put them —
  // without moving the body. The server's state is a few ticks old, and the
  // original replays the actions it has not answered yet on top of it (the
  // prediction component at the end of the controlled-object state, after the
  // networkables, 0x5b9860); until that is reversed, taking the server's
  // position as it is would throw a running soldier back every packet.
  void observe(const obf2::Vec3f& position) {
    // How far we diverged from the server. That is a measure of the prediction's
    // quality: while the divergence is small, no abrupt position substitution is
    // visible and there is nothing to smooth.
    if (bodyReady) {
      const obf2::Vec3f delta = position - body.position;
      const float distance = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
      correctionSum += distance;
      correctionMax = std::max(correctionMax, distance);
      // Per axis separately: an even divergence on one axis is not a prediction
      // error but a shift of the origin. Mixing them into one length means not
      // seeing what exactly diverged.
      correctionAxis.x += std::abs(delta.x);
      correctionAxis.y += delta.y;  // signed: it matters whether we are above or below
      correctionAxis.z += std::abs(delta.z);
      ++corrections;
      if (corrections <= 8 && terrain != nullptr) {
        std::printf("  correction: server %.2f %.2f %.2f, us %.2f %.2f %.2f, "
                    "ground %.2f (dy %.2f)\n",
                    position.x, position.y, position.z, body.position.x, body.position.y,
                    body.position.z, terrain->groundHeightAt(position), delta.y);
      }
    }
  }

  // The input gathered since the last tick. The mouse **adds up** — every frame's
  // movement belongs to the next action; the rest is the latest state of the keys.
  float pendingLookX = 0.0f;  // axis units
  float pendingLookY = 0.0f;
  obf2::net::bf2::PlayerAction pendingKeys;
  std::function<void(std::uint32_t, const obf2::net::bf2::PlayerAction&)> onAction;
  std::function<obf2::game::RecoilDelta(std::uint32_t)> recoilAt;
  // Where the soldier looks — the body, the aim's offset, the pitch
  // (`soldier_look.h`), turned only by the quantized actions. Ours looks up with a
  // positive pitch, the engine's down, so `pitch()` turns the sign.
  obf2::server::SoldierLook look{0.0f, 0.0f, 0.0f, 10.0f};
  float yaw() const { return look.yaw(); }
  float pitch() const { return -look.pitch; }
  // How far the last action turned the look: the yaw's and the pitch's delta
  // (the pitch positive down, as the engine's). `Soldier::handlePlayerInput`
  // keeps the same pair in +0x480 and +0x484 (Linux 0x54f7f3, 0x54f7fe), with
  // the weapon's recoil added, and the first-person
  // camera spring reads them (0x552dd9). Kept until the next action.
  float lastTurn[2] = {0.0f, 0.0f};

  // A button pressed for one frame between two ticks (a jump is an edge) would be
  // lost if only the latest frame counted, so presses gather until a tick takes them.
  std::uint32_t pendingPresses = 0;
  std::uint32_t nonRepeatingHeld = 0;
  std::string lastLookReport;

  void queueInput(float lookAxisX, float lookAxisY, const obf2::net::bf2::PlayerAction& keys) {
    if (endOfRound || incapacitated()) {
      clearInput();
      return;
    }
    pendingLookX += lookAxisX;
    pendingLookY += lookAxisY;
    pendingKeys = keys;
    namespace bf2 = obf2::net::bf2;
    constexpr auto onPress = bf2::kButtonUse | bf2::kButtonDrop | bf2::kWeaponSelectMask;
    constexpr auto nonRepeating = onPress | bf2::kPositionSelectMask;
    pendingKeys.buttons &= ~nonRepeating;
    pendingPresses |= pendingKeys.buttons;
    // Retail use, drop and position select are presses (Settings/Controls.con).
    const auto held = keys.buttons & nonRepeating;
    const auto pressed = held & ~nonRepeatingHeld;
    nonRepeatingHeld = held;
    pendingPresses |= pressed & onPress;
    if ((pressed & bf2::kPositionSelectMask) && playerSpawned && vehicleRootOf(ourSoldier)) {
      pendingPresses |= pressed & bf2::kPositionSelectMask;
    }
  }

  void clearInput() {
    pendingKeys = {};
    pendingPresses = 0;
    nonRepeatingHeld = 0;
    pendingLookX = pendingLookY = 0.0f;
  }

  // One frame of the player's own simulation, cut into whole 1/30 s ticks
  // (`WorldPref::mTickTime`). Every tick does what `FUN_005c0260` does in the
  // original: one action is built from the input, quantized for the wire
  // (`axisToWire`, 0x5bc890), turned back (`axisFromWire`, 0x5bc6a0), and **that**
  // turns the look and moves the body — and the same action is sent. So the server
  // and our screen play the same numbers.
  // How many ticks a frame may run — the client's frame, `FUN_004d5740`: when a
  // frame has more ticks due than the allowance at `+0x148`, it runs **one** and
  // the allowance drops to 1; otherwise the allowance grows by one per frame, up
  // to 3. The ticks not run are dropped. Without it a slow frame (a mesh being
  // uploaded) sent the server a burst, and its action buffer, which plays one per
  // tick (`FUN_004cc400`), kept that backlog for the rest of the life.
  int tickAllowance = 1;
  unsigned actionTraceTicks = 0;  // OBF2_TRACE_ACTIONS cadence

  // What a frame shows between ticks. Retail's `BF2FrameInterpolator` frame loop
  // (`FUN_0040ca80`) stores the objects' state before it runs the frame's ticks
  // (`storeObjectStates`, 0x45bbb0, with the tick count at `+4`), and before
  // drawing blends each stored state toward the current one (`FUN_0045c190`):
  // `f = (now - tick start) / (ticks / 30)`, clamped to -0.1..1.1 (0xbdcccccd,
  // 0x3f8ccccd), per object by `FUN_0045bfc0`. The soldier's camera is not
  // blended: `FUN_0045c190` hands it the input device's mouse movement of this
  // frame (component 0xc4d7, `+0x94`) — so the look turns every frame.
  // Our position and eye use the latest tick pair after a multi-tick frame.
  // Blending from the start of the whole batch left the camera several ticks
  // behind and released that distance on the next ordinary frame.
  obf2::Vec3f drawFrom;
  int drawTicks = 0;

  float drawFraction() const {
    if (drawTicks <= 0) return 1.0f;
    const float f = tick.pending / (static_cast<float>(drawTicks) * obf2::server::kTickTime);
    return std::max(-0.1f, std::min(1.1f, f));
  }
  std::optional<obf2::Vec3f> drawnSoldierPosition() const {
    const auto at = soldierPosition();
    if (!at || !bodyReady) return at;
    return drawTicks > 0 ? drawFrom + (body.position - drawFrom) * drawFraction() : *at;
  }
  // The look this frame: the last tick's plus the mouse not yet in an action.
  // The mouse not yet in an action is scaled the way the tick will scale it — by
  // `getMouseSpeedMod` (0x5ae27b; the zoom's field of view over the camera's).
  // Without it, zoomed to the M24's 0.2, a frame turned 5.5 times further than
  // the tick then did, and the view stepped back at every tick: 90.6, 90.9, 90.71,
  // 91.01, 90.82… on a steady turn. That the original's per-frame camera turn
  // (`FUN_0045c190`) takes the same mod is **not read**; it is what keeps the
  // frame on the line the ticks draw.
  float cameraYaw() const {
    return yaw() + pendingLookX * physics.lookFactorX * actionContext.mouseSpeedMod;
  }
  float cameraPitch() const {
    return std::max(-physics.lookMaxPitch,
                    std::min(physics.lookMaxPitch,
                             pitch() - pendingLookY * physics.lookFactorY *
                                           actionContext.mouseSpeedMod));
  }

  void predict(float step) { advanceActions(step); }

  void advanceActions(float step) {
    if (incapacitated()) clearInput();
    int ticks = tick.take(step, 1 << 20);
    if (ticks > tickAllowance) {
      ticks = 1;
      tickAllowance = 1;
    } else if (tickAllowance < 3) {
      ++tickAllowance;
    }
    // Retail repeats the last action if its queue runs dry. A weapon-select
    // action would then switch an equipped weapon's fire mode a second time.
    // Borrow one tick when needed so the press and release can travel together.
    int drawStartTick = ticks - 1;
    if (ticks == 1 && playerSpawned && ourSoldier &&
        (pendingPresses & obf2::net::bf2::kWeaponSelectMask)) {
      ++ticks;
      tick.pending -= obf2::server::kTickTime;
      // The release tick was sent early. Keep the earlier presentation base
      // until time for that tick has elapsed.
      drawStartTick = 0;
    }
    const auto flight = pilotControls();
    for (int i = 0; i < ticks; ++i) {
      if (i == drawStartTick) {
        drawFrom = body.position;
        drawTicks = ticks - i;
        eyeFrom = eyeKnown ? eyeOffset : poseCamera[0];
      }
      obf2::net::bf2::PlayerAction next = pendingKeys;
      next.buttons |= pendingPresses;
      pendingPresses = 0;
      if ((next.buttons & obf2::net::bf2::kPositionSelectMask) &&
          !vehicleRootOf(ourSoldier)) {
        next.buttons &= ~obf2::net::bf2::kPositionSelectMask;
      }
      next.axes[obf2::net::bf2::kAxisMouseX] = obf2::net::bf2::axisToWire(pendingLookX);
      next.axes[obf2::net::bf2::kAxisMouseY] = obf2::net::bf2::axisToWire(pendingLookY);
      // What truncation left over stays for the next tick. This is ours, not the
      // binary's: the link "pixels -> axis" is not reversed (`--mouse-scale`), and
      // without the carry a float like 3 * 0.02 * 100 = 5.9999 would lose a unit.
      pendingLookX -= obf2::net::bf2::axisFromWire(next.axes[obf2::net::bf2::kAxisMouseX]);
      pendingLookY -= obf2::net::bf2::axisFromWire(next.axes[obf2::net::bf2::kAxisMouseY]);
      if (flight != PilotControls::None) {
        namespace bf2 = obf2::net::bf2;
        if (next.buttons & bf2::kButtonCrouch) {
          next.buttons |= bf2::kButtonMouseLook;
          next.buttons &= ~bf2::kButtonCrouch;
        }
        if (!(next.buttons & bf2::kButtonMouseLook)) {
          // Air.con binds the mouse to roll and pitch, with pitch inverted in
          // the default profile. The look axes also serve the camera.
          // Settings/Controls.con gives HelicopterPlayerInputControlMap the
          // same two lines as AirPlayerInputControlMap (`c_PIPitch IDFMouse
          // IDAxis_1 0 0`, `c_PIRoll IDFMouse IDAxis_0 0 0`). The rotor heads
          // read only PIPitch/PIRoll (ahe_ah1z.tweak, Rotorhead setInputToPitch
          // / setInputToRoll; Linux RotationalBundle::handlePlayerInput
          // 0x586e80), so look axes alone left them at zero.
          using Axis = std::int16_t;
          const auto stick = [](int v) {
            return static_cast<Axis>(std::clamp(v, -int(bf2::kAxisFull), int(bf2::kAxisFull)));
          };
          next.axes[bf2::kAxisRoll] = stick(next.axes[bf2::kAxisRoll] + next.axes[bf2::kAxisMouseX]);
          next.axes[bf2::kAxisPitch] = stick(next.axes[bf2::kAxisPitch] - next.axes[bf2::kAxisMouseY]);
        }
      }
      action = next;
      // OBF2_TRACE_ACTIONS: once a second of ticks, the axes we send and, when
      // seated, our vehicle's networked position. The measure for vehicle input.
      static const bool traceActions = std::getenv("OBF2_TRACE_ACTIONS") != nullptr;
      if (traceActions && (++actionTraceTicks % 30) == 0) {
        const auto root = vehicleRootOf(ourSoldier);
        const auto found = root ? world.objects().find(root) : world.objects().end();
        std::printf("action: axes %d %d %d %d %d %d buttons 0x%llx vehicle %u",
                    next.axes[0], next.axes[1], next.axes[2], next.axes[3], next.axes[4], next.axes[5],
                    static_cast<unsigned long long>(next.buttons), root);
        if (found != world.objects().end()) {
          std::printf(" at %.2f %.2f %.2f", found->second.position.x, found->second.position.y,
                      found->second.position.z);
        }
        std::printf("\n");
      }

      // The client's tick loop moves the game tick by one (bf2_world.h).
      world.advanceGameTick();
      // The measure of the action queue: how many of ours the server has not
      // answered, every ten seconds of ticks. A number that keeps growing is a
      // queue on the server that never drains.
      // Every ten seconds of ticks, counted here: `actionTick` stands at zero
      // without a soldier, and the game tick stands at zero without a ghost stream
      // (a round reset nobody answered), and `0 % 300` is zero on every tick —
      // which turned this report into thirty lines a second.
      if (actionReportTicks++ % 300 == 0) {
        // How long the server takes to answer an action, and how far our clock
        // therefore runs ahead of the newest packet. The ghosts of other players
        // are drawn at our clock minus `GSInterpolationTime` (100 ms), so a round
        // trip above that is what turns their movement from interpolated into
        // extrapolated — and extrapolation is what jerks when the next update
        // disagrees.
        if (roundTrips > 0) {
          std::printf("  round trip: %.0f ms on average, at most %.0f ms, over %d answers\n",
                      roundTripSum / static_cast<float>(roundTrips), roundTripMax, roundTrips);
          roundTripSum = 0.0f;
          roundTripMax = 0.0f;
          roundTrips = 0;
        }
        std::printf("  actions: tick %u, unanswered %zu, game tick %u, newest packet tick %u\n",
                    actionTick, sent.size(), world.gameTick(), world.newestPacketTick());
      }
      // No soldier, no actions: the game tick runs, nothing is built or sent.
      if (ourSoldier == 0 || !combatAlive()) continue;
      const std::uint32_t number = actionTick++;
      sent.push_back({number, action});
      sentAt[number % sentAt.size()] =
          std::chrono::duration<float, std::milli>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count();
      // Nothing answers while there is no soldier; the list is not allowed to grow
      // for a whole spawn screen. Ours, not the binary's.
      while (sent.size() > 256) sent.pop_front();

      auto& context = contextAt[number % contextAt.size()];
      context = actionContext;
      if (recoilAt && !swim.swimming && !vehicleRootOf(ourSoldier)) context.recoil = recoilAt(number);
      playAction(number, action);
      advanceEye();
      if (!(action.buttons & obf2::net::bf2::kWeaponSelectMask)) sendAction();
      if (onAction && !vehicleDismountPending && !vehicleRootOf(ourSoldier)) onAction(number, action);
      if (bodyReady && terrain != nullptr) {
        // Where the body is, every two seconds of ticks, for the first minute of a
        // life: the measure for "the soldier hangs in the air".
        if (++bodyTicks % 60 == 0 && bodyTicks <= 1800) {
          std::printf("  body: %.2f %.2f %.2f, terrain %.2f, on the ground %s, falling %.2f m/s\n",
                      body.position.x, body.position.y, body.position.z,
                      terrain->groundHeightAt(body.position), body.onGround ? "yes" : "no",
                      body.velocity.y);
        }
      }
    }
  }

  // Every action sent, oldest first, with its tick number — the list the original
  // keeps in the player's action buffer (`FUN_005bc590` adds, `FUN_005bc530` drops
  // what the server has answered).
  std::deque<std::pair<std::uint32_t, obf2::net::bf2::PlayerAction>> sent;
  // When each action was sent, by its tick — for the round trip the report prints.
  std::array<float, 256> sentAt{};
  float roundTripSum = 0.0f;
  float roundTripMax = 0.0f;
  int roundTrips = 0;

  // One action applied to our soldier: the look, then one tick of movement.
  void playAction(std::uint32_t number, const obf2::net::bf2::PlayerAction& played) {
    if (vehicleDismountPending || vehicleRootOf(ourSoldier)) return;
    // The body's matrix still stands where the previous tick left it: the input
    // (0x5adea0) turns the body first and builds the movement from that older
    // matrix. Measured on the live server: the reported velocity's heading is the
    // look (body plus aim offset) two states back — strafing with the aim at -40,
    // the heading is body + aim - 90 of two ticks before, not body - 90.
    const float matrixYaw = look.yaw();
    // The input reads the sprint as the previous tick's update left it; this
    // action's sprint key reaches the sprint only after (below). Measured on the
    // live server: the tick whose action lets go of sprint and presses strafe still
    // has its strafe dropped, and the state after it reports the flag down.
    const bool sprinting = sprint.sprinting;
    const float mouseX = obf2::net::bf2::axisFromWire(played.axes[obf2::net::bf2::kAxisMouseX]);
    const float mouseY = obf2::net::bf2::axisFromWire(played.axes[obf2::net::bf2::kAxisMouseY]);
    const ActionContext& context = contextAt[number % contextAt.size()];
    obf2::server::turnSoldier(
        look, mouseX, mouseY,
        obf2::net::bf2::axisFromWire(played.axes[obf2::net::bf2::kAxisThrottle]), physics,
        context.mouseSpeedMod, context.recoil.yaw, context.recoil.pitch);
    lastTurn[0] = mouseX * physics.lookFactorX * context.mouseSpeedMod + context.recoil.yaw;
    lastTurn[1] = mouseY * physics.lookFactorY * context.mouseSpeedMod + context.recoil.pitch;
    if (bodyReady && terrain != nullptr && stepBody(played, matrixYaw, sprinting, context)) {
      // 0x54fe1d: the jump's stamina, straight off.
      sprint.stamina = std::max(0.0f, sprint.stamina - sprint.lossAtJump);
    }

    // The sprint message (`FUN_005c0460`): while the player's sprint is on, 0x2a on
    // the tick it came on, 0x29 after. The player's sprint is the key with the
    // throttle forward — measured on the live server (shift and strafe alone never
    // raise the flag, letting go of forward drops it with the smoothed axis still
    // at 0.979); the code that sets it (`Player::setSprintState`) is not found.
    const bool sprintKey = sprintInputOf(played);
    if (sprintKey) obf2::server::sprintMessage(sprint, sprintKeyLastTick);
    sprintKeyLastTick = sprintKey;
    // `Soldier::handleUpdate` hands the recharge delay a jump started (0x54b6f5).
    // Not modelled: the blocking argument.
    obf2::server::updateSprint(sprint, false, body.sprintRechargeDelay, obf2::server::kTickTime);
    bodyAt[number % bodyAt.size()] = {number, body, swim, look, sprint};
  }
  obf2::server::SprintState sprint;
  bool sprintKeyLastTick = false;

  static bool sprintInputOf(const obf2::net::bf2::PlayerAction& action) {
    return (action.buttons & obf2::net::bf2::kButtonSprint) != 0 &&
           action.axes[obf2::net::bf2::kAxisThrottle] > 0;
  }

  // The facing of a body yaw in degrees: a zero angle looks along +Z — the same as
  // the server computes, so "right" is the angle plus 90 degrees.
  static obf2::Vec3f facingOf(float degrees) {
    const float radians = degrees * (3.14159265358979323846f / 180.0f);
    return {std::sin(radians), 0.0f, std::cos(radians)};
  }
  static obf2::Vec3f rightOf(float degrees) {
    const float radians = degrees * (3.14159265358979323846f / 180.0f);
    return {std::cos(radians), 0.0f, -std::sin(radians)};
  }

  // The server's state of our soldier, and the actions it has not played yet on
  // top of it — `FUN_004d4b30`, the prediction component the controlled-object
  // state ends with (0x5b9860 passes it the counter and a tick of 1/30):
  //
  //   the networkable has already set the state (0x62d4e0, type 3);
  //   `FUN_005bc530(counter)` drops every action older than the counter and keeps
  //   the one equal to it;
  //   `FUN_004cbf60` on the same buffer (0x4d4bce) takes that one off too — the
  //   counter is the tick of the action the server has **played**: the server
  //   writes it from its player's action buffer `+0x10` (`FUN_005b7390`), which
  //   0x4cbf60 sets to the tick of the action it pops to play (`FUN_004cc400`);
  //   every action left is played again, with the same tick.
  //
  // We used to keep the counter's action and play it a second time: on a fast
  // turn that is one large mouse movement too many, taken back by the next state.
  void acknowledgeActions(std::int32_t counter) {
    // An explicit counter acknowledges that action and all preceding actions.
    // The repeated-counter marker (-1) advances by one action.
    if (counter < 0 && !sent.empty()) {
      sprintKeyLastTick = sprintInputOf(sent.front().second);
      sent.pop_front();
      return;
    }
    while (!sent.empty() && static_cast<std::int64_t>(sent.front().first) <= counter) {
      sprintKeyLastTick = sprintInputOf(sent.front().second);
      sent.pop_front();
    }
    // During a slow frame the server can fill more ticks than we produced.
    // The next input needs a counter newer than the last one it played.
    if (counter >= 0) actionTick = std::max(actionTick, static_cast<std::uint32_t>(counter) + 1);
  }

  void reconcile(const obf2::net::bf2::SoldierState& state, std::int32_t counter) {
    if (!bodyReady) return;
    const auto* baseline = counter >= 0 ? &bodyAt[static_cast<std::uint32_t>(counter) % bodyAt.size()]
                                        : nullptr;
    if (baseline && baseline->number != static_cast<std::uint32_t>(counter)) baseline = nullptr;
    const auto applyAngles = [&] {
      if (state.bodyYaw) look.bodyYaw = *state.bodyYaw;
      if (state.aimYaw) look.aimYaw = *state.aimYaw;
      if (state.angle8) look.turnLeft = *state.angle8;
      if (state.pitch) look.pitch = *state.pitch;
    };
    // SoldierNetworkable (BF2.exe 0x62d4e0) masks the angles independently
    // of position. A stationary soldier can receive a look correction alone.
    const bool hasAngles = state.bodyYaw || state.aimYaw || state.angle8 || state.pitch;
    if (!state.position && (!hasAngles || !baseline)) {
      if (hasAngles && sent.empty()) applyAngles();
      if (counter >= 0) acknowledgeActions(counter);
      return;
    }
    if (args.traceOwnState) {
      if (state.position) traceOwnState(state, counter);
      if (hasAngles && baseline) {
        const auto recoil = contextAt[static_cast<std::uint32_t>(counter) % contextAt.size()].recoil;
        if (recoil.yaw != 0.0f || recoil.pitch != 0.0f) {
          std::printf("  recoil %d: local %+.4f %+.4f, predicted aim %.4f pitch %.4f, "
                      "server aim %.4f pitch %.4f\n",
                      counter, recoil.yaw, recoil.pitch, baseline->look.aimYaw, baseline->look.pitch,
                      state.aimYaw.value_or(baseline->look.aimYaw),
                      state.pitch.value_or(baseline->look.pitch));
        }
      }
    }
    const obf2::Vec3f predicted = body.position;
    const float predictedYaw = yaw();

    // The position is the pivot, `coll-soldier-pivot-height` above the feet
    // (`FUN_006ed4c0`); our body's position is the feet.
    // What the state does not carry — the surface speed a jump leaves standing, the
    // sticking flag, the ground's normal, the jump's timers and delays — is taken
    // from our own prediction of the same tick; the client's copies are its own
    // too, never networked.
    if (baseline) {
      body = baseline->body;
      swim = baseline->swim;
      look = baseline->look;
      sprint = baseline->sprint;
    }
    if (state.position) {
      body.position = *state.position;
      body.position.y -= physics.pivotHeight;
    }
    if (state.velocity) body.velocity = *state.velocity;
    // The physics node, as `SoldierNetworkable::setNetUpdate` puts it back (Linux
    // 0x5dd7d6, 0x5de45d, 0x5de440, 0x5de47a), and the ground flag (0x5dd90b).
    // The friction is the velocity the server's input asked for, still to be taken
    // by the next step: `(surface speed - velocity) * 30` (0x6f3390).
    if (state.vector100) body.acceleration = *state.vector100;
    if (state.vector200) body.friction = *state.vector200;
    if (state.vector40000) body.linearSpeed = *state.vector40000;
    body.onGround = state.bitD;
    body.frictionContacts = 0;
    // The smoothed movement axes, `Soldier +0x22c` and `+0x228` (0x400, 0x800 in
    // the state): without them the replay starts every ramp from our own guess.
    if (state.value400) body.forwardAxis = *state.value400;
    if (state.value800) body.strafeAxis = *state.value800;
    // The angles, each in its own field (soldier_state.h, `soldier_look.h`).
    applyAngles();
    // The sprint and its stamina (0x4000). The flag is the one the next tick's
    // input reads.
    if (state.flag4000) sprint.sprinting = *state.flag4000;
    if (state.value4000) sprint.stamina = *state.value4000;
    // The pose and the one asked for (0x20, `Soldier +0x3c8`/`+0x3cc`).
    if (state.pose) {
      body.pose = static_cast<int>(*state.pose);
      swim.swimming = body.pose == obf2::server::kPoseSwim;
    }
    if (state.requestedPose) body.requestedPose = static_cast<int>(*state.requestedPose);

    // How long this answer took: the action the counter names was sent by us, and
    // the state that answers it is here now.
    if (counter >= 0) {
      const float sentMs = sentAt[static_cast<std::uint32_t>(counter) % sentAt.size()];
      if (sentMs > 0.0f) {
        const float now = std::chrono::duration<float, std::milli>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
        const float trip = now - sentMs;
        if (trip >= 0.0f && trip < 5000.0f) {
          roundTripSum += trip;
          roundTripMax = std::max(roundTripMax, trip);
          ++roundTrips;
        }
      }
    }

    acknowledgeActions(counter);
    for (const auto& [number, played] : sent) playAction(number, played);

    // The measure: how far the replayed body lands from where the prediction had
    // it. A right replay lands on the prediction, unless the server disagreed.
    const obf2::Vec3f replayed = body.position;
    body.position = predicted;
    observe(replayed);
    body.position = replayed;
    const auto correction = replayed - predicted;
    const float moved = obf2::length(correction);
    const float yawJump = std::remainder(yaw() - predictedYaw, 360.0f);
    yawCorrectionMax = std::max(yawCorrectionMax, std::abs(yawJump));
    yawCorrectionSum += std::abs(yawJump);
    // The corrections a player would see: a turn of over half a degree or a move of
    // over 5 cm, the first thirty of a run, with the state's angles and axes.
    if ((std::abs(yawJump) > 0.5f || moved > 0.05f) && ++bigCorrections <= 30) {
      std::printf("  big correction: counter %d, yaw %+.2f, moved %.3f m, replayed %zu; "
                  "server body %.2f aim %.2f 0x8 %.2f, axes %.3f %.3f, sprint %d stamina %.3f\n",
                  counter, yawJump, moved, sent.size(), state.bodyYaw.value_or(-999.0f),
                  state.aimYaw.value_or(-999.0f), state.angle8.value_or(-999.0f),
                  state.value400.value_or(-99.0f), state.value800.value_or(-99.0f),
                  state.flag4000.value_or(false) ? 1 : 0, state.value4000.value_or(-1.0f));
    }
  }
  // What our prediction had after each action, by action tick — the other half of
  // `--trace-own-state`: the server's state names the action it played last, and
  // this is where we had the body after the same one.
  struct BodyRecord {
    std::uint32_t number = UINT32_MAX;
    obf2::server::BodyState body;
    obf2::server::SwimState swim;
    obf2::server::SoldierLook look;
    obf2::server::SprintState sprint;
  };
  std::array<BodyRecord, 256> bodyAt{};

  void traceOwnState(const obf2::net::bf2::SoldierState& s, std::int32_t counter) {
    const auto vec = [](const std::optional<obf2::Vec3f>& v, char* out, std::size_t size) {
      if (v) std::snprintf(out, size, "%.4f %.4f %.4f", v->x, v->y, v->z);
      else std::snprintf(out, size, "-");
    };
    char velocity[64], acceleration[64], friction[64], linear[64];
    vec(s.velocity, velocity, sizeof(velocity));
    vec(s.vector100, acceleration, sizeof(acceleration));
    vec(s.vector200, friction, sizeof(friction));
    vec(s.vector40000, linear, sizeof(linear));
    std::printf("  own state %d: pos %.4f %.4f %.4f vel %s acc %s fric %s lin %s ground %d "
                "axes %.3f %.3f sprint %d stamina %.3f pose %d/%d\n",
                counter, s.position->x, s.position->y, s.position->z, velocity, acceleration,
                friction, linear, s.bitD ? 1 : 0, s.value400.value_or(-99.0f),
                s.value800.value_or(-99.0f), s.flag4000.value_or(false) ? 1 : 0,
                s.value4000.value_or(-1.0f), s.pose ? static_cast<int>(*s.pose) : -1,
                s.requestedPose ? static_cast<int>(*s.requestedPose) : -1);
    if (counter < 0) return;
    const BodyRecord& ours = bodyAt[static_cast<std::uint32_t>(counter) % bodyAt.size()];
    if (ours.number != static_cast<std::uint32_t>(counter)) return;
    const obf2::Vec3f pivot = ours.body.position + obf2::Vec3f{0.0f, physics.pivotHeight, 0.0f};
    std::printf("  ours  %d: pos %.4f %.4f %.4f vel %.4f %.4f %.4f acc %.4f %.4f %.4f fric %.4f "
                "%.4f %.4f lin %.4f %.4f %.4f ground %d pose %d/%d sprint %d stamina %.3f "
                "material %d (off %.4f %.4f %.4f)\n",
                counter, pivot.x, pivot.y, pivot.z, ours.body.velocity.x, ours.body.velocity.y,
                ours.body.velocity.z, ours.body.acceleration.x, ours.body.acceleration.y,
                ours.body.acceleration.z, ours.body.friction.x, ours.body.friction.y,
                ours.body.friction.z, ours.body.linearSpeed.x, ours.body.linearSpeed.y,
                ours.body.linearSpeed.z, ours.body.onGround ? 1 : 0, ours.body.pose,
                ours.body.requestedPose, ours.sprint.sprinting ? 1 : 0, ours.sprint.stamina,
                ours.body.contactMaterial, pivot.x - s.position->x,
                pivot.y - s.position->y, pivot.z - s.position->z);
  }

  int bigCorrections = 0;
  float yawCorrectionMax = 0.0f;
  float yawCorrectionSum = 0.0f;

  bool stepBody(const obf2::net::bf2::PlayerAction& action, float matrixYaw, bool sprinting,
                const ActionContext& context) {
    // The axes as the server reads them back from the wire (0x5bc6a0). A soldier
    // strafes with the yaw axis: the engine has no separate strafe axis. A
    // sprinting soldier does not strafe: `updateSoldierSpeed` zeroes that input
    // when `isSprinting` (0x5a7c50's first test; Linux 0x54ec75).
    const float forward = obf2::net::bf2::axisFromWire(action.axes[obf2::net::bf2::kAxisThrottle]);
    const float strafe =
        sprinting ? 0.0f : obf2::net::bf2::axisFromWire(action.axes[obf2::net::bf2::kAxisYaw]);
    // `Soldier::updateSoldierSpeed` (0x5a7c50): the axes are smoothed, the facing
    // is not.
    const obf2::Vec3f wish = obf2::server::soldierMoveDirection(
        body, forward, strafe, facingOf(matrixYaw), rightOf(matrixYaw), physics);

    obf2::server::SoldierIntent intent;
    intent.wish = wish;
    intent.forward = facingOf(matrixYaw);
    intent.right = rightOf(matrixYaw);
    // `getSoldierSpeed(7)` over `updateSpeedState` (Linux 0x54eac0, 0x54e8d0), run
    // by the input every tick: zoomed, a standing soldier walks; crouching and
    // prone take their own speeds. The surface speed blends across a pose change.
    body.speedState = obf2::server::soldierSpeedState(body.pose, sprinting, context.zoomed);
    intent.speed =
        obf2::server::soldierSpeed(physics, body.speedState, body.pose, context.mouseSpeedMod);
    intent.blendedSpeed =
        obf2::server::blendPoseSpeed(body, intent.speed, obf2::server::kTickTime);
    intent.jump = (action.buttons & obf2::net::bf2::kButtonAction) != 0;

    // The pose keys and what `executePoseChange` reads.
    intent.prone = (action.buttons & obf2::net::bf2::kButtonLie) != 0;
    intent.crouch = (action.buttons & obf2::net::bf2::kButtonCrouch) != 0;
    const float water = obf2::server::waterHeightAt(body.position, terrain, collision);
    intent.canGoProne = obf2::server::soldierCanGoProne(body, water, physics);
    intent.sprinting = sprinting;
    intent.zoomed = context.zoomed;
    intent.mouseSpeedMod = context.mouseSpeedMod;
    // Whether the new pose's sphere column is clear of the objects where he
    // stands — ours; the engine's `expandSoldierCollision` is not read. Only the
    // spheres above the current pose's top one are tested: the ones below touch
    // the floor he stands on in either pose.
    if (collision != nullptr) {
      intent.poseFits = [this](int pose) {
        float currentTop = 0.0f;
        for (const float centre : obf2::server::soldierSphereHeights(physics, body.pose)) {
          currentTop = std::max(currentTop, centre);
        }
        std::vector<obf2::server::MeshContact> contacts;
        for (const float centre : obf2::server::soldierSphereHeights(physics, pose)) {
          if (centre <= currentTop + 1e-4f) continue;
          const obf2::Vec3f at{body.position.x, body.position.y + centre, body.position.z};
          collision->sphereContacts(at, obf2::Vec3f{}, physics.radius, contacts);
        }
        for (const auto& contact : contacts) {
          if (contact.depth < 0.0f) return false;
        }
        return true;
      };
    }

    // The engine's tick: the input, the node, the collision (`tickSoldier`). The
    // node's matrix, which the drag reads, is the body's after this action's turn
    // (`updateTransformation` runs in the input, Linux 0x55003b) — its yaw is taken
    // as the body's; the matrix's own rows are not measured.
    return obf2::server::tickSoldier(body, swim, intent, look.bodyYaw, physics, terrain, collision,
                                     obf2::server::kTickTime);
  }
  int bodyTicks = 0;

  // Send the newest actions — one packet per tick, as the original builds one
  // action per tick (`FUN_005c0260`). The layout is `PlayerActionManager::transmit`
  // (0x5bfbe0): the counter is the tick of the **first** set, and set i is tick
  // counter + i, oldest first — the receiver (0x5bfea0) numbers them that way and
  // plays only the ones newer than the last it played (0x5bf940). So the last
  // three actions go, and a lost packet costs nothing.
  //
  // Three identical copies were wrong in a way that hid: the receiver took them
  // for three consecutive ticks.
  void sendAction() {
    if (socket == nullptr || ourSoldier == 0 || sent.empty()) return;

    if (!link.canSend()) return;
    obf2::net::bf2::PlayerActions stream;
    const std::size_t count = std::min<std::size_t>(3, sent.size());
    const auto first = sent.end() - static_cast<std::ptrdiff_t>(count);
    stream.tick = static_cast<std::int32_t>(first->first);
    for (auto it = first; it != sent.end(); ++it) stream.actions.push_back(it->second);
    // The actions and whatever events wait, in one packet (`transmitMsgs`).
    socket->send(obf2::net::bf2::writeDataPacket(id, link, &stream));
    lastDataSentAt = std::chrono::steady_clock::now();
  }

  // Our own player number and team — from `CreatePlayerEvent` by name.
  int ourPlayer = -1;
  int ourTeam = 0;
  // Objects the server created while in the game: other players' soldiers and
  // vehicles. The position here is the one the object was **created** with. They
  // move by the ghost stream's records, which we do not parse yet, so the
  // placeholder will stand where the object appeared. That is debt, and it is visible on screen.
  // The world's state from the packets: players, objects, their positions and
  // `obf2::net::bf2::WorldView` (`src/net/src/bf2_world.cpp`).
  obf2::net::bf2::WorldView world;
  // The reference point for the compressed vectors: it comes from the
  // controlled-object state, and every object's position in the ghost stream is
  obf2::Vec3f compressionReference;
  int positionUpdates = 0;
  // Another soldier's track: how many updates, how far it travelled from the first
  // position and how high above the ground. Whether he stands or walks, above the
  // ground he has to stay at zero — that is the measure of the parsing's correctness.

  // Every player's team (`CreatePlayerEvent`) and the object the player occupied
  // (`EnterVehicleEvent`). Together they say whose soldier stands where — and say
  // it for certain, without guesswork.
  std::map<std::uint32_t, int> playerTeam;
  std::map<std::uint16_t, std::uint32_t> objectOwner;

  int teamOf(std::uint32_t player) const {
    const auto found = playerTeam.find(player);
    return found == playerTeam.end() ? 0 : found->second;
  }

  // An object's team: 0 means it is not somebody's soldier (a vehicle, level property).
  int objectTeam(std::uint16_t object) const {
    const auto owner = objectOwner.find(object);
    return owner == objectOwner.end() ? 0 : teamOf(owner->second);
  }

  // The object we control. `EnterVehicleEvent` names it.
  std::uint16_t ourSoldier = 0;
  std::uint16_t infantryObject = 0;
  bool vehicleDismountPending = false;
  // The object the server sends the controlled-object state about. Before spawning
  // that is not a soldier but the spawn screen's camera.
  std::uint16_t controlObject = 0;
  // The server said `NEPlayerSpawned`. After that the controlled object is a
  // soldier: before spawning there is no soldier, and the engine's `getSoldier`
  // returns nothing (0x445e01).
  bool playerSpawned = false;
  bool spawnSelectionRejected = false;
  // Which soldier the predicted body was placed for. A respawn is a new object.
  std::uint16_t placedSoldier = 0;
  // The spawn screen's camera — the controlled object while the player has no
  // soldier. Zero until the first control state names it.
  std::uint16_t cameraObject = 0;

  // Where our soldier is now. Empty means we have not spawned yet.
  std::uint16_t vehicleRootOf(std::uint16_t object) const;
  bool usesLocalDeathPose(std::uint16_t object) const {
    return object != 0 && object == ourSoldier && !playerSpawned && vehicleRootOf(object) == 0;
  }
  enum class PilotControls { None, Helicopter, Jet };
  static PilotControls aircraftControls(const game::ObjectTemplate* object) {
    if (!object) return PilotControls::None;
    const auto category = normalizeAssetPath(object->text("vehicleCategory"));
    if (category == "vcair") return PilotControls::Jet;
    if (category == "vchelicopter") return PilotControls::Helicopter;
    return PilotControls::None;
  }
  // The fastest a driven hull's lead believes it moves, so that a bad sample is
  // not carried forward: **not measured** (no engine figure is read for it).
  static constexpr float kDrivenHullMaximumSpeed = 45.0f;
  PilotControls aircraftControls(std::uint16_t id) const {
    const auto vehicle = world.objects().find(id);
    const auto* name = vehicle == world.objects().end()
        ? nullptr : templateNumbers.nameOf(vehicle->second.templateId);
    return aircraftControls(name ? registry.find(*name) : nullptr);
  }
  PilotControls pilotControls() const {
    if (!playerSpawned || !ourSoldier || vehicleRootOf(ourSoldier) != ourSoldier) return PilotControls::None;
    return aircraftControls(ourSoldier);
  }
  std::optional<net::bf2::GhostPose> controlledVehiclePose() const {
    if (!playerSpawned || !ourSoldier || controlObject != ourSoldier ||
        vehicleRootOf(ourSoldier) != ourSoldier) return std::nullopt;
    const float leadMs = static_cast<float>(std::min<std::size_t>(sent.size(), 3)) *
                         net::bf2::kGhostTickMs + tick.pending * 1000.0f;
    return controlledHullTrack.leadVehicle(leadMs, kDrivenHullMaximumSpeed);
  }
  std::optional<net::bf2::GhostPose> occupiedVehiclePose() const {
    const auto vehicle = vehicleRootOf(ourSoldier);
    if (!playerSpawned || !vehicle) return std::nullopt;
    if (auto controlled = controlledVehiclePose()) return controlled;
    return world.poseOf(vehicle);
  }
  std::array<std::optional<net::bf2::SimpleObjectState>, 8> controlledVehicleBaselines;
  std::uint32_t controlledVehicleTick = 0;
  net::bf2::GhostTrack controlledHullTrack;
  void updateControlledVehicle(std::span<const std::byte> packet,
                               const net::bf2::ControlObjectState& state, std::uint32_t serverTick);

  // The sound listener's velocity (BF2.exe 0x7de9a0): the positional speed of
  // the root of `Player::getVehicle()` — the soldier on foot, the vehicle when
  // seated. On foot: the predicted body. In a vehicle: the newest networked
  // velocity of its hull (the controlled hull's track while driving, the
  // ghost's otherwise); none received → 0. 0x7de9a0 asks this only while
  // `hasFirstPersonView()` (Player +0x184); the caller decides that
  // (WorldView, from the camera's view mode).
  obf2::Vec3f soundListenerVelocity() const {
    if (soldierPosition()) return body.velocity;
    const std::uint16_t vehicle = playerSpawned ? vehicleRootOf(ourSoldier) : 0;
    if (!vehicle) return {};
    const net::bf2::GhostSample* newest = nullptr;
    if (controlledVehiclePose()) {
      newest = controlledHullTrack.newest();
    } else if (const auto found = world.objects().find(vehicle); found != world.objects().end()) {
      newest = found->second.track.newest();
    }
    return newest && newest->velocity ? *newest->velocity : obf2::Vec3f{};
  }

  std::optional<obf2::Vec3f> soldierPosition() const {
    if (ourSoldier == 0 || vehicleDismountPending || vehicleRootOf(ourSoldier)) return std::nullopt;
    // We show the predicted position rather than the last correction: tenths of a
    // second pass between corrections, and without prediction the movement would
    // look like jerks.
    if (bodyReady) return body.position;
    const auto found = objects.find(ourSoldier);
    if (found == objects.end()) return std::nullopt;
    // The feet, like the body's: the networked position is the pivot (see where
    // the body is placed, below).
    obf2::Vec3f feet = found->second;
    feet.y -= physics.pivotHeight;
    return feet;
  }

  // The handshake: the request, the server's reply, the acknowledgement.
  bool connect() {
    std::string host = args.connectTo;
    std::uint16_t port = 16567;  // BF2's usual game port
    if (const std::size_t colon = host.rfind(':'); colon != std::string::npos) {
      port = static_cast<std::uint16_t>(std::atoi(host.c_str() + colon + 1));
      host = host.substr(0, colon);
    }

    serverHost = host;
    serverPort = port;
    link.onBlockSettled = [this](int block, unsigned sequence, bool delivered, double ms,
                                 std::size_t events) {
      std::printf("  [%6.2f s] event block %d (%zu events, packet %u) %s after %.0f ms\n",
                  elapsed(), block, events, sequence, delivered ? "confirmed" : "LOST", ms);
    };
    std::string error;
    socket = obf2::net::UdpSocket::connect(host, port, &error);
    if (!socket) {
      std::fprintf(stderr, "%s\n", error.c_str());
      return false;
    }
    std::printf("connecting: %s\n", socket->describe().c_str());

    obf2::net::bf2::ConnectRequest request;
    request.password = args.connectPassword;
    // The server compares the mod's directory against its own (`GSModDirectory`),
    // and on a mismatch sends its own back — so the error is visible at once.
    request.modDirectory = "mods/bf2";

    // The initial UDP request has no reliable event envelope. Keep the same
    // source port and retry only while no answer has arrived.
    const auto requestBytes = obf2::net::bf2::writeConnectRequest(request);
    constexpr int kConnectAttempts = 3;
    std::optional<std::vector<std::byte>> reply;
    for (int attempt = 1; attempt <= kConnectAttempts && !reply; ++attempt) {
      if (!socket->send(requestBytes)) {
        failure = "Could not send the server connection request.";
        std::fprintf(stderr, "%s\n", failure.c_str());
        socket.reset();
        return false;
      }
      std::printf("  request sent: protocol %#x, version %#x (attempt %d/%d)\n",
                  request.magic, request.version, attempt, kConnectAttempts);
      reply = socket->receive(2000);
    }
    if (!reply) {
      failure = "The game server did not answer the connection request.";
      std::fprintf(stderr, "%s\n", failure.c_str());
      socket.reset();
      return false;
    }

    const auto packet = obf2::net::bf2::readPacket(*reply);
    if (!packet) {
      std::fprintf(stderr, "  %zu bytes arrived, but this is not a packet\n", reply->size());
      return false;
    }

    if (packet->denied) {
      if (packet->denied->reason == obf2::net::bf2::DenyReason::WrongPassword) {
        failure = "The server rejected the password.";
      }
      std::printf("  denied: %s\n",
                  std::string(obf2::net::bf2::denyReasonName(packet->denied->reason)).c_str());
      if (!packet->denied->modDirectory.empty()) {
        std::printf("  the server wants the directory %s\n", packet->denied->modDirectory.c_str());
      }
      return false;
    }

    if (!packet->accept) {
      if (packet->kind == obf2::net::bf2::PacketKind::Disconnect) {
        onServerDisconnect(packet->disconnectReason, "waiting for connection acceptance");
        return false;
      }
      std::printf("  unexpected packet of type %d\n", static_cast<int>(packet->kind));
      return false;
    }

    std::printf("  ACCEPTED: connection %d, server time %u ms, PunkBuster %s\n",
                packet->accept->connectionId, packet->accept->serverTime,
                packet->accept->punkBuster ? "on" : "off");

    // The engine waits for an acknowledgement — only after it does the connection
    // become working (in `NetServer::_update` state 1 -> 2).
    socket->send(obf2::net::bf2::writeShortPacket(obf2::net::bf2::PacketKind::ConnectAcceptAck,
                                                  packet->accept->connectionId));
    std::printf("  acknowledgement sent\n");
    id = packet->accept->connectionId;
    connectedAt = std::chrono::steady_clock::now();
    world.setOwnConnection(static_cast<int>(id));
    return true;
  }

  void onServerDisconnect(std::optional<std::uint32_t> reason, const char* stage) {
    // What each reason number means to the original is not read here; the
    // number is reported as the server sent it.
    if (failure.empty()) {
      failure = std::string("The server disconnected this client while ") + stage + ".";
      if (reason) failure += " (reason " + std::to_string(*reason) + ")";
    }
    serverDisconnected = true;
    socket.reset();
    if (reason) std::fprintf(stderr, "  server disconnect reason: %u\n", *reason);
    std::fprintf(stderr, "server disconnected (type 5), stage: %s\n", stage);
  }

  void onServerDisconnect(std::optional<std::uint32_t> reason) {
    if (levelReady) {
      onServerDisconnect(reason, obf2::net::bf2::joinStepName(join.step()));
    } else if (sentClientInfo) {
      onServerDisconnect(reason, "waiting for the selected map");
    } else if (answered) {
      onServerDisconnect(reason, "waiting for server block 0");
    } else {
      onServerDisconnect(reason, "waiting for the challenge");
    }
  }

  // Keep acknowledging data while the level loads. JoinSequence waits for
  // setClientLoaded(), so the normal pump can process pings and round events
  // while the client prepares its assets.
  void keepAlive() {
    const auto now = std::chrono::steady_clock::now();
    if (now - lastKeepAlive < std::chrono::milliseconds(50)) return;
    lastKeepAlive = now;
    for (int i = 0; i < 8 && pump(0); ++i) {}
  }

  // Send what is due and receive one datagram. Drain the queue each frame so
  // gameplay does not fall behind the server.
  bool pump(int timeoutMs) {
      if (!socket) return false;
      // When to send the next step is decided by JoinSequence — every rule about
      // pauses and waiting is there, together with its test. Assembling the packet
      // and reporting that we sent it is what is left here.
      const auto now = std::chrono::steady_clock::now();
      // The steps due go out together: the choice after DONE is one packet, not
      // one per step (`transmitMsgs` sends whatever events wait as one block).
      for (int due = 0; due < 8; ++due) {
        const auto todo = join.next(now);
        if (!todo) break;
        // Queued, not sent: the next data packet carries every event that waits
        // as one block (`GameEventManager::transmit`), resent until confirmed.
        const auto event = [&](std::uint32_t number) {
          link.queue(obf2::net::bf2::postRemoteEvent(obf2::net::bf2::kNetworkCategory, number));
        };
        const auto eventWith = [&](std::uint32_t number, std::uint32_t value) {
          link.queue(obf2::net::bf2::postRemoteEvent(obf2::net::bf2::kNetworkCategory, number,
                                                     static_cast<std::int32_t>(value)));
        };
        const auto& choice = join.choice();
        bool sent = true;

        switch (*todo) {
          case obf2::net::bf2::JoinStep::Level:
            event(obf2::net::bf2::kNetLoadComplete);
            std::printf("  [%6.2f s] step: the level is loaded\n", elapsed());
            break;
          case obf2::net::bf2::JoinStep::Content: {
            const int ordinal = args.ordinal < 0 ? blockOrdinal : args.ordinal;
            const auto hashes = contentHashes(files, levelName, ordinal);
            if (!hashes) {
              std::printf("  the content check was skipped: no fingerprints\n");
              break;
            }
            link.queue(obf2::net::bf2::contentCheckEvent(hashes->misc, hashes->archives,
                                                         hashes->level));
            const auto show = [](const std::array<std::byte, 16>& hash) {
              std::string out;
              for (const auto byte : hash) {
                char pair[3];
                std::snprintf(pair, sizeof(pair), "%02x", std::to_integer<int>(byte));
                out += pair;
              }
              return out;
            };
            std::printf("  [%6.2f s] step: the content check, challenge number %d\n    %s\n    %s\n    %s\n", elapsed(),
                        ordinal, show(hashes->misc).c_str(), show(hashes->archives).c_str(),
                        show(hashes->level).c_str());
            break;
          }
          case obf2::net::bf2::JoinStep::Database:
            event(obf2::net::bf2::kNetDatabaseComplete);
            std::printf("  [%6.2f s] step: the player base was received\n", elapsed());
            databaseSentAt = now;
            break;
          case obf2::net::bf2::JoinStep::Simulation:
            event(obf2::net::bf2::kNetStartSimulation);
            std::printf("  [%6.2f s] step: start counting\n", elapsed());
            break;
          case obf2::net::bf2::JoinStep::Team:
            // `HudKitSelection::selectTeam` (OpenBF2): only a change of team is
            // sent; the team the server gave us is ours already.
            if (choice.team != world.ownTeam()) {
              eventWith(obf2::net::bf2::kNetSelectTeam, static_cast<std::uint32_t>(choice.team));
              std::printf("  [%6.2f s] step: team %d\n", elapsed(), choice.team);
            }
            break;
          case obf2::net::bf2::JoinStep::Kit:
            // `HudKitSelection::selectKit`: only a kit other than the player's is
            // sent — normally the moment it is clicked (`selectKit` below), so
            // by DONE there is nothing left to say.
            selectKit(choice.kit, choice.team);
            break;
          case obf2::net::bf2::JoinStep::Group: {
            float away = 0.0f;
            const std::uint16_t wire = chosenGroupId(&away);
            eventWith(obf2::net::bf2::kNetSelectSpawnGroup, wire);
            std::printf("  [%6.2f s] step: spawn point %u (at %.0f m, groups in the list %zu, our team %d)\n", elapsed(),
                        wire, away, world.spawnGroups().size(), world.ownTeam());
            // What decides the moment the server spawns us (`uPlayingSpawning`):
            // our spawn tick against its clock, and whether it counts us alive.
            if (const auto self = world.players().find(static_cast<std::uint32_t>(world.ownPlayer()));
                self != world.players().end()) {
              std::printf("    our spawn tick %d, the server's newest tick %u, alive %d, man down %d\n",
                          self->second.spawnAtTick ? static_cast<int>(*self->second.spawnAtTick) : -1,
                          world.newestPacketTick(), self->second.alive.value_or(false) ? 1 : 0,
                          self->second.manDown.value_or(false) ? 1 : 0);
            }
            break;
          }
          case obf2::net::bf2::JoinStep::Ready:
          case obf2::net::bf2::JoinStep::Done:
            sent = false;
            break;
        }
        if (sent) join.commit(now);
        if (!sent || *todo == obf2::net::bf2::JoinStep::Group) break;
      }

      // A request the player makes outside the join chain. `NESuicide` travels
      // the same way as the chain's own events — `PostRemoteEvent` in the
      // network category — and the server answers it with `NEPlayerDead`.
      if (suicideRequested) {
        suicideRequested = false;
        link.queue(obf2::net::bf2::postRemoteEvent(obf2::net::bf2::kNetworkCategory,
                                                   obf2::net::bf2::kNetSuicide));
        std::printf("  [%6.2f s] step: suicide\n", elapsed());
      }

      // Report the server’s spawn countdown separately from delivery latency, and
      // our own squad, as our player's state says, whenever it changes.
      if (const auto self = world.players().find(static_cast<std::uint32_t>(world.ownPlayer()));
          self != world.players().end()) {
        const int squad = static_cast<int>(self->second.squad.value_or(0));
        const bool leader = self->second.squadLeader;
        if (squad != reportedSquad || leader != reportedLeader) {
          std::printf("  our squad: %d%s\n", squad, leader ? " (leader)" : "");
          reportedSquad = squad;
          reportedLeader = leader;
        }
        // When the server lets us spawn (`spawnAtTick`, 0x20; the original's
        // spawn screen counts it down): the wait after DONE is this, not ours.
        if (self->second.spawnAtTick && *self->second.spawnAtTick != reportedSpawnAt) {
          reportedSpawnAt = *self->second.spawnAtTick;
          const std::uint32_t now = world.newestPacketTick();
          std::printf("  [%6.2f s] server: we may spawn at tick %u (newest packet tick %u, %.1f s "
                      "away)\n",
                      elapsed(), reportedSpawnAt, now,
                      reportedSpawnAt > now ? (reportedSpawnAt - now) / 30.0 : 0.0);
        }
      }

      // Whatever events wait go now, in one data packet with no actions; an
      // action packet carries any that are queued after this (`sendAction`).
      //
      // Acknowledgements still need an outgoing packet when no action has gone
      // out at the connection's 20 Hz pace. A confirmed spawn or a change of
      // controlled object can leave us between action streams. Without them the server heard from us at the
      // pings alone, its window of unconfirmed event blocks (15) filled with the
      // bots' deaths and spawns, and the spawn it sent us waited seconds behind
      // them.
      {
        const auto nowSent = std::chrono::steady_clock::now();
        const bool due = nowSent - lastDataSentAt >= std::chrono::milliseconds(50);
        if (link.canSend() && (link.hasEventsToSend() || (due && answered))) {
          socket->send(obf2::net::bf2::writeDataPacket(id, link, nullptr));
          lastDataSentAt = nowSent;
        }
      }

      const auto more = socket->receive(timeoutMs);
      if (!more) {
        if (timeoutMs > 0 && !sentConnectionType) {
          link.queue(obf2::net::bf2::connectionTypeEvent(connectionType));
          sentConnectionType = true;
          std::printf("  ConnectionTypeEvent sent: %u\n", connectionType);
        }
        return false;
      }
      const auto parsed = obf2::net::bf2::readPacket(*more);
      if (!parsed) return true;
      lastPacketAt = std::chrono::steady_clock::now();
      if (recording != nullptr && answered && !parsed->challenge) {
        const auto length = static_cast<std::uint32_t>(more->size());
        std::fwrite(&length, sizeof(length), 1, recording);
        std::fwrite(more->data(), 1, more->size(), recording);
      }

      switch (parsed->kind) {
        case obf2::net::bf2::PacketKind::Disconnect:
          onServerDisconnect(parsed->disconnectReason);
          return false;
        case obf2::net::bf2::PacketKind::PingRequest: {
          replyToPing(*parsed);
          break;
        }
        case obf2::net::bf2::PacketKind::Data: {
          // The engine's own gate: a repeated or stale number is dropped whole
          // (`handleDataPacket`), and the acknowledgement it carries counts.
          if (parsed->extended && !link.acceptData(*parsed->extended)) {
            ++droppedDuplicates;
            break;
          }
          ++dataPackets;
          dataBytes += more->size();
          lastPacketMs = std::chrono::duration<float, std::milli>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
          if (firstPacketMs == 0.0f) firstPacketMs = lastPacketMs;
          if (const auto paced = obf2::net::bf2::readGhostHeader(*more)) {
            if (previousPacketTick != 0 && paced->time > previousPacketTick) {
              const int gap = static_cast<int>(paced->time - previousPacketTick);
              packetGapSum += gap;
              packetGapMax = std::max(packetGapMax, gap);
              ++packetGaps;
            }
            previousPacketTick = paced->time;
          }

          if (const auto flag = obf2::net::bf2::ghostFlag(*more)) {
            if (*flag) ++ghostFlagSet; else ++ghostFlagClear;
          } else {
            ++ghostUnparsed;
          }
          // The ghost stream stopping. Seen live: the server spawned us, kept
          // sending events, and set the ghost flag no more — no world, no clock, our
          // actions unanswered. One cause is known: a round reset we did not answer
          // (`NEReset`, above). The line carries what the round said, so another
          // cause shows itself too. It fires for any silence over 5 s once the
          // player base is sent, and again after the stream comes back.
          {
            const auto at = std::chrono::steady_clock::now();
            if (const auto flag = obf2::net::bf2::ghostFlag(*more); flag && *flag) {
              lastGhostAt = at;
              if (ghostStallReported) {
                std::printf("  ghost stream is back\n");
                ghostStallReported = false;
              }
            }
            const auto since = lastGhostAt ? *lastGhostAt : databaseSentAt.value_or(at);
            if (databaseSentAt && !ghostStallReported && at - since > std::chrono::seconds(5)) {
              ghostStallReported = true;
              std::printf("  NO GHOST STREAM for 5 s (%s): flag set %d, cleared %d, events %d; "
                          "game status %d, round state %d, start simulation %s, resets %d, "
                          "join step '%s', spawned %s, unanswered %zu\n",
                          lastGhostAt ? "it stopped" : "it never began", ghostFlagSet,
                          ghostFlagClear, eventCount, gameStatus, beginRoundState,
                          simulationStarted ? "yes" : "no", roundResets,
                          obf2::net::bf2::joinStepName(join.step()), playerSpawned ? "yes" : "no",
                          sent.size());
            }
          }
          // The controlled-object header gives the object's ID and the
          // compression reference point for the packet (see bf2_events.h).
          const auto state = obf2::net::bf2::readControlObjectState(*more,
              [this](std::uint16_t id) { return soldierInventorySize(id); });
          if (state) {
            if (controlStates < 3) {
              std::printf("  controlled state: reference %.1f %.1f %.1f (counter %d, object %u)\n",
                          state->compressionReference.x, state->compressionReference.y,
                          state->compressionReference.z, state->counter, state->networkId);
            }
            ++controlStates;
            if (!state->isSoldier && playerSpawned && state->networkId != cameraObject &&
                vehicleRootOf(ourSoldier) != 0 &&
                vehicleRootOf(ourSoldier) == vehicleRootOf(state->networkId)) {
              acknowledgeActions(state->counter);
              // The game tick, as for our soldier below: the packet's server tick
              // plus one per action not yet answered (`FUN_004d4b30`, 0x4d4bc9 and
              // 0x4d4c15 — the controlled object's state, whatever it is). Without
              // it a seated player's clock ran on our actions alone and drifted
              // ahead of the server's, dragging every ghost further into
              // extrapolation.
              if (const auto header = obf2::net::bf2::readGhostHeader(*more); header && !sent.empty()) {
                world.setGameTick(header->time + static_cast<std::uint32_t>(sent.size()));
              }
            }
            // The compression reference point for the whole stream that follows.
            compressionReference = state->compressionReference;
            // Before we play a soldier there are no actions, and 0x4d4b30 leaves the
            // tick alone; the original's tick then comes from somewhere not found.
            // Ours: the packet's server tick. Not reversed.
            if (sent.empty() || !playerSpawned) {
              if (const auto header = obf2::net::bf2::readGhostHeader(*more)) {
                world.setGameTick(header->time);
              }
            }
            // Our soldier's own state, and the replay of what the server has not
            // played yet on top of it (`reconcile`, `FUN_004d4b30`).
            if (state->soldier && playerSpawned && state->networkId == ourSoldier &&
                bodyReady && placedSoldier == ourSoldier) {
              const auto& s = *state->soldier;
              const float predictedYaw = yaw();
              applySoldierSync(*state);
              reconcile(s, state->counter);
              // The game tick: this packet's server tick plus one per action played
              // again (`FUN_004d4b30`, 0x4d4bc9 and 0x4d4c15; bf2_world.h).
              if (const auto header = obf2::net::bf2::readGhostHeader(*more); header && !sent.empty()) {
                const std::uint32_t wanted = header->time + static_cast<std::uint32_t>(sent.size());
                // The measure for the jerking of other players: they are drawn at our
                // clock minus `GSInterpolationTime`, so a clock that leaps forward
                // drags every ghost along its velocity by the same leap.
                const std::int64_t jump =
                    static_cast<std::int64_t>(wanted) - static_cast<std::int64_t>(world.gameTick());
                if (jump > 2 || jump < -2) {
                  std::printf("  clock: %+lld ticks (%u -> %u, packet %u, unanswered %zu)\n",
                              static_cast<long long>(jump), world.gameTick(), wanted, header->time,
                              sent.size());
                }
                world.setGameTick(wanted);
              }
              // The look chain's measure (`--look-at`): the server's angles, our
              // prediction before the replay and after it. Printed when they change.
              char line[256];
              std::snprintf(line, sizeof(line),
                            "server body %.2f aim %.2f 0x8 %.2f pitch %.2f; ours %.2f -> %.2f %.2f",
                            s.bodyYaw.value_or(-999.0f), s.aimYaw.value_or(-999.0f),
                            s.angle8.value_or(-999.0f), s.pitch.value_or(-999.0f), predictedYaw,
                            yaw(), pitch());
              if (lastLookReport != line) {
                std::printf("  look: %s (counter %d, tick %u, unanswered %zu)\n", line,
                            state->counter, actionTick, sent.size());
                lastLookReport = line;
              }
            }
            // The server states the controlled object's number directly. But the
            // controlled object is not always a soldier: before spawning it is the
            // spawn screen's camera (number 257 on Dalian, with the position from
            // `setBeforeSpawnCamera`). The engine tells them apart by calling
            // `getSoldier` right after `getObject`, and we cannot do that yet — so
            // for now we only check the number against the enter event rather than
            // replacing it.
            // Before the first spawn the controlled object is the spawn screen's
            // camera, and it is the same object again after every death: on the
            // live server the control state names 258 before the first spawn and
            // 258 again the moment `NESuicide` is answered, one packet before
            // `NEPlayerDead`. So it is remembered, and never taken for a soldier.
            if (!playerSpawned && cameraObject == 0) cameraObject = state->networkId;
            if (state->networkId != controlObject) {
              controlledVehicleBaselines = {};
              controlledVehicleTick = 0;
              controlledHullTrack = {};
              controlObject = state->networkId;
              std::printf("  controlled object: %u%s\n", controlObject,
                          (ourSoldier != 0 && controlObject != ourSoldier) ? " (not our soldier!)"
                                                                          : "");
            }
            // After spawning the controlled object is our soldier. The enter event
            // says the same, but it comes once per game and may not arrive; and
            // without the number we send no action stream — and then the server
            // stops sending us state, because it has nothing to answer.
            if (playerSpawned && controlObject != 0 && controlObject != cameraObject &&
                state->isSoldier && !vehicleDismountPending && ourSoldier != controlObject) {
              ourSoldier = controlObject;
              // A different soldier than the body was built for: a respawn whose
              // `NEPlayerDead` we missed or that arrived out of order. The same
              // rule — a new soldier gets a new body.
              if (bodyReady && placedSoldier != ourSoldier) bodyReady = false;
              std::printf("  our soldier by the controlled-object state: %u\n", ourSoldier);
            }
            // The body starts from the point the server named when it created the
            // soldier; after that only the prediction moves it. The server's own
            // position is read (above) and measured against it, not adopted — the
            // replay of unanswered actions is not reversed. Debt, not a decision.
            // Only after `NEPlayerSpawned`: before spawning we have no soldier,
            // and the enter event happens for other players too.
            if (!bodyReady && playerSpawned && !vehicleDismountPending && ourSoldier != 0 && state->isSoldier) {
              const auto born = objects.find(ourSoldier);
              // The creation position is the pivot, as every state's is: measured on
              // the live server, a soldier created at 163.75 over terrain 162.50 is
              // stood at 163.4971 by his first state, falling at 2.843 m/s. Placed
              // there, our body falls the same way; placed at a later state with no
              // velocity it does not, and the next state corrects it by ~0.18 m.
              // The state's own position stands in only when no creation came.
              if (born != objects.end()) {
                placeSoldier(born->second);
              } else if (state->soldier && state->soldier->position) {
                placeSoldier(*state->soldier->position);
              }
            }
          }
          if (const auto ghost = obf2::net::bf2::readGhostHeader(*more)) {
            ++ghostPackets;
            // The "there is a controlled-object state" flag is the most direct
            // sign that the server gave us a soldier: it means the packet carries
            // the state of the very object we control.
            if (ghost->controlObjectState) ++ghostControlled;
            if (ghostPackets <= 3) {
              std::printf("  ghosts: time %u, records %u%s\n", ghost->time, ghost->records,
                          ghost->controlObjectState ? ", there is a controlled-object state" : "");
            }
          }

          // The world's state comes from **every** data packet, not only from those
          // with ghosts: players and objects arrive as events long before the first
          // record of the stream. The parsing lives in
          // `obf2::net::bf2::WorldView` (`src/net/src/bf2_world.cpp`).
          //
          // We parse every event in the packet: by the size table each can be
          // skipped by exactly its length, so unfamiliar types do not throw off the
          // parsing of the ones after them. The packet's block is then handed to
          // the link, which gives back the blocks now due in their order
          // (`GameEventManager::processReceivedPacket`): a block that overtook a
          // lost one waits for its resend, a repeat is dropped. The world and the
          // session both see that ordered sequence, events before ghosts.
          obf2::net::bf2::EventWalk walk;
          std::vector<obf2::net::bf2::Event> packetEvents;
          {
            auto read = obf2::net::bf2::readEvents(*more, &walk);
            if (walk.hasBlock) {
              for (auto& block : link.receiveBlock(walk.block, std::move(read))) {
                for (auto& event : block) packetEvents.push_back(std::move(event));
              }
            } else {
              packetEvents = std::move(read);
            }
          }
          {
            const int before = world.positionUpdates();
            const int detonationsBefore = world.detonationCount();
            const int oldTeam = world.ownTeam();
            world.feedEvents(packetEvents);
            world.feedGhosts(*more);
            if (oldTeam > 0 && world.ownTeam() != oldTeam) resetCommanderState();
            if (const auto state = obf2::net::bf2::readControlObjectState(*more);
                state && !state->isSoldier) {
              const auto header = obf2::net::bf2::readGhostHeader(*more);
              if (header) updateControlledVehicle(*more, *state, header->time);
            }
            positionUpdates += world.positionUpdates() - before;
            syncMovableCollision();
            const auto detonations = std::span(world.detonations());
            const auto newDetonations = static_cast<std::size_t>(world.detonationCount() - detonationsBefore);
            for (const auto& detonation : detonations.last(std::min(detonations.size(), newDetonations))) {
              if (++detonationsLogged > 30) continue;
              const std::string* name = templateNumbers.nameOf(detonation.templateId);
              std::printf("  DETONATION object %u (%s) at %.2f %.2f %.2f, number %d, vector "
                          "%.2f %.2f %.2f, target %d\n",
                          static_cast<unsigned>(detonation.object),
                          name != nullptr ? name->c_str() : "?", detonation.position.x,
                          detonation.position.y, detonation.position.z, detonation.number,
                          detonation.vector.x, detonation.vector.y, detonation.vector.z,
                          detonation.target ? static_cast<int>(*detonation.target) : -1);
            }
          }
          // A walk that breaks loses every event after the one it broke on, and the
          // ghost stream behind them — a lost `NEReset` stalls the whole session.
          // Each type that breaks it is said once, by name.
          if (walk.brokeOn && brokenEventTypes.insert(*walk.brokeOn).second) {
            const auto name = obf2::net::bf2::eventName(*walk.brokeOn);
            std::printf("  EVENT WALK BROKE on type %u %.*s: %u of %u events read, the rest of "
                        "the packet lost (its length is not known to us)\n",
                        *walk.brokeOn, static_cast<int>(name.size()), name.data(), walk.read,
                        walk.declared);
          }
          if (walk.brokeOn) ++brokenWalks;
          for (const auto& event : packetEvents) {
            ++eventCount;
            if (event.block) {
              const auto done = blocks.feed(*event.block);
              if (done && done->first == net::bf2::kServerInfoBlock) {
                allowExternalViews = net::bf2::readServerExternalViews(done->second).value_or(false);
                serverMatchOptions = net::bf2::readServerMatchOptions(done->second);
                if (const auto head = net::bf2::parseServerInfo(done->second)) {
                  serverName = head->gameName;
                  serverWelcome = head->welcome;
                  votingEnabled = head->votingEnabled.value_or(false);
                  serverSettings = head->settings;
                  std::printf("  server: name '%s', welcome lines %zu, voting %s\n",
                              serverName.c_str(), serverWelcome.size(),
                              head->votingEnabled ? (*head->votingEnabled ? "on" : "off") : "?");
                  if (const auto& s = head->settings) {
                    std::printf("  server settings: rounds per map %d, spawn time %d s, time limit %d s, "
                                "ticket ratio %d, team ratio %d, auto-balance %d, global unlocks %d, "
                                "no vehicles %d, co-op bots %d%% %d at %d\n",
                                s->roundsPerMap, s->spawnTime, s->timeLimit, s->ticketRatio,
                                s->teamRatioPercent, s->autoBalanceTeam, s->useGlobalUnlocks, s->noVehicles,
                                s->coopBotRatio, s->coopBotCount, s->coopBotDifficulty);
                  }
                }
              }
              if (done && seenBlocks.insert(done->first).second) {
                std::printf("  block %u: %zu bytes\n", done->first, done->second.size());
                if (done->first == obf2::net::bf2::kServerInfoBlock) sendClientInfoIfReady();
              }
              // An experiment: acknowledge an assembled block with a NEDataBlockReady
              // event. The real client apparently does this — the server keeps its own
              // record of what the client has already received.
              if (done && args.blockReady) {
                link.queue(obf2::net::bf2::postRemoteEvent(
                    obf2::net::bf2::kNetworkCategory, obf2::net::bf2::kNetDataBlockReady,
                    static_cast<std::int32_t>(done->first)));
                std::printf("  block %u assembled, acknowledged\n", done->first);
              }
              // Block 2 is the real MapInfo. From it we take the challenge number:
              // the server picks it when it loads the level, and it is against that
              // line of the fingerprints that it checks our content check.
              if (done && done->first == net::bf2::kEndOfRoundInfoBlock) {
                endOfRoundInfo = net::bf2::parseEndOfRoundInfo(done->second);
                std::printf("  [%6.2f s] END-OF-ROUND SUMMARY: %zu bytes, %s\n",
                            elapsed(), done->second.size(), endOfRoundInfo ? "decoded" : "invalid");
              }
              // Block 5 is the server's rotation (`MapList`); it only tells us the
              // map's size, which the level's layer is chosen by.
              if (done && done->first == obf2::net::bf2::kMapListBlock) {
                if (auto list = obf2::net::bf2::parseMapList(done->second)) {
                  std::printf("  server: map rotation of %zu, playing entry %d\n",
                              list->entries.size(), list->current);
                  for (std::size_t i = 0; i < list->entries.size(); ++i) {
                    const auto& entry = list->entries[i];
                    std::printf("    %zu. %s %s %d\n", i, entry.levelName.c_str(),
                                entry.gameMode.c_str(), entry.size);
                  }
                  mapList = std::move(*list);
                } else {
                  std::printf("  server: the map rotation (block 5) did not parse\n");
                }
              }
              // Block 2 is the real `MapInfo`: the level the client loads
              // (`GameClient::handleDataBlock` case 2) and the challenge number —
              // the server picks it when it loads the level, and it is against that
              // line of the fingerprints that it checks our content check. A second
              // one while we play is the next map (`GameServer::loadPath` →
              // `clientLoadLevel(-1)`).
              if (done && done->first == obf2::net::bf2::kMapInfoNetBuffer) {
                if (const auto net = obf2::net::bf2::parseMapInfoNetBuffer(done->second)) {
                  if (levelReady) leaveLevel(net->levelName);
                  std::printf("  map info: %s / %s, content challenge %d\n",
                              net->levelName.c_str(), net->gameMode.c_str(), net->challengeOrdinal);
                  if (args.ordinal < 0) blockOrdinal = net->challengeOrdinal;
                  receivedContentOrdinal = net->challengeOrdinal >= 0;
                  commanderEnabled = net->commanderEnabled;
                  if (!net->levelName.empty()) {
                    loadServerLevel(net->levelName, net->gameMode);
                  }
                }
              }
              continue;
            }
            noteSquadEvent(event);
            if (event.vote) receiveVote(*event.vote);
            if (event.voiceSession) voiceSession = event.voiceSession;
            // The HUD's medal case (BF2.exe 0x759e50, HUD event 0x27) shows an
            // award only when the event's player is the local one.
            if (event.medal && static_cast<int>(event.medal->player) == world.ownPlayer()) {
              awardNotices.push_back({false, event.medal->id, event.medal->level, 0});
            }
            if (event.rank && event.rank->kind == 1 && static_cast<int>(event.rank->player) == world.ownPlayer()) {
              awardNotices.push_back({true, 0, 0, event.rank->rank});
            }
            if (event.radioCall) receiveRadio(*event.radioCall);
            if (event.squadName) {
              std::printf("  squad named: team %u squad %u '%s' by player %u\n", event.squadName->team,
                          event.squadName->squad, event.squadName->name.c_str(),
                          event.squadName->player);
            }
            if (event.squadPrivate) {
              std::printf("  squad lock: team %u squad %u %s\n", event.squadPrivate->team,
                          event.squadPrivate->squad, event.squadPrivate->isPrivate ? "locked" : "open");
            }
            if (event.stringBlock) {
              // `StringBlockEvent::executeClient` → the connection's `StringManager`
              // (chat_string.h); a completed string is `GameClient::handleEvent`
              // case 11's `outputChatString` — the application takes `chats`.
              const auto& block = *event.stringBlock;
              if (block.isNew) {
                if (!chatStrings.begin(block.size)) {
                  std::printf("  chat: a string announced while another assembles — refused\n");
                }
              } else {
                bool refused = false;
                if (auto done = chatStrings.add(block.chunk, &refused)) {
                  std::printf("  [%6.2f s] CHAT: channel %d, type %d, sender %d, target %d, flags %d: "
                              "%s\n",
                              elapsed(), done->channel, done->type, done->sender, done->target,
                              done->flags, done->text.c_str());
                  chats.push_back(std::move(*done));
                } else if (refused) {
                  std::printf("  chat: a chunk of %zu bytes refused (no string, or past its size)\n",
                              block.chunk.size());
                }
              }
              continue;
            }
            if (event.killedBy) {
              // `KilledByEvent::executeClient`: `ECGameLogic 3` to the HUD's kill
              // feed (the application drains `kills`), and the victim's armour's
              // last hit bone and direction — the ragdoll's push, not ours yet.
              const auto& kill = *event.killedBy;
              const std::string* weapon = templateNumbers.nameOf(kill.weaponTemplate);
              const std::string* vehicle = templateNumbers.nameOf(kill.vehicleTemplate);
              std::printf("  [%6.2f s] KILL: player %u killed player %u%s, weapon %u (%s), vehicle %u "
                          "(%s), bone %u\n",
                          elapsed(), kill.killer, kill.victim, kill.killerAlive ? "" : " (no killer)",
                          kill.weaponTemplate, weapon != nullptr ? weapon->c_str() : "?",
                          kill.vehicleTemplate, vehicle != nullptr ? vehicle->c_str() : "?",
                          kill.lastHitBone);
              kills.push_back(kill);
              if (onKill) onKill(kill);
              ++killCount;
              // Who the death camera turns to: the one who hit us last, never
              // ourselves (`Soldier`'s death, OpenBF2 Soldier.cpp: `setTracePlayerId(
              // armor->getLastHitPlayer())` when he is alive and not the occupant).
              if (world.ownPlayer() >= 0 &&
                  kill.victim == static_cast<std::uint32_t>(world.ownPlayer())) {
                if (kill.killerAlive && kill.killer != kill.victim) ++ownKilledByOthers;
                if (playerSpawned) announceOwnDeath();
                tracePlayer = kill.killerAlive && kill.killer != kill.victim
                                  ? std::optional<std::uint32_t>(kill.killer)
                                  : std::nullopt;
              }
              continue;
            }
            if (event.endOfRound) {
              endOfRound = *event.endOfRound;
              clearInput();
              std::printf("  [%6.2f s] END OF ROUND: winner team %d, victory type %d, rounds "
                          "left on this map %d\n",
                          elapsed(), endOfRound->winner, endOfRound->victoryType,
                          endOfRound->roundsLeft);
              continue;
            }
            if (event.beginRound) {
              beginRoundState = static_cast<int>(event.beginRound->state);
              beginRoundNextTick = event.beginRound->nextChangeTick;
              static const char* const kNames[] = {"not begun", "waiting for players",
                                                   "start countdown", "on"};
              std::printf("  round: %s (state %u), next change at tick %u\n",
                          event.beginRound->state < 4 ? kNames[event.beginRound->state] : "?",
                          event.beginRound->state, event.beginRound->nextChangeTick);
              continue;
            }
            if (event.remote) {
              const auto& remote = *event.remote;
              if (remote.category == obf2::net::bf2::kGameLogicCategory) {
                // `ClientGameLogic::handleEvent` (OpenBF2 ClientGameLogic.cpp): 1 is
                // the status, 6 the round reset. Everything else is logged, since
                // whatever we do not handle is a gap to find.
                if (const auto revived = obf2::net::bf2::readRevivedSoldier(remote)) {
                  resumeRevivedSoldier(*revived, state);
                } else if (remote.number == obf2::net::bf2::kGameLogicStatus && remote.value) {
                  gameStatus = *remote.value;
                  static const char* const kNames[] = {"?", "playing", "end of game", "pre-game",
                                                       "paused", "restart", "not connected"};
                  std::printf("  game status: %s (%d)\n",
                              gameStatus >= 0 && gameStatus <= 6 ? kNames[gameStatus] : "?",
                              gameStatus);
                } else if (remote.number == 8 && remote.value == world.ownPlayer() &&
                           remote.data.size() == 8 &&
                           std::ranges::all_of(std::span(remote.data).subspan(4),
                                               [](auto b) { return b == 0xff; })) {
                  // ServerGameLogic::selectTeam sends the player ID and -1 on refusal.
                  teamSwitchRefused = true;
                } else if (remote.number == obf2::net::bf2::kGameLogicReset) {
                  // The client's half of `ServerGameLogic::reset`: every player is
                  // reset (`GameLogic::resetAllPlayers`, `Player::reset` clears the
                  // spawn group), every dynamic object goes. Our side: the soldier
                  // is gone and the spawn screen has to be answered again.
                  resetRound();
                } else {
                  std::printf("  NOT HANDLED: game logic event %u%s\n", remote.number,
                              remote.value ? (" = " + std::to_string(*remote.value)).c_str() : "");
                }
                continue;
              }
              if (remote.category == obf2::net::bf2::kHudCategory) {
                // The HUD's events. 64 and 65 (the capture lines) go to the HUD;
                // every other kind is logged once per session, by name, so the
                // list of what the HUD misses builds itself from live runs.
                if ((remote.number == 64 || remote.number == 65) && remote.data.size() >= 8) {
                  const auto word = [&](std::size_t at) {
                    std::int32_t value = 0;
                    std::memcpy(&value, remote.data.data() + at, sizeof value);
                    return value;
                  };
                  controlPointHudEvents.push_back({remote.number == 64, word(0), word(4)});
                  continue;
                }
                // The kinds acted on elsewhere: 16 (the squad invitation) and 43
                // (a unit spotted) in the world (bf2_world.cpp), 33..35, 40..42,
                // 74, 75 and 83 by receiveCommanderHud, 46..50 by
                // receiveSpecialistCall.
                const auto number = remote.number;
                const bool handled = number == 16 || number == 43 || (number >= 33 && number <= 35) ||
                                     (number >= 40 && number <= 42) || (number >= 46 && number <= 50) ||
                                     number == 74 || number == 75 || number == 83;
                if (!handled && unhandledHud.insert(remote.number).second) {
                  const char* name = obf2::net::bf2::hudEventName(remote.number);
                  std::printf("  NOT HANDLED: HUD event %u %s%s (first of its kind)\n",
                              remote.number, name != nullptr ? name : "(unregistered)",
                              remote.value ? (" = " + std::to_string(*remote.value)).c_str() : "");
                }
                if (!handled) ++unhandledHudCount;
                receiveCommanderHud(remote);
                receiveSpecialistCall(remote);
                // `ECHudHECommanderInvitation` (35, hudEventName): the server offers
                // the command to the player its value names.
                if (remote.number == 35) {
                  commanderOffer = remote.value == world.ownPlayer();
                  if (commanderOffer) std::printf("  COMMANDER: offer received\n");
                }
                continue;
              }
              if (remote.category != obf2::net::bf2::kNetworkCategory) {
                std::printf("  NOT HANDLED: remote event category %u, number %u%s\n",
                            remote.category, remote.number,
                            remote.value ? (" = " + std::to_string(*remote.value)).c_str() : "");
                continue;
              }
              if (remote.category == obf2::net::bf2::kNetworkCategory) {
                std::printf("  server: event %u%s\n", remote.number,
                            remote.value ? (" = " + std::to_string(*remote.value)).c_str() : "");
                // Both events go to every client and name the player they are about
                // (RemoteEvent in bf2_events.h). Another player's are not ours.
                const bool aboutUs =
                    !remote.value || ourPlayer < 0 || *remote.value == ourPlayer;
                if (remote.number == obf2::net::bf2::kNetSelectSpawnGroup && !remote.value) {
                  spawnSelectionRejected = true;
                }
                if (!aboutUs && (remote.number == obf2::net::bf2::kNetPlayerSpawned ||
                                 remote.number == obf2::net::bf2::kNetPlayerDead)) {
                  continue;
                }
                // `GameClient::handleEvent` (OpenBF2 GameClient.cpp; `BF2.exe` 0x4d61c0,
                // jump table 0x4d6734). 3: start running, no answer. 4: the server
                // pushed the database — answer 4 (0x4d6278); the join sends it.
                // 5: a round reset — answer 5 at once (0x4d62ff), or the server
                // ghosts nothing to us and plays none of our actions again.
                if (remote.number == obf2::net::bf2::kNetDatabaseComplete) {
                  join.setServerDatabaseSent();
                }
                if (remote.number == obf2::net::bf2::kNetStartSimulation) {
                  simulationStarted = true;
                }
                if (remote.number == obf2::net::bf2::kNetReset) {
                  link.queue(obf2::net::bf2::postRemoteEvent(obf2::net::bf2::kNetworkCategory,
                                                             obf2::net::bf2::kNetReset));
                  ++roundResets;
                  // The id comparison the original makes (its own highest network id
                  // against the server's) is not ours: we keep no id allocator.
                  std::printf("  ROUND RESET by the server (highest network id %d): answered\n",
                              remote.value.value_or(-1));
                  // The game-logic reset (category 0, 6) comes first; if it was
                  // missed, this is the same reset.
                  resetRound();
                  continue;
                }
                // 6 from the server: "choose again". `ServerGameLogic::uPlayingSpawning`
                // (Linux 0x4ab5a0) cleared our group (`setSpawnGroup(0)`, 0x4ab66a)
                // because it is gone or refuses a human, and sent this without data
                // (0x4ab696). The client posts `ECGame 7` for its local player
                // (`GameClient::handleEvent`, OpenBF2 GameClient.cpp, case 6); no HUD
                // listener of it is reconstructed there, so what the screen shows is
                // not established. What is certain is the server's side: we have no
                // group any more, so our choice is made again and the next DONE sends
                // it — as after a round reset. Without this a second DONE sent nothing.
                if (remote.number == obf2::net::bf2::kNetSelectSpawnGroup) {
                  ++spawnRefusals;
                  std::printf("  [%6.2f s] THE SERVER REFUSED OUR SPAWN GROUP: choose again\n",
                              elapsed());
                  join.reopen();
                  continue;
                }
                if (remote.number != obf2::net::bf2::kNetDatabaseComplete &&
                    remote.number != obf2::net::bf2::kNetStartSimulation &&
                    remote.number != obf2::net::bf2::kNetPlayerSpawned &&
                    remote.number != obf2::net::bf2::kNetPlayerDead) {
                  std::printf("  NOT HANDLED: network event %u\n", remote.number);
                }
                if (remote.number == obf2::net::bf2::kNetPlayerSpawned) {
                  if (!playerSpawned) ownCombatFeedback.down = false;
                  playerSpawned = true;
                                std::printf("  [%6.2f s] THE PLAYER SPAWNED\n", elapsed());
                }
                // A life is over. Everything the prediction held belonged to that
                // soldier: its position, its velocity, whether it was standing.
                // The next life is a **new object** with its own creation
                // position, and until now the body was placed only once per
                // connection — `!bodyReady` — so on respawn the new soldier was
                // simulated from wherever the old one died, mid-air included.
                if (remote.number == obf2::net::bf2::kNetPlayerDead) {
                  if (playerSpawned) announceOwnDeath();
                  playerSpawned = false;
                  bodyReady = false;
                  vehicleDismountPending = false;
                  sent.clear();
                  clearInput();
                  swim = {};
                  bodyTicks = 0;
                                std::printf("  THE PLAYER DIED\n");
                }
              }
              continue;
            }
            if (event.removeSpawnGroup) {
              std::printf("  spawn group %u removed\n", *event.removeSpawnGroup);
              continue;
            }
            if (event.spawnGroup) {
              // The list itself is the world's (`WorldView::spawnGroups`); here it is
              // only reported. The position as the server packed it, with the level's world size
              // (GLSWorldSizeX) once the level is known.
              const auto& group = *event.spawnGroup;
              const float worldSize = spawnWorldSize;
              std::printf(
                  "  spawn group: number %u, team %u, network %u, active %d, bots only %d, "
                  "selectable %d, position %.0f %.0f\n",
                  group.id, group.team, group.networkId, group.active ? 1 : 0, group.aiOnly ? 1 : 0,
                  group.selectable ? 1 : 0,
                  obf2::net::bf2::spawnGroupWorldPos(group.worldX, worldSize),
                  obf2::net::bf2::spawnGroupWorldPos(group.worldZ, worldSize));
              continue;
            }
            if (event.object) {
              ++objectCount;
              if (!event.object->position) continue;
              const auto& at = *event.object->position;
              // The positions the server named for us. From them we take where to look
              // from: we do not know our own soldier yet, while the flags the server
              // sends at once — and it is next to them that the player appears.
              objects[event.object->networkId] = at;
              markIfControlPoint(event.object->networkId, at);
              if (known.empty()) {
                if (objectCount <= 3) {
                  std::printf("  object: template %u, id %u, position %.1f %.1f %.1f\n",
                              event.object->templateId, event.object->networkId, at.x, at.y, at.z);
                }
                continue;
              }
              const KnownObject* match = nearestKnown(known, at);
              if (match == nullptr) {
                // An object that is not in the level's placement is something alive: another
                // player's soldier or a vehicle the server created while in the game.
                // What exactly it is we do not know yet: matching a template number to a
                // name is not worked out. So we remember the position and show a
                // placeholder.
                std::printf("  not recognised: template %u @ %.1f %.1f %.1f\n",
                            event.object->templateId, at.x, at.y, at.z);
                continue;
              }

              auto found = checked.find(match->name);
              if (found == checked.end()) {
                const DrawStage stage =
                    drawabilityOf ? drawabilityOf(match->name) : DrawStage::NoTemplate;
                found = checked.emplace(match->name, stage).first;
                ++stageCounts[stage];
              }
              // Every created object once, with the number the server gave its
              // template: the pairs (number, what stands there) are the raw
              // material for the template table the protocol debt asks for.
              std::printf("  created: template %5u  id %5u  at %-44s %s\n",
                          event.object->templateId, event.object->networkId, match->name.c_str(),
                          std::string(drawStageName(found->second)).c_str());
            }
            if (event.player) {
              playerTeam[event.player->id] = static_cast<int>(event.player->team);
              std::printf("  player: %s (id %u, team %u)\n",
                          event.player->name.c_str(), event.player->id, event.player->team);
              // We are the player whose id is our connection id (bf2_world.h,
              // setOwnConnection). It used to be the name's tail, and a stale session
              // of ours kept "OpenBF2" while this one became "OpenBF2_0": we took the
              // stale id, and ignored our own `NEPlayerSpawned` — the "pressed DONE
              // quickly and did not appear".
              if (ourPlayer < 0 && static_cast<int>(event.player->id) == static_cast<int>(id)) {
                ourPlayer = static_cast<int>(event.player->id);
                ourTeam = static_cast<int>(event.player->team);
                std::printf("  that is us: id %d, team %d\n", ourPlayer, ourTeam);
              }
            }
            // Who controls what. A soldier in BF2 is "occupied" like a vehicle, and it
            // is with this event that the server says which object is ours.
            if (event.enter) {
              if (const auto seat = vehicleSeatOf(event.enter->object)) {
                std::printf("  vehicle seat %u (%.*s), vehicle %u\n", event.enter->object,
                            static_cast<int>(seat->templateName.size()), seat->templateName.data(),
                            seat->parent);
              }
              objectOwner[event.enter->object] = event.enter->player;
              if (ourPlayer >= 0 && static_cast<int>(event.enter->player) == ourPlayer) {
                if (ourSoldier != event.enter->object) {
                  bodyReady = false;
                  swim = {};
                  eyeKnown = false;
                  poseCameraKnown = false;
                  // A new soldier is a new `SprintState` (its constructor, Linux
                  // 0x43de70: stamina 1, not sprinting); its constants come from
                  // his template with the pose cameras (`takeSoldierTemplate`).
                  sprint = {};
                              }
                ourSoldier = event.enter->object;
                const auto vehicle = vehicleRootOf(ourSoldier);
                if (vehicle) vehicleDismountPending = true;
                std::printf("  our object: %u (vehicle root %u)\n", ourSoldier, vehicle);
              } else {
                std::printf("  player %u occupied object %u (team %d)\n", event.enter->player,
                            event.enter->object, teamOf(event.enter->player));
              }
            }
            if (event.exitPlayer && ourPlayer >= 0 &&
                static_cast<int>(*event.exitPlayer) == ourPlayer) {
              ourSoldier = 0;
              pendingPresses &= ~obf2::net::bf2::kPositionSelectMask;
              std::printf("  we left the object\n");
            }
          }
          // Apply the controlled soldier's exit transform after the seat events in
          // this packet. The creation transform belongs to the original spawn.
          if (state) resumeDismountedSoldier(*state);
          if (playerSpawned && !bodyReady && !vehicleDismountPending &&
              ourSoldier != 0 && !vehicleRootOf(ourSoldier)) {
            if (const auto born = objects.find(ourSoldier); born != objects.end()) {
              placeSoldier(born->second);
            }
          }
          if (parsed->challenge) {
            ++challenges;
            if (!answered) {
              std::printf("  challenge event: mod %s\n", parsed->challenge->modDirectory.c_str());

              // The CD-key answer is the caller's (`Settings::answerChallenge`).
              // Without one the 73 bytes stay zero, as this client has always sent.
              const auto response = !args.answerChallenge
                  ? std::optional(obf2::net::bf2::ChallengeResponse{})
                  : !parsed->challenge->challenge.empty()
                  ? args.answerChallenge(parsed->challenge->challenge) : std::nullopt;
              if (!response) {
                failure = parsed->challenge->challenge.empty()
                    ? "The server sent an empty Battlefield 2 CD-key challenge."
                    : "The client could not answer the Battlefield 2 CD-key challenge.";
                std::fprintf(stderr, "%s\n", failure.c_str());
                socket.reset();
                return false;
              }

              if (!sentConnectionType) {
                link.queue(obf2::net::bf2::connectionTypeEvent(connectionType));
                sentConnectionType = true;
                std::printf("  ConnectionTypeEvent sent: %u\n", connectionType);
              }
              link.queue(obf2::net::bf2::challengeResponseEvent(*response));
              std::printf("  challenge reply sent\n");
              answered = true;
              sendClientInfoIfReady();
            }
          }
          break;
        }
        default:
          ++other;
          if (other <= 4) {
            std::printf("  another packet: type %d\n", static_cast<int>(parsed->kind));
          }
          break;
      }
      return true;
  }

  void report() {
    // The delivery: blocks of events sent and resent, our packets the server
    // never acknowledged, its packets dropped as repeats.
    std::printf("  delivery: event blocks sent %d, resent %d; our packets lost %d; duplicates "
                "dropped %d; events still queued %zu, blocks unconfirmed %d\n",
                link.blocksSent(), link.blocksResent(), link.packetsLost(), droppedDuplicates,
                link.queuedEvents(), link.unconfirmedBlocks());
    std::printf("  received blocks: repeats dropped %d, out of order %d, still held back %d\n",
                link.blocksRepeated(), link.blocksOutOfOrder(), link.blocksHeldBack());
    {
      const auto& score = world.score();
      std::printf("  score: records %d (read to their length %d); tickets %d / %d, bleeding "
                  "%d / %d, ticket state %d / %d, rounds won %d / %d%s\n",
                  world.scoreRecords(), world.scoreRecordsExact(), score.teams[0].tickets,
                  score.teams[1].tickets, score.teams[0].ticketBleed ? 1 : 0,
                  score.teams[1].ticketBleed ? 1 : 0, score.teams[0].ticketState,
                  score.teams[1].ticketState, score.teams[0].roundsWon, score.teams[1].roundsWon,
                  score.known ? "" : " (no record came)");
    }
    for (const auto& [id, point] : world.controlPoints()) {
      std::printf("  control point %u %s: records %d (read to their length %d), team %d, flag "
                  "team %d, neutral %d, take-over %.3f (%.3f a second), capture by 1/2 %d/%d, "
                  "capturing state %d\n",
                  id, point.templateName.c_str(), point.records, point.recordsExact, point.team,
                  point.flagTeam, point.neutral ? 1 : 0, point.takeOverCounter,
                  point.takeOverPerSecond, point.captureByTeam1 ? 1 : 0,
                  point.captureByTeam2 ? 1 : 0, point.capturingState);
    }
    std::printf("  projectiles: created %d, records %d (read whole to their length %d), "
                "detonations %d\n",
                world.projectilesCreated(), world.projectileRecords(),
                world.projectileRecordsExact(), world.detonationCount());
    std::printf("  maps: %d changes, playing %s; last end of round %s\n", mapChanges,
                levelName.c_str(),
                endOfRound ? ("winner team " + std::to_string(endOfRound->winner) + ", victory type " +
                              std::to_string(endOfRound->victoryType))
                                 .c_str()
                           : "none");
    std::printf("  destroyed by the server: objects %d, players %d\n", world.destroyedObjects(),
                world.destroyedPlayers());
    // The round as the server left it, and what of its talk we did not act on.
    std::printf("  round: game status %d, begin-round state %d, resets %d, spawn groups refused %d; "
                "HUD events not handled %d of %zu kinds; packets with a broken event walk %d (%zu types)\n",
                gameStatus, beginRoundState, roundResets, spawnRefusals, unhandledHudCount, unhandledHud.size(),
                brokenWalks, brokenEventTypes.size());
    const float listenedMs = lastPacketMs - firstPacketMs;
    const float listened = listenedMs > 0.0f ? listenedMs / 1000.0f : 0.0f;
    std::printf("  over %.1f seconds: pings %d (all answered), data packets %d (%zu bytes), "
                "other %d\n",
                listened, pings, dataPackets, dataBytes, other);
    // What the server's own pace is, in its ticks and in packets a second. The
    // connection type asks for twenty a second (type 5, `g_connectionTypes`
    // column +4), which is a gap of one and a half ticks.
    if (listened > 0.0f) {
      std::printf("  the server's pace: %.1f packets a second, %.1f ticks between them "
                  "(at most %d), over %d packets\n",
                  static_cast<float>(dataPackets) / listened,
                  packetGaps > 0 ? static_cast<float>(packetGapSum) / static_cast<float>(packetGaps)
                                 : -1.0f,
                  packetGapMax, packetGaps);
    }
    std::printf("  events parsed: %d, of them world objects: %d\n", eventCount, objectCount);
    std::printf("  packets with a ghost stream: %d, state updates: %d, distinct objects: %zu\n",
                ghostPackets, ghostRecords, ghostObjects.size());
    std::printf("  the ghost flag: set %d, cleared %d, not read %d\n", ghostFlagSet,
                ghostFlagClear, ghostUnparsed);
    std::printf("  packets with a controlled-object state: %d, parsed %d\n",
                ghostControlled, controlStates);
    if (corrections > 0) {
      const float n = static_cast<float>(corrections);
      std::printf("  corrections from the server: %d, divergence on average %.2f m, at most %.2f m\n",
                  corrections, correctionSum / n, correctionMax);
      std::printf("    per axis: x %.2f, y %.2f (signed), z %.2f\n", correctionAxis.x / n,
                  correctionAxis.y / n, correctionAxis.z / n);
      std::printf("    look: the replay moved the yaw %.2f degrees on average, at most %.2f\n",
                  yawCorrectionSum / n, yawCorrectionMax);
    }
    std::printf("  objects created in the game (other soldiers and vehicles): %zu, "
                "position updates from the ghost stream: %d\n",
                world.objects().size(), positionUpdates);
    std::printf("  simple objects' rotations read: %d, 1 long as read: %d\n", world.rotations(),
                world.rotationsUnit());
    if (world.rejected() > 0) {
      std::printf("  positions rejected as unreadable: %d\n", world.rejected());
    }
    // player_state.h: a record the layout reads right ends exactly at its length.
    std::printf("  player records: %d, read to exactly their length %d\n", world.playerRecords(),
                world.playerRecordsExact());
    std::printf("  spawn group records: %d, read to exactly their length %d\n",
                world.spawnGroupRecords(), world.spawnGroupRecordsExact());
    for (const auto& group : world.spawnGroups()) {
      if (!group.selectable) continue;
      std::printf("  spawn group %u at the end: team %u, squad %d, active %d, bots only %d\n",
                  group.id, group.team, group.squad, group.active ? 1 : 0, group.aiOnly ? 1 : 0);
    }
    for (const auto& [id, player] : world.players()) {
      if (player.stateRecords == 0) continue;
      std::printf("  player %u %s: records %d, alive %d, score %d, kills %d, deaths %d, "
                  "teamwork %d, ping %d, squad %d, rank %d\n",
                  id, player.name.c_str(), player.stateRecords, player.alive.value_or(false) ? 1 : 0,
                  player.score ? player.score->score : -1, player.score ? player.score->kills : -1,
                  player.score ? player.score->deaths : -1,
                  player.score ? player.score->teamwork : -1,
                  player.ping ? static_cast<int>(*player.ping) : -1,
                  player.squad ? static_cast<int>(*player.squad) : -1, player.rank.value_or(-1));
    }
    for (const auto& [id, object] : world.objects()) {
      if (object.soldierRecords == 0) continue;
      std::printf("  soldier %u's poses (records): stand %d, crouch %d, prone %d, swim %d, 4: %d\n",
                  id, object.poseRecords[0], object.poseRecords[1], object.poseRecords[2],
                  object.poseRecords[3], object.poseRecords[4]);
      std::string weapons;
      for (int item = 0; item < 12; ++item) {
        if (object.weaponRecords[item] == 0) continue;
        weapons += " " + std::to_string(item) + ":" + std::to_string(object.weaponRecords[item]);
      }
      std::printf("  soldier %u's weapon out (item index: records):%s; read to the end %d of %d, "
                  "stopped for want of his inventory size %d, ragdoll %d (exact %d, particles "
                  "%zu) (template %u)\n",
                  id, weapons.empty() ? " none read" : weapons.c_str(), object.complete,
                  object.soldierRecords, object.withoutInventory, object.ragdollRecords,
                  object.ragdollExact, object.ragdollParticles.size(), object.templateId);
      // Where his body lies: each particle, its distance from the first, and its
      // height over his last position, for a check that it is a body at all.
      for (const Vec3f& particle : object.ragdollParticles) {
        const Vec3f& first = object.ragdollParticles.front();
        std::printf("    ragdoll particle at %.2f %.2f %.2f: %.2f m from the first, %.2f above his "
                    "last position\n",
                    particle.x, particle.y, particle.z, obf2::length(particle - first),
                    particle.y - object.position.y);
      }
    }
    for (const auto& [id, object] : world.objects()) {
      if (object.team == 0 || object.updates == 0) continue;
      std::printf("  soldier %u's track: updates %d, travelled %.1f m, above the ground on average "
                  "%.2f m; records %d, with yaw %d, with velocity %d, read to the end %d, "
                  "yaw now %.1f\n",
                  id, object.updates, object.travelled,
                  object.aboveGround / static_cast<float>(object.updates), object.soldierRecords,
                  object.withYaw, object.withVelocity, object.complete,
                  object.yaw.value_or(-999.0f));
    }
    for (const auto& [object, player] : objectOwner) {
      std::printf("  player %u -> object %u: in the ghost records %s\n", player, object,
                  ghostObjects.count(object) ? "YES" : "NO");
    }
    for (const auto& [id, object] : world.objects()) {
      const obf2::Vec3f& at = object.position;
      const char* kind =
          object.netClass == obf2::net::bf2::GhostClass::Soldier        ? "soldier"
          : object.netClass == obf2::net::bf2::GhostClass::SimpleObject ? "object"
                                                                        : "class unknown";
      const char* side = object.team == 0                ? "no player"
                         : object.team == world.ownTeam() ? "our team"
                                                          : "THE ENEMY";
      std::printf("    object %5u  %8.1f %7.1f %8.1f  template %u, %s, %s%s\n", id, at.x, at.y,
                  at.z, object.templateId, kind, side,
                  object.fromGhostStream ? " (from the stream)" : "");
    }
    if (ourSoldier != 0) {
      std::printf("  our object %u in the ghost records: %s\n", ourSoldier,
                  ghostObjects.count(ourSoldier) ? "yes" : "no");
    }
    if (!checked.empty()) {
      std::printf("  distinct templates: %zu\n", checked.size());
      for (const auto& [stage, count] : stageCounts) {
        std::printf("    %-24s %d\n", std::string(drawStageName(stage)).c_str(), count);
      }
    }
    std::printf("  challenges received: %d\n", challenges);

  }

  void disconnect() {
    if (!socket) return;
    for (int i = 0; i < 3; ++i) socket->send(obf2::net::bf2::writeDisconnect(id));
  }
};

}  // namespace obf2::session
