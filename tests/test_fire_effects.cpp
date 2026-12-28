// The arithmetic of the old particle objects a weapon's round starts
// (`Emitter::handleUpdate`, `Particle::handleUpdate`; fire_effects.h).
#include <cmath>

#include "check.h"
#include "obf2/app/fire_effects.h"

using namespace obf2;

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

static void testEmissionInterval() {
  // `em_muzz_m4_3p` emits at intensity 10: one particle every 0.1 s, so a
  // 0.02 s flash is one particle per round.
  CHECK(near(app::emissionInterval(10.0f), 0.1f));
  // The sign does not matter, and zero means "next to never".
  CHECK(near(app::emissionInterval(-4.0f), 0.25f));
  CHECK(near(app::emissionInterval(0.0f), 100.0f));
}

static void testEmissionRollSnaps() {
  // `zRotation CRD_UNIFORM/-180/180` with snap 60: whole steps of 60 toward 0,
  // then `startRotation` on top.
  CHECK(near(app::emissionRoll(119.0f, 60.0f, 0.0f), 60.0f));
  CHECK(near(app::emissionRoll(-119.0f, 60.0f, 2.5f), -57.5f));
  CHECK(near(app::emissionRoll(179.9f, 60.0f, -3.0f), 117.0f));
  // A snap of 1 keeps the whole degrees.
  CHECK(near(app::emissionRoll(12.7f, 1.0f, 0.0f), 12.0f));
}

static void testOpacity() {
  // The default graph 0/0/0/1: opaque all its life.
  const std::array<float, 4> flat{0, 0, 0, 1};
  CHECK(near(app::particleOpacity(flat, 0.0f, 0.02f, 0.0f), 1.0f));
  CHECK(near(app::particleOpacity(flat, 0.019f, 0.02f, 0.0f), 1.0f));
  // A falling line 0/0/-1/1 is half way down at half its life, and the
  // template's `transparency` takes its share off the top.
  const std::array<float, 4> fade{0, 0, -1, 1};
  CHECK(near(app::particleOpacity(fade, 0.5f, 1.0f, 0.0f), 0.5f));
  CHECK(near(app::particleOpacity(fade, 0.5f, 1.0f, 0.5f), 0.25f));
  // Clamped: past its life the line goes negative, the opacity stays 0.
  CHECK(near(app::particleOpacity(fade, 2.0f, 1.0f, 0.0f), 0.0f));
  // Clamped above too.
  const std::array<float, 4> over{0, 0, 0, 3};
  CHECK(near(app::particleOpacity(over, 0.0f, 1.0f, 0.0f), 1.0f));
}

TEST_MAIN({
  testEmissionInterval();
  testEmissionRollSnaps();
  testOpacity();
})
