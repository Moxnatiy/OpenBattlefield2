#pragma once
// What a weapon shows when it fires: its muzzle flash and the like.
//
// A firearm's effects are children of its template (`addTemplate e_muzz_m4` in
// `usrif_m16a2.tweak`). Every round sends message 0 to every child of the
// firearm (`FireComp::launchProjectile`, and `SingleFireComp::fire` for a
// launch delay; OpenBF2, `FireComp.cpp`), and an `EffectBundle` whose
// `setStartOnEffects` is 0 answers message 0 by starting its effects
// (`EffectBundle::handleMessage` / `startEffects`, OpenBF2 `EffectBundle.cpp`):
// each child gets message 0 in turn.
//
// What is here is the bundle's `Emitter` children — the engine's old particle
// objects (`Emitter::handleMessage` BF2.exe 0x648970, `Emitter::handleUpdate`;
// `Particle` 0x649d24.., `Particle::handleUpdate`; OpenBF2 `Emitter.cpp`,
// `Particle.cpp`). An emitter spawns `Particle` objects, each a
// `MeshParticleMesh` drawn whole for its `timeToLive`, scaled by its `size`
// and faded by its `transparencyGraph`. The renderer draws those meshes with
// `MeshParticleMesh.fx`'s **Additive** technique and colour 1
// (`RendDX9.dll` 0x10175330 → 0x101b02a0 with technique 1, COLOR1 = COLOR2 =
// 1, COLORBLENDGRAPH 0). The muzzle flash itself is one of them
// (`em_muzz_m4_3p` → `p_muzz_m4_3p`).
//
// The bundle's `SpriteParticleSystem` children (the M4's micro flashes and
// smoke puff) run through `particles::SpriteEmitter`, and its point
// `LightSource` lights the world for its two frame updates (`lights`).
//
// Not here yet, and so not drawn: the bundle's start sound, the emitters' physics (`noPhysics 0`: speed and spin), the
// `intensityOverTime` and `sizeOverTime` curves (taken as their default 1;
// a template that sets one is logged), the alternate templates.
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "obf2/app/sprite_particles.h"
#include "obf2/core/math.h"
#include "obf2/game/object_template.h"
#include "obf2/gfx/mesh_renderer.h"
#include "obf2/vfs/filesystem.h"

namespace obf2::app {

// The pieces of `Emitter::handleUpdate` and `Particle::handleUpdate` (OpenBF2
// Emitter.cpp, Particle.cpp) that are arithmetic alone.
//
// The time to the next particle: |1 / intensity|, or 100 s for an intensity
// within FLT_EPSILON of 0 (`calcInvItensity`).
float emissionInterval(float intensity);
// The roll a particle is made with, in degrees: `zRotation` truncated to a
// whole number of `zRotationSnap` steps, plus `startRotation`.
float emissionRoll(float zRotation, float zRotationSnap, float startRotation);
// A particle's opacity at `age`: the cubic `transparencyGraph` (x t³ + y t² +
// z t + w) at age / lifetime, clamped to 0..1, times 1 − `transparency`.
float particleOpacity(const std::array<float, 4>& graph, float age, float timeToLive,
                      float transparency);

class FireEffects {
 public:
  void setup(FileSystem& files, const game::Registry& registry, gfx::MeshRenderer& renderer,
             gfx::MeshRenderer::TextureResolver resolve);

  // A round from `weapon` (a GenericFireArm template), whose object stands at
  // `weaponWorld`; `owner` keys the round's emitters so they follow the
  // weapon (`place`). `firstPerson`: the owner's player has a first-person
  // view (`Emitter::handleUpdate`: the owning PlayerControlObject's
  // occupant's `hasFirstPersonView`), which picks the emitters shown.
  void fire(std::uint32_t owner, const game::ObjectTemplate& weapon, const Mat4& weaponWorld,
            bool firstPerson);
  // The weapon's muzzle in its own frame: the place of its first effect
  // bundle that a round starts (`addTemplate e_muzz_m4` + `setPosition`).
  // Nullopt when it has none.
  std::optional<Mat4> muzzle(const game::ObjectTemplate& weapon);
  // Where the owner's weapon stands this frame.
  void place(std::uint32_t owner, const Mat4& weaponWorld);
  void advance(float seconds);
  // The live particles of the first-person pass or of the world's; `view` turns
  // the sprites to the camera (both passes share it).
  void collect(std::vector<gfx::MeshRenderer::DrawItem>& out, bool firstPerson, const Mat4& view);
  // The point lights the rounds have on this frame.
  void lights(std::vector<gfx::MeshRenderer::EffectLight>& out) const;
  void release(gfx::MeshRenderer& renderer);

  int roundsStarted() const { return roundsStarted_; }
  int particlesSpawned() const { return particlesSpawned_; }
  int particleFrames() const { return particleFrames_; }
  int spriteRuns() const { return spriteRuns_; }
  int lightFrames() const { return lightFrames_; }

