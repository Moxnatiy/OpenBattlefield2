// Between a fall and the next life (obf2/app/death_view.h): no view while up,
// the man-down view while down, the death camera once dead, and the spawn
// screen's rule from `BF2HudManager::update`.
#include <cmath>

#include "check.h"
#include "obf2/app/death_view.h"

using obf2::Vec3f;
using obf2::app::DeathView;

namespace {

DeathView::Input up() {
  DeathView::Input in;
  in.dt = 1.0f / 60.0f;
  in.spawned = true;
  in.eye = Vec3f{0.0f, 1.47f, 0.0f};
  in.forward = Vec3f{0.0f, 0.0f, 1.0f};
  in.feet = Vec3f{0.0f, 0.0f, 0.0f};
  in.pivotHeight = 0.8f;
  in.ground = [](float, float) { return 0.0f; };
  return in;
}

void testStages() {
  DeathView view;
  CHECK(!view.update(up()));

  // Down: the view starts at the last first-person eye and turns to the sky.
  DeathView::Input down = up();
  down.down = true;
  auto v = view.update(down);
  CHECK(v && view.manDown() && !view.dead());
  CHECK(std::fabs(v->eye.y - 1.47f) < 0.1f);
  for (int i = 0; i < 1200; ++i) v = view.update(down);
  CHECK(v->target.y - v->eye.y > 0.99f);  // straight up, settled
  CHECK(v->eye.y < 0.5f);                 // the eye came down to the body

  // Dead: the death camera, backing out from the body.
  DeathView::Input dead = down;
  dead.spawned = false;
  v = view.update(dead);
  CHECK(v && view.dead() && !view.manDown());
  for (int i = 0; i < 600; ++i) v = view.update(dead);
  CHECK(std::fabs(obf2::length(v->eye - v->target) - 3.0f) < 0.05f);
  CHECK(std::fabs(v->target.y - 0.8f) < 1e-4f);  // the pivot, not the feet

  // A new life: nothing again.
  CHECK(!view.update(up()));
  CHECK(!view.dead());
}

void testSpawnScreenRule() {
  DeathView view;
  bool reopen = false;
  // Without DONE: open at once.
  CHECK(!view.keepSpawnScreenShut(false, true, 0.1f, &reopen) && !reopen);
  // DONE and a group that takes us: shut, however long.
  for (int i = 0; i < 1000; ++i) CHECK(view.keepSpawnScreenShut(true, true, 0.1f, &reopen));
  // The group lost: 5 s, then open once.
  int shut = 0;
  while (view.keepSpawnScreenShut(true, false, 0.1f, &reopen)) ++shut;
  CHECK(reopen);
  CHECK(shut >= 49 && shut <= 50);
}

}  // namespace

TEST_MAIN({
  testStages();
  testSpawnScreenRule();
})
