#include "obf2/app/fire_effects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

#include "obf2/core/path.h"
#include "obf2/game/object_mesh.h"
#include "obf2/game/scene.h"
#include "obf2/texture/dds.h"

namespace obf2::app {
namespace {

particles::Crd crdOf(const game::ObjectTemplate& t, std::string_view key, float fallback) {
  particles::Crd crd;
  crd.a = fallback;
  const auto* property = t.property(key);
  if (property == nullptr || property->args.empty()) return crd;
  return particles::Crd::parse(property->value());
}

bool flagOf(const game::ObjectTemplate& t, std::string_view key) { return t.number(key).value_or(0) != 0; }

// The inverse of a rotation and translation (the weapon's frames carry no scale).
Mat4 rigidInverse(const Mat4& m) {
  Mat4 r = Mat4::identity();
  for (int column = 0; column < 3; ++column) {
    for (int row = 0; row < 3; ++row) r.m[row * 4 + column] = m.m[column * 4 + row];
  }
  const Vec3f t{m.m[12], m.m[13], m.m[14]};
  const Vec3f back = transformDirection(r, t);
  r.m[12] = -back.x;
  r.m[13] = -back.y;
  r.m[14] = -back.z;
  return r;
}

Vec3f axis(const Mat4& m, int column) {
  return {m.m[column * 4], m.m[column * 4 + 1], m.m[column * 4 + 2]};
}

// `rotateAboutLine(m, degrees, m's own dof axis)` (Emitter.cpp, OpenBF2) on a
// frame with no rotation of its own: a roll about z.
Mat4 roll(float degrees) {
  if (std::fabs(degrees) <= 1.1920929e-7f) return Mat4::identity();
  return rotationZ(degrees * 3.14159265f / 180.0f);
}

}  // namespace

float emissionInterval(float intensity) {
  return std::fabs(intensity) < 1.1920929e-7f ? 100.0f : std::fabs(1.0f / intensity);
}

float emissionRoll(float zRotation, float zRotationSnap, float startRotation) {
  const float snap = zRotationSnap != 0.0f ? zRotationSnap : 1.0f;
  return static_cast<float>(static_cast<int>(zRotation / snap)) * snap + startRotation;
}

float particleOpacity(const std::array<float, 4>& g, float age, float timeToLive, float transparency) {
  const float t = timeToLive == -1.0f ? 0.0f : age / timeToLive;
  float alpha = ((g[0] * t + g[1]) * t + g[2]) * t + g[3];
  if (alpha >= 1.0f) alpha = 1.0f;
  if (!(alpha >= 0.0f)) alpha = 0.0f;
  return alpha * (1.0f - transparency);
}

void FireEffects::setup(FileSystem& files, const game::Registry& registry, gfx::MeshRenderer& renderer,
                        gfx::MeshRenderer::TextureResolver resolve) {
  files_ = &files;
  registry_ = &registry;
  renderer_ = &renderer;
  resolve_ = std::move(resolve);
}

int FireEffects::particleOf(const std::string& name) {
  const auto key = normalizeAssetPath(name);
  if (const auto found = particleIndex_.find(key); found != particleIndex_.end()) return found->second;
  int index = -1;
  const auto* t = registry_ ? registry_->find(name) : nullptr;
  // A particle that moves (`hasMobilePhysics 1` with a `physicsType` other
  // than None; ParticleTemplate's constructor gives point physics, static
  // until a template makes it mobile) flies, falls and spins: its node is not
  // ported, so it is left out rather than hung where it was made — the shells
  // of `e_shellejection_556` among them.
  if (t != nullptr && t->className == "Particle" && flagOf(*t, "hasMobilePhysics") &&
      normalizeAssetPath(t->text("physicsType")) != "none") {
    std::printf("  fire effects: particle %s has physics (%s), not drawn (not ported)\n", name.c_str(),
                std::string(t->text("physicsType")).c_str());
  } else if (t != nullptr && t->className == "Particle") {
    ParticleLook look;
    look.timeToLive = crdOf(*t, "timeToLive", 10.0f);
    look.size = crdOf(*t, "size", 1.0f);
    look.transparency = crdOf(*t, "transparency", 0.0f);
    if (const auto* p = t->property("sizeModifier"); p && p->asVec3()) {
      const auto v = *p->asVec3();
      look.sizeModifier = {v.x, v.y, v.z};
    }
    for (const auto* axisName : {"sizeModifierX", "sizeModifierY", "sizeModifierZ"}) {
      const auto value = t->number(axisName);
      if (!value) continue;
      if (axisName[12] == 'X') look.sizeModifier.x = *value;
      if (axisName[12] == 'Y') look.sizeModifier.y = *value;
      if (axisName[12] == 'Z') look.sizeModifier.z = *value;
    }
    if (const auto* graph = t->property("transparencyGraph"); graph && !graph->args.empty()) {
      std::array<float, 4> v{0, 0, 0, 1};
      std::size_t i = 0;
      std::string_view text = graph->value();
      while (i < 4 && !text.empty()) {
        const auto slash = text.find('/');
        v[i++] = std::strtof(std::string(text.substr(0, slash)).c_str(), nullptr);
        if (slash == std::string_view::npos) break;
        text.remove_prefix(slash + 1);
      }
      look.transparencyGraph = v;
    }
    if (t->property("sizeOverTime") || t->property("gravityModifierOverTime") ||
        t->property("dragOverTime")) {
      std::printf("  fire effects: particle %s sets a curve we take as 1 (not read)\n", name.c_str());
    }
    // `geometry p_muzz_m4_3p` is a `GeometryTemplate.create MeshParticleMesh`
    // in its own `.con`; the mesh lies beside it. Slot 0's triangles, as
    // AmbientEffects takes them (MeshParticleMesh.fx's `mOneBoneSkinning[0]`).
    const std::string geometry(t->text("geometry"));
    const auto path = game::resolveGeometryPath(*files_, std::string(registry_->geometryFile(geometry)), geometry);
    auto source = path.empty() ? std::nullopt : game::loadMesh(*files_, path, 0, 0, false, true);
    if (source && source->vertexPart.size() == source->vertices.size()) {
      mesh::RenderMesh slot = *source;
      slot.indices.clear();
      for (auto& range : slot.ranges) {
        const auto start = static_cast<std::uint32_t>(slot.indices.size());
        for (std::uint32_t i = range.indexStart; i + 2 < range.indexStart + range.indexCount; i += 3) {
          const auto a = source->indices[i], b = source->indices[i + 1], c = source->indices[i + 2];
          if (source->vertexPart[a] == 0 && source->vertexPart[b] == 0 && source->vertexPart[c] == 0)
            slot.indices.insert(slot.indices.end(), {a, b, c});
        }
        range.indexStart = start;
        range.indexCount = static_cast<std::uint32_t>(slot.indices.size()) - start;
      }
      if (auto uploaded = renderer_->upload(slot, resolve_)) {
        // RendDX9.dll 0x10175330: the old particles' meshes go through
        // 0x101b02a0 with technique 1, MeshParticleMesh.fx's Additive (ONE/ONE).
        for (auto& range : uploaded->ranges) {
          range.alphaBlend = true;
          range.additiveBlend = true;
        }
        look.mesh = std::move(*uploaded);
        look.ready = true;
      }
    }
    if (!look.ready) std::printf("  fire effects: particle %s has no mesh we can draw\n", name.c_str());
    particles_.push_back(std::move(look));
    index = static_cast<int>(particles_.size()) - 1;
  }
  particleIndex_[key] = index;
  return index;
}

const FireEffects::WeaponLook& FireEffects::lookOf(const game::ObjectTemplate& weapon) {
  const auto key = normalizeAssetPath(weapon.name);
  if (const auto found = weapons_.find(key); found != weapons_.end()) return found->second;
  WeaponLook look;
  std::set<std::string> loggedCurves;
  for (const auto& child : weapon.children) {
    const auto* bundle = registry_->find(child.name);
    if (bundle == nullptr || bundle->className != "EffectBundle") continue;
    // `setStartOnEffects` 0: message 0 starts it (EffectBundle::handleMessage).
    if (bundle->number("setStartOnEffects").value_or(0) != 0) continue;
    const Mat4 bundleAt = game::childTransform(child);
    if (!look.muzzle) look.muzzle = bundleAt;
    for (const auto& part : bundle->children) {
      const auto* t = registry_->find(part.name);
      if (t != nullptr && t->className == "SpriteParticleSystem") {
        const int sprite = spriteOf(*t);
        // The quads are the template's; the place is this weapon's.
        if (sprite >= 0) look.sprites.push_back({sprite, bundleAt * game::childTransform(part)});
        continue;
      }
      if (t != nullptr && t->className == "LightSource" && t->text("lightType") == "Point") {
        // As SmokeFlare reads a bundle's light (smoke_flare.cpp, `Light`).
        LightLook light;
        light.offset = bundleAt * game::childTransform(part);
        float r = 1, g = 1, b = 1;
        if (std::sscanf(std::string(t->text("color")).c_str(), "%f/%f/%f", &r, &g, &b) != 3) r = g = b = 1;
        light.color = {r, g, b};
        light.range2 = t->number("attenuationRange2").value_or(0.0f);
        light.flicker = t->number("flicker").value_or(0.0f);
        light.autoOff = t->number("enabled").value_or(1.0f) == 0.0f;
        if (light.range2 > 0.0f) look.lights.push_back(light);
        continue;
      }
      if (t == nullptr || t->className != "Emitter") continue;
      EmitterLook e;
      e.offset = bundleAt * game::childTransform(part);
      e.delay = crdOf(*t, "delay", 0.0f);
      e.timeToLive = crdOf(*t, "timeToLive", 0.1f);
      e.intensity = crdOf(*t, "intensity", 11.0f);
      static constexpr const char* kAxes[3] = {"Dof", "Up", "Right"};
      for (int i = 0; i < 3; ++i) {
        e.relativePosition[i] = crdOf(*t, std::string("relativePositionIn") + kAxes[i], 0.0f);
        e.positionalSpeed[i] = crdOf(*t, std::string("positionalSpeedIn") + kAxes[i], 0.0f);
      }
      e.startRotation = crdOf(*t, "startRotation", 0.0f);
      e.zRotation = crdOf(*t, "zRotation", 0.0f);
      e.zRotationSnap = t->number("zRotationSnap").value_or(1.0f);
      e.startProbability = t->number("startProbability").value_or(1.0f);
      e.looping = flagOf(*t, "looping");
      e.addChild = flagOf(*t, "addChild");
      e.showInFirstPerson = flagOf(*t, "showInFirstPerson");
      e.showInThirdPerson = flagOf(*t, "showInThirdPerson");
      if (t->property("intensityOverTime") && loggedCurves.insert(t->name).second) {
        std::printf("  fire effects: emitter %s sets intensityOverTime, taken as 1 (not read)\n",
                    t->name.c_str());
      }
      e.particle = particleOf(std::string(t->text("template")));
      if (e.particle >= 0) look.emitters.push_back(e);
    }
  }
  std::printf("  fire effects: %s, %zu emitters, %zu sprite systems, %zu lights\n", weapon.name.c_str(),
              look.emitters.size(), look.sprites.size(), look.lights.size());
  return weapons_.emplace(key, std::move(look)).first->second;
}

void FireEffects::fire(std::uint32_t owner, const game::ObjectTemplate& weapon, const Mat4& weaponWorld,
                       bool firstPerson) {
  if (registry_ == nullptr) return;
  anchors_[owner] = weaponWorld;
  const auto& look = lookOf(weapon);
  if (look.emitters.empty() && look.sprites.empty() && look.lights.empty()) return;
  ++roundsStarted_;
  // The sprite systems: each round starts a run of its own, and the last
  // one's particles play out beside it. Whether the engine restarts the one
  // instance instead is not read.
  for (const auto& child : look.sprites) {
    const int index = child.look;
    const SpriteLook& sprite = *spriteLooks_[static_cast<std::size_t>(index)];
    const bool hidden = firstPerson ? !sprite.showInFirstPerson : !sprite.showInThirdPerson;
    if (hidden) continue;
    auto run = std::make_unique<SpriteRun>();
    run->owner = owner;
    run->look = index;
    run->offset = child.offset;
    run->firstPerson = firstPerson;
    run->lastFrame = weaponWorld * child.offset;
    run->tmpl = std::make_unique<particles::SpriteTemplate>(sprite.tmpl);
    seed_ = seed_ * 1103515245u + 12345u;
    run->emitter = std::make_unique<particles::SpriteEmitter>(*run->tmpl, seed_);
    sprites_.push_back(std::move(run));
    ++spriteRuns_;
  }
  // LightSource::handleMessage (Linux 0x63e4d0): on, its update count at 0.
  for (const auto& light : look.lights) {
    auto running = std::ranges::find_if(lightRuns_, [&](const LightRun& r) {
      return r.owner == owner && r.look == &light;
    });
    LightRun& run = running != lightRuns_.end() ? *running : lightRuns_.emplace_back();
    run.owner = owner;
    run.look = &light;
    run.on = true;
    run.updates = 0;
    run.range = light.range2;
  }
  for (const auto& e : look.emitters) {
    // Emitter::handleMessage(0) (BF2.exe 0x648970): the start roll, then the
    // delay and the lifetime sampled and the clock at 0. A restart of an
    // emitter already running is the same restart.
    if (e.startProbability < 1.0f && random_.unit() >= e.startProbability) continue;
    auto running = std::ranges::find_if(emitters_, [&](const Emitter& r) {
      return r.owner == owner && r.look == &e;
    });
    Emitter& emitter = running != emitters_.end() ? *running : emitters_.emplace_back();
    emitter.owner = owner;
    emitter.look = &e;
    emitter.firstPerson = firstPerson;
    emitter.delay = e.delay.sample(random_);
    emitter.timeToLive = e.timeToLive.sample(random_);
    emitter.age = 0;
    emitter.nextEmit = 0;
    emitter.done = false;
  }
}

std::optional<Mat4> FireEffects::muzzle(const game::ObjectTemplate& weapon) {
  if (registry_ == nullptr) return std::nullopt;
  return lookOf(weapon).muzzle;
}

void FireEffects::place(std::uint32_t owner, const Mat4& weaponWorld) {
  if (auto found = anchors_.find(owner); found != anchors_.end()) found->second = weaponWorld;
}

void FireEffects::emit(Emitter& emitter) {
  const EmitterLook& e = *emitter.look;
  const auto anchor = anchors_.find(emitter.owner);
  if (anchor == anchors_.end()) return;
  const Mat4 world = anchor->second * e.offset;
  // Emitter::handleUpdate's emission loop: one particle each time the age
  // passes the next emission, the next one 1/intensity later
  // (`calcInvItensity`; the curve and the speed factor are 1 here).
  float emitOffset = 0.0f;
  while (emitter.age >= emitter.nextEmit) {
    Vec3f speed{};
    const Vec3f axes[3] = {axis(world, 2), axis(world, 1), axis(world, 0)};  // dof, up, right
    for (int i = 0; i < 3; ++i) speed = speed + axes[i] * e.positionalSpeed[i].sample(random_);
    Vec3f position{world.m[12], world.m[13], world.m[14]};
    for (int i = 0; i < 3; ++i) position = position + axes[i] * e.relativePosition[i].sample(random_);
    position = position + speed * emitOffset;
    // zRotation truncated to its snap, then startRotation (degrees).
    const float z = e.zRotation.sample(random_);
    const float angle = emissionRoll(z, e.zRotationSnap, e.startRotation.sample(random_));
    Particle p;
    p.owner = emitter.owner;
    p.look = e.particle;
    p.firstPerson = emitter.firstPerson;
    p.follows = e.addChild;
    Mat4 at = world;
    if (!e.addChild) at = at * roll(angle);
    at.m[12] = position.x;
    at.m[13] = position.y;
    at.m[14] = position.z;
    // `addChild`: the particle becomes the emitter's child and its relative
    // frame is rolled about its own dof; it follows the weapon from then on.
    p.relative = e.addChild ? rigidInverse(anchor->second) * at * roll(angle) : at;
    const ParticleLook& look = particles_[static_cast<std::size_t>(e.particle)];
    p.timeToLive = look.timeToLive.sample(random_);
    if (p.timeToLive < 0.0f) p.timeToLive = 0.5f;  // Particle's constructor
    p.size = look.size.sample(random_);
    p.transparency = look.transparency.sample(random_);
    live_.push_back(p);
    ++particlesSpawned_;
    const float interval = emissionInterval(e.intensity.sample(random_));
    emitOffset += interval;
    emitter.nextEmit += interval;
  }
}

void FireEffects::advance(float seconds) {
  if (seconds <= 0.0f) return;
  // Particle::handleUpdate: the age grows and the particle goes at its
  // lifetime (an ordered age ≥ lifetime).
  for (auto& p : live_) p.age += seconds;
  std::erase_if(live_, [](const Particle& p) { return p.age >= p.timeToLive; });
  for (auto& emitter : emitters_) {
    if (emitter.done) continue;
    const EmitterLook& e = *emitter.look;
    float dt = seconds;
    if (emitter.delay > 0.0f) {
      emitter.delay -= dt;
      if (!(emitter.delay < 0.0f)) continue;
      dt = emitter.delay + dt;
      emitter.delay = 0.0f;
    }
    emitter.age += dt;
    if (emitter.age >= emitter.timeToLive || emitter.timeToLive == 0.0f) {
      if (!e.looping) {
        emitter.done = true;
        continue;
      }
      emitter.delay = e.delay.sample(random_);
      emitter.timeToLive = std::max(e.timeToLive.sample(random_), 0.01f);
      emitter.age = 0.0f;
      emitter.nextEmit = emissionInterval(e.intensity.sample(random_));
    }
    // Which view shows it: the occupant's first-person view hides a
    // third-person-only emitter, and the other way round.
    const bool hidden = emitter.firstPerson ? (e.showInThirdPerson && !e.showInFirstPerson)
                                            : (!e.showInThirdPerson && e.showInFirstPerson);
    if (hidden) {
      if (e.looping && emitter.nextEmit + 1.5f < emitter.age) {
        while (emitter.age > emitter.nextEmit) {
          emitter.nextEmit += emissionInterval(e.intensity.sample(random_));
        }
      }
      continue;
    }
    emit(emitter);
  }
  std::erase_if(emitters_, [](const Emitter& e) { return e.done; });

  // The sprite systems, in the world. The emitter's frame is turned into the
  // template every update (`isLocalSystem 0` takes the frame the instance
  // has, ambient_effects.cpp); a local system's particles are carried by the
  // frame's change since the last update, which is what drawing them through
  // the instance matrix (+0x74..+0xac, sprite-particles.md) amounts to.
  for (auto& run : sprites_) {
    const SpriteLook& sprite = *spriteLooks_[static_cast<std::size_t>(run->look)];
    const auto anchor = anchors_.find(run->owner);
    const Mat4 frame = anchor != anchors_.end() ? anchor->second * run->offset : run->lastFrame;
    if (sprite.local) {
      const Mat4 carry = frame * rigidInverse(run->lastFrame);
      for (auto& p : run->emitter->particles()) {
        p.position = transformPoint(carry, p.position);
        p.drawPosition = transformPoint(carry, p.drawPosition);
        p.velocity = transformDirection(carry, p.velocity);
      }
    }
    run->tmpl->emitDirection = normalize(transformDirection(frame, sprite.tmpl.emitDirection));
    for (int i = 0; i < 3; ++i) {
      Vec3f unit{};
      (i == 0 ? unit.x : i == 1 ? unit.y : unit.z) = 1;
      run->tmpl->emitterAxes[static_cast<std::size_t>(i)] = transformDirection(frame, unit);
    }
    // A one-shot system runs its own `emitTime` out; a looping one would run
    // while its bundle lives, which for a round is not established — it stops.
    run->emitter->update(seconds, transformPoint(frame, {}), !sprite.tmpl.isLooping);
    run->lastFrame = frame;
    run->lastStep = seconds;
  }
  std::erase_if(sprites_, [](const auto& run) { return run->emitter->finished(); });

  // LightSource::handleFrameUpdate (Linux 0x63e5d0), as SmokeFlare runs it: a
  // flickering light's range scaled by 1 + flicker · (rand / 2³¹ − 1), and an
  // auto-off light (`enabled 0`) off once its update count passes 1.
  for (auto& run : lightRuns_) {
    if (!run.on) continue;
    float scale = 1.0f;
    if (run.look->flicker > 0.0f) {
      flickerSeed_ = flickerSeed_ * 1103515245u + 12345u;  // ours; Retail uses the C library's rand()
      scale = 1.0f + run.look->flicker * (static_cast<float>(flickerSeed_ >> 1) * 4.656613e-10f - 1.0f);
    }
    run.range = run.look->range2 * scale;
    if (run.look->autoOff && ++run.updates > 1) run.on = false;
  }
  std::erase_if(lightRuns_, [](const LightRun& r) { return !r.on; });

  // An owner with nothing running needs no anchor: `fire` sets it again.
  std::erase_if(anchors_, [&](const auto& entry) {
    const auto owner = entry.first;
    return std::ranges::none_of(emitters_, [&](const Emitter& e) { return e.owner == owner; }) &&
           std::ranges::none_of(live_, [&](const Particle& p) { return p.owner == owner; }) &&
           std::ranges::none_of(sprites_, [&](const auto& r) { return r->owner == owner; }) &&
           std::ranges::none_of(lightRuns_, [&](const LightRun& r) { return r.owner == owner; });
  });
}

void FireEffects::lights(std::vector<gfx::MeshRenderer::EffectLight>& out) const {
  for (const auto& run : lightRuns_) {
    if (!run.on || run.range <= 0.0f) continue;
    const auto anchor = anchors_.find(run.owner);
    if (anchor == anchors_.end()) continue;
    // attSqrInv = 1 / range2² (RendDX9.dll 0x100dfff0 via light +0x190).
    out.push_back({transformPoint(anchor->second * run.look->offset, {}), 1.0f / (run.range * run.range),
                   run.look->color});
  }
}

void FireEffects::collect(std::vector<gfx::MeshRenderer::DrawItem>& out, bool firstPerson, const Mat4& view) {
  // The sprite systems' quads (SpriteEmitter::collect, then the shared quads).
  // The near plane is the world camera's, as SmokeFlare passes it.
  const particles::View camera{view, particles::kWorldNearPlane, nullptr, {}};
  for (auto& run : sprites_) {
    if (run->firstPerson != firstPerson) continue;
    scratch_.clear();
    run->emitter->collect(run->lastStep, scratch_, &camera);
    run->lastStep = 0.0f;
    particles::emitSprites(scratch_, spriteLooks_[static_cast<std::size_t>(run->look)]->frames, *run->tmpl,
                           view, out);
  }
  if (!firstPerson) {
    for (const auto& run : lightRuns_) lightFrames_ += run.on ? 1 : 0;
  }
  for (const auto& p : live_) {
    if (p.firstPerson != firstPerson) continue;
    const ParticleLook& look = particles_[static_cast<std::size_t>(p.look)];
    if (!look.ready) continue;
    Mat4 world = p.relative;
    if (p.follows) {
      const auto anchor = anchors_.find(p.owner);
      if (anchor == anchors_.end()) continue;
      world = anchor->second * p.relative;
    }
    // Particle::handleUpdate: the scale is size × sizeModifier on each axis
    // whose modifier is positive, 1 on the others; the opacity the graph at
    // age / lifetime, clamped to 0..1, times 1 − transparency.
    const Vec3f m = look.sizeModifier;
    Mat4 scale = Mat4::identity();
    if (m.x != 0.0f || m.y != 0.0f || m.z != 0.0f) {
      scale.m[0] = m.x > 0.0f ? p.size * m.x : 1.0f;
      scale.m[5] = m.y > 0.0f ? p.size * m.y : 1.0f;
      scale.m[10] = m.z > 0.0f ? p.size * m.z : 1.0f;
    }
    const float alpha = particleOpacity(look.transparencyGraph, p.age, p.timeToLive, p.transparency);
    if (alpha <= 0.0f) continue;
    auto& item = out.emplace_back(&look.mesh, world * scale);
    item.particleOpacity = alpha;
    ++particleFrames_;
  }
}

int FireEffects::spriteOf(const game::ObjectTemplate& definition) {
  const auto key = normalizeAssetPath(definition.name);
  if (const auto found = spriteIndex_.find(key); found != spriteIndex_.end()) return found->second;
  int& index = spriteIndex_[key];
  index = -1;
  // The quads as AmbientEffects::spriteLook makes them: one per atlas cell.
  const auto bytes = files_->read(normalizeAssetPath(definition.text("textureName")) + ".dds");
  const auto texture = bytes ? texture::loadDds(*bytes) : std::nullopt;
  auto* gpuTexture = texture ? renderer_->uploadSharedTexture(*texture) : nullptr;
  if (gpuTexture == nullptr) {
    std::printf("  fire effects: sprite system %s has no texture we can load\n", definition.name.c_str());
    return index;
  }
  auto look = std::make_unique<SpriteLook>();
  look->tmpl = particles::SpriteTemplate::fromDefinition(definition);
  const auto& t = look->tmpl;
  const bool animated = t.animationEnable && t.frameCount > 0;
  const int count = animated ? t.frameCount : 1;
  const float width = animated ? t.frameWidth : 1.0f;
  const float height = animated ? t.frameHeight : 1.0f;
  for (int cell = 0; cell < count; ++cell) {
    auto uploaded = renderer_->upload(
        particles::spriteQuad(static_cast<float>(cell % std::max(t.frameCountX, 1)) * width,
                              static_cast<float>(cell / std::max(t.frameCountX, 1)) * height, width, height,
                              t.pivotX, t.pivotY),
        {});
    if (!uploaded) break;
    auto& range = uploaded->ranges.front();
    range.texture = gpuTexture;
    range.alphaBlend = true;
    range.additiveBlend = t.additive;
    look->frames.push_back(std::move(*uploaded));
  }
  if (look->frames.empty()) return index;
  look->local = definition.number("isLocalSystem").value_or(0) != 0;
  look->showInFirstPerson = definition.number("showInFirstPerson").value_or(1) != 0;
  look->showInThirdPerson = definition.number("showInThirdPerson").value_or(1) != 0;
  spriteLooks_.push_back(std::move(look));
  index = static_cast<int>(spriteLooks_.size()) - 1;
  return index;
}

void FireEffects::release(gfx::MeshRenderer& renderer) {
  for (auto& look : particles_) {
    if (look.ready) renderer.release(look.mesh);
  }
  for (auto& look : spriteLooks_) {
    for (auto& frame : look->frames) renderer.release(frame);
  }
  spriteLooks_.clear();
  spriteIndex_.clear();
  sprites_.clear();
  lightRuns_.clear();
  particles_.clear();
  particleIndex_.clear();
  weapons_.clear();
  emitters_.clear();
  live_.clear();
  anchors_.clear();
}

}  // namespace obf2::app