 private:
  // `EmitterTemplate` (OpenBF2 TemplateLeaves.cpp, the constructor's defaults).
  struct EmitterLook {
    Mat4 offset = Mat4::identity();  // the emitter's place in its bundle, times the bundle's in the weapon
    particles::Crd delay;            // 0
    particles::Crd timeToLive;       // 0.1
    particles::Crd intensity;        // 11
    particles::Crd relativePosition[3];  // dof, up, right
    particles::Crd positionalSpeed[3];
    particles::Crd startRotation, zRotation;
    float zRotationSnap = 1.0f;
    float startProbability = 1.0f;
    bool looping = false;
    bool addChild = false;
    bool showInFirstPerson = false;
    bool showInThirdPerson = false;
    int particle = -1;  // index into particles_
  };
  // `ParticleTemplate` (OpenBF2 ParticleTemplate.cpp, the constructor's defaults).
  struct ParticleLook {
    particles::Crd timeToLive;    // 10
    particles::Crd size;          // 1
    particles::Crd transparency;  // 0
    Vec3f sizeModifier{1, 1, 1};
    std::array<float, 4> transparencyGraph{0, 0, 0, 1};
    gfx::GpuMesh mesh;
    bool ready = false;
  };
  // A `SpriteParticleSystem` child of the bundle, with its quads.
  struct SpriteLook {
    particles::SpriteTemplate tmpl;
    std::vector<gfx::GpuMesh> frames;  // one quad per atlas cell
    // `isLocalSystem` (RendDX9.dll template vtable 0x1021f300, slot +0x114
    // sets byte +0x21d): its particles live in the emitter's frame.
    bool local = false;
    bool showInFirstPerson = true, showInThirdPerson = true;
  };
  // A point `LightSource` child (the fields SmokeFlare reads, smoke_flare.h).
  struct LightLook {
    Mat4 offset = Mat4::identity();
    Vec3f color{1, 1, 1};
    float range2 = 0.0f;
    float flicker = 0.0f;
    bool autoOff = false;
  };
  struct WeaponLook {
    std::vector<EmitterLook> emitters;
    struct Sprite {
      int look = -1;  // into spriteLooks_
      Mat4 offset = Mat4::identity();  // its place in the bundle, times the bundle's in the weapon
    };
    std::vector<Sprite> sprites;
    std::vector<LightLook> lights;
    std::optional<Mat4> muzzle;
  };
  struct SpriteRun {
    std::uint32_t owner = 0;
    int look = -1;
    Mat4 offset = Mat4::identity();
    bool firstPerson = false;
    Mat4 lastFrame = Mat4::identity();  // the emitter's frame at the last update
    float lastStep = 0.0f;
    std::unique_ptr<particles::SpriteTemplate> tmpl;  // turned into the world each update
    std::unique_ptr<particles::SpriteEmitter> emitter;
  };
  struct LightRun {
    std::uint32_t owner = 0;
    const LightLook* look = nullptr;
    bool on = false;
    int updates = 0;
    float range = 0.0f;
  };
  struct Emitter {
    std::uint32_t owner = 0;
    const EmitterLook* look = nullptr;
    bool firstPerson = false;
    float delay = 0, timeToLive = 0, age = 0, nextEmit = 0;
    bool done = false;
  };
  struct Particle {
    std::uint32_t owner = 0;
    int look = -1;
    bool firstPerson = false;
    bool follows = false;            // `addChild`: a child of the emitter
    Mat4 relative = Mat4::identity();  // in the weapon (follows) or in the world
    float timeToLive = 0, age = 0, size = 1, transparency = 0;
  };

  const WeaponLook& lookOf(const game::ObjectTemplate& weapon);
  int particleOf(const std::string& name);
  int spriteOf(const game::ObjectTemplate& definition);
  void emit(Emitter& emitter);

  FileSystem* files_ = nullptr;
  const game::Registry* registry_ = nullptr;
  gfx::MeshRenderer* renderer_ = nullptr;
  gfx::MeshRenderer::TextureResolver resolve_;
  std::map<std::string, WeaponLook> weapons_;
  std::map<std::string, int> particleIndex_;
  std::vector<ParticleLook> particles_;
  std::map<std::uint32_t, Mat4> anchors_;
  std::vector<Emitter> emitters_;
  std::vector<Particle> live_;
  std::vector<std::unique_ptr<SpriteLook>> spriteLooks_;
  std::map<std::string, int> spriteIndex_;
  std::vector<std::unique_ptr<SpriteRun>> sprites_;
  std::vector<LightRun> lightRuns_;
  std::vector<particles::SpriteDraw> scratch_;
  std::uint32_t seed_ = 1;
  std::uint32_t flickerSeed_ = 1;
  int spriteRuns_ = 0;
  int lightFrames_ = 0;
  particles::Random random_{1};
  int roundsStarted_ = 0;
  int particlesSpawned_ = 0;
  mutable int particleFrames_ = 0;
};

}  // namespace obf2::app
