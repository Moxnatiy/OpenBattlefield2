#include "obf2/app/death_view.h"

#include <cmath>

namespace obf2::app {

std::optional<DeathView::View> DeathView::update(const Input& in) {
  const auto groundAt = [&](const Vec3f& at) {
    return in.ground ? in.ground(at.x, at.z) : at.y;
  };

  if (in.spawned && !in.down) {
    // Up: everything the next fall starts from, and both stages over.
    if (in.eye) lastEye_ = in.eye;
    lastForward_ = in.forward;
    if (in.feet) body_ = in.feet;
    bodyYaw_ = in.bodyYaw;
    hadSoldier_ = in.feet.has_value();
    manDown_.stop();
    deathCamera_.stop();
    countdown_ = kRespawnScreenDelay;
    return std::nullopt;
  }

  if (in.spawned && in.down) {
    // Man down: the soldier camera, turned by `applyCameraAnimation`. Its start
    // is the last first-person view (`enableRagDoll`, 0x61fc4c).
    if (!hadSoldier_ || !body_) return std::nullopt;
    if (!manDown_.active()) manDown_.start(lastEye_.value_or(*body_), lastForward_);
    const DownedView v = manDown_.update(in.dt, manDownHeadTarget(*body_, groundAt(*body_)));
    return View{v.eye, v.target, v.up};
  }

  // Dead. The death camera starts on the frame the death arrives, on the body
  // object's position — the pivot, not the feet.
  if (!hadSoldier_ || !body_) return std::nullopt;
  if (!deathCamera_.active()) {
    manDown_.stop();
    const Mat4 facing = rotationY(bodyYaw_ * 3.14159265358979323846f / 180.0f);
    // `setViewMode`: the goal is the root's visual bounding radius × 3, at least
    // 3. A soldier's radius is **not measured**; the engine's floor is taken.
    deathCamera_.start(*body_ + Vec3f{0.0f, in.pivotHeight, 0.0f},
                       Vec3f{facing.m[8], facing.m[9], facing.m[10]}, 0.0f);
  }
  // The engine follows the body object; ours keeps no record of it after its
  // ghost stopped (kind 3), so the target stays where he fell. That the engine's
  // follows the ragdoll is **not read**.
  const auto v = deathCamera_.update(in.dt, std::nullopt, in.killer,
                                     [&](float x, float z) { return groundAt(Vec3f{x, 0.0f, z}); });
  return View{v.eye, v.target, Vec3f{0.0f, 1.0f, 0.0f}};
}

bool DeathView::keepSpawnScreenShut(bool doneStands, bool groupTakesUs, float dt, bool* reopen) {
  if (reopen != nullptr) *reopen = false;
  if (!doneStands) return false;
  // +0x2a8 runs down only while the group does not take us, and only from 0 up.
  if (!groupTakesUs && countdown_ >= 0.0f) countdown_ -= dt;
  if (countdown_ > 0.0f) return true;
  countdown_ = kRespawnScreenDelay;
  if (reopen != nullptr) *reopen = true;
  return false;
}

}  // namespace obf2::app
