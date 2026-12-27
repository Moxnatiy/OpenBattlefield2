#pragma once
// What the frame is seen from between a soldier's fall and his next life, and
// whether the spawn screen stands over it.
//
// Two stages, each its own camera (obf2/app/death_camera.h):
//
//   * **man down** — the session says incapacitated while the player still has a
//     soldier (`Player` +0xe8, docs/functions/man-down.md). Retail makes no
//     view-mode switch for message 0x18 (`Soldier::handleMessage` 0x5a7570): the
//     soldier camera stays and `Soldier::applyCameraAnimation` (0x61cb60) turns
//     it from the last first-person view toward the sky (`ManDownView`);
//   * **dead** — `NEPlayerDead`: `GameLogic::killPlayer` (OpenBF2 GameLogic.cpp)
//     puts the camera in view mode 6 on the body (`DeathCamera`,
//     `FreeCamera::getTransformationDeath` PE 0x5f4ed0).
//
// The spawn screen after a death is `BF2HudManager::update`'s (OpenBF2
// BF2HudManagerUpdate.cpp): while DONE stands (+0x24a) it stays shut and the
// server respawns the player at his group; once the group stops taking him a
// countdown (+0x2a8, from +0x2ac = 5.0, the constructor) runs, and at zero the
// HUD opens the screen, takes the group back (`selectSpawnGroup(player, 0)`) and
// drops DONE. Without DONE it opens at once.
#include <functional>
#include <optional>

#include "obf2/app/death_camera.h"
#include "obf2/core/math.h"

namespace obf2::app {

inline constexpr float kRespawnScreenDelay = 5.0f;  // BF2HudManager +0x2ac, constructor

class DeathView {
 public:
  struct Input {
    float dt = 0.0f;
    bool spawned = false;  // the server gave us a soldier and has not said he died
    bool down = false;     // incapacitated: man down, or health 0 without a death yet
    // While up: the first-person eye and the direction it looks, the feet and
    // the body's yaw (degrees) — what each stage starts from.
    std::optional<Vec3f> eye;
    Vec3f forward{0.0f, 0.0f, 1.0f};
    std::optional<Vec3f> feet;
    float bodyYaw = 0.0f;
    float pivotHeight = 0.0f;  // `coll-soldier-pivot-height`: the object's position over the feet
    // The traced player's soldier (the killer), while he is alive.
    std::optional<Vec3f> killer;
    std::function<float(float x, float z)> ground;
  };
  struct View {
    Vec3f eye, target, up{0.0f, 1.0f, 0.0f};
  };
  // One frame: the view when the frame is ours to make, nothing while alive.
  std::optional<View> update(const Input& in);

  bool manDown() const { return manDown_.active(); }
  bool dead() const { return deathCamera_.active(); }
  // Where the body lies (its feet), for drawing our own soldier while down or dead.
  std::optional<Vec3f> body() const { return body_; }
  float bodyYaw() const { return bodyYaw_; }

  // `BF2HudManager::update`'s rule for one frame while dead: true keeps the
  // spawn screen shut. `reopen` is raised once, on the frame the countdown runs
  // out: the caller drops DONE and takes the group back.
  bool keepSpawnScreenShut(bool doneStands, bool groupTakesUs, float dt, bool* reopen);

 private:
  ManDownView manDown_;
  DeathCamera deathCamera_;
  std::optional<Vec3f> lastEye_;
  Vec3f lastForward_{0.0f, 0.0f, 1.0f};
  std::optional<Vec3f> body_;
  float bodyYaw_ = 0.0f;
  bool hadSoldier_ = false;
  float countdown_ = kRespawnScreenDelay;
};

}  // namespace obf2::app
