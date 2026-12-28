# A weapon's fire effects: the muzzle flash

Code: `src/app/include/obf2/app/fire_effects.h`, `src/app/src/fire_effects.cpp`,
test `tests/test_fire_effects.cpp`.

The behaviour comes from OpenBF2's reconstruction (`FireComp.cpp`,
`EffectBundle.cpp`, `Emitter.cpp`, `Particle.cpp`, `TemplateLeaves.cpp`,
`ParticleTemplate.cpp`), which names a `BF2.exe` address on each function.
Those addresses were **not** re-opened for this pass. The renderer's side was
read in `RendDX9.dll`.

## Who starts what

1. On every round, `FireComp::launchProjectile` sends message 0 to every child
   of the firearm, provided the firearm's `m_allowEffects` is set.
   `SingleFireComp`'s launch delay takes the same path.
   - `DefaultZoomComp::allowEffects` clears `m_allowEffects` when the weapon is
     zoomed and has `disableMuzzleWhenZoomed`. Ours is
     `WeaponZoom::hidesMuzzle`.
2. The firearm's children are its `addTemplate`s, for example
   `usrif_m16a2.tweak:98`, `addTemplate e_muzz_m4` at
   `setPosition -0.00513785/0.0539762/0.595038`.
3. An `EffectBundle` whose `setStartOnEffects` is 0 answers message 0 with
   `startEffects`, which sends message 0 to each of its own children.
   - Those children are emitters, sprite systems, a light source and a sound.

## Emitter (`Emitter::handleMessage` 0x648970, `Emitter::handleUpdate`)

The defaults come from the `EmitterTemplate` constructor:

| field | default |
|---|---|
| `delay` | 0 |
| `timeToLive` | 0.1 |
| `intensity` | 11 |
| `intensityOverTime` | 1 |
| `relativePositionIn{Dof,Up,Right}` | 0 |
| `positionalSpeedIn{Dof,Up,Right}` | 0 |
| `rotationalSpeedIn{Dof,Up,Right}` | 0 |
| `startRotation` | 0 |
| `zRotation` | 0 |
| `zRotationSnap` | 1 |
| `lodDistance` | 300 |
| `startProbability` | 1 |
| `intensityAtSpeed` | 0 |
| `looping` | false |
| `addChild` | false |
| `noPhysics` | false |
| `showInFirstPerson` | false |
| `showInThirdPerson` | false |

**Message 0** does the following:

1. Rolls `startProbability`.
2. Samples the delay and the lifetime.
3. Sets the age and the next emission to 0.
4. Takes the emitter's current position as the last position.

**Update** does the following:

1. While a delay is pending, it counts the delay down. If the delay is not yet
   below 0, it returns. Otherwise `dt` is the overshoot.
2. It adds `dt` to the age.
3. When the age reaches the lifetime, or the lifetime is 0, it stops a
   non-looping emitter.
4. It hides the emitter where its view mask says so:
   - in first person, an emitter shown only in third person;
   - in third person, an emitter shown only in first person.
5. It emits one particle each time the age passes the next emission time:
   - The speed comes from the `positionalSpeed` samples along the emitter's
     own axes.
   - The position is the emitter's position plus the `relativePosition`
     offsets plus speed × offset.
   - The roll is `trunc(zRotation / snap) × snap + startRotation`, in degrees,
     about the dof axis.
   - Without `addChild`, the roll turns the spawn transform. With `addChild`,
     the particle becomes the emitter's child, with its relative transform
     rolled, and it follows the emitter.
   - The next emission comes `|1 / intensity|` later, or 100 s when the
     intensity is about 0.

## Particle (`Particle` 0x649d24.., `Particle::handleUpdate`)

The defaults are:

| field | default |
|---|---|
| `timeToLive` | 10 (a negative sample becomes 0.5) |
| `size` | 1 |
| `transparency` | 0 |
| `sizeModifier` | 1/1/1 |
| `transparencyGraph` | 0/0/0/1 |

Each update does the following:

1. It adds the elapsed time to the age.
2. It scales each axis by `size × sizeModifier`, but only where that axis's
   modifier is greater than 0.
3. Its opacity is the graph (`x t³ + y t² + z t + w`) evaluated at
   age / lifetime, clamped to 0..1, times 1 − `transparency`.
4. It is destroyed once the age reaches the lifetime.

## How it is drawn (`RendDX9.dll` 0x101754e0 → 0x10175330)

The old particles' meshes are drawn by the `MeshParticles` pass:

- 0x10175330 selects technique 1 through 0x101b02a0, which is
  `MeshParticleMesh.fx`'s **Additive**: ONE/ONE, no culling, no fog, no depth
  write.
- COLOR1 = COLOR2 = 1, `COLORBLENDGRAPH` 0, `LightmapIntensityOffset` 1.
- Each instance's alpha goes in through `AgeAndAlphaArray` (0x101b00f0).

Ours uploads slot 0 of the mesh as additive ranges and sets the alpha as
`DrawItem::particleOpacity`.

## The M4/M16's flash in the data

`e_muzz_m4` (`Effects/weapons/muzzleflashes/emitters/e_Muzz_M4/e_Muzz_M4.tweak`):

- `em_Muzz_M4_3p` is shown in third person only and `em_muzz_m4_1p` in first
  person only.
  - Both have intensity 10 (one particle per round), `startRotation ±3`,
    `zRotation ±180` snapped to 60, `noPhysics 1` and `addChild 1`.
- The other children are not drawn yet:
  - a light source;
  - three sprite systems;
  - a smoke puff;
  - the start sound.

The two particles differ:

| particle | lifetime | size | mesh |
|---|---|---|---|
| `p_muzz_m4_3p` | 0.02 | 1.1–1.5 | 336 vertices along the barrel, z 0..0.43 |
| `p_muzz_m4_1p` | 0.02 | 1.1–1.3 | one 0.42 m quad across the barrel (z = 0), facing the eye |

## The bundle's sprite systems and light (28 December)

- **`SpriteParticleSystem`** children run through `particles::SpriteEmitter`
  (docs/functions/sprite-particles.md), with their quads made the way
  `AmbientEffects` makes them.
  - Each round starts a new run. Whether the engine restarts its one instance
    instead is **not read**.
  - The view mask is the one the `Emitter` uses: `showInFirstPerson` and
    `showInThirdPerson`. That the sprite systems take it the same way is
    inferred.
  - `isLocalSystem` is byte +0x21d of the renderer template. Its setter is
    slot +0x114 of the vtable `RendDX9.dll` 0x1021f300 (`set byte +0x21d`), and
    its getter 0x101777e0 is slot +0x118. Those are OpenBF2's
    `ParticleSystemManager` slots for `setIsLocalSystem` and `getIsLocalSystem`.
  - The renderer draws a local system's positions through the instance matrix.
    Ours carries the live particles by the frame's change since the last update,
    so they ride the barrel.
  - Every update, the emitter's direction and axes are turned into the world by
    the weapon's current frame.
- **A point `LightSource`** is read with the same fields `SmokeFlare` reads, and
  it runs the same `LightSource::handleFrameUpdate` (Linux 0x63e5d0).
  - The M4's light has `enabled 0`, so it goes off after two frame updates. Its
    `flicker` is 0.1, `attenuationRange2` is 2 and its colour is 1/0.95/0.7.
  - `intensity 0.7` is not applied, as in `SmokeFlare`.
- **The effect lights now reach the renderer.**
  - `MeshRenderer::setEffectLights` had no caller. The session now hands it this
    frame's lights each frame: the rounds' lights plus the lights of the world's
    bundles (`WorldView::effectLights`: the grenades' blasts and the cell
    effects).
  - The renderer takes four, and they are taken nearest the eye first. Both the
    four and the order are ours.
- **Checked live with our M4:**
  - The flash quad, the `flare_star1` glow and the smoke puff are on screen.
  - The report counts 531 sprite runs and 144 frames lit by an effect light.
  - **The light was not checked on screen.** At 2 m range, its effect on a frame
    was not isolated.

## Vehicle guns (28 December)

- `uploadVehicleParts` keeps every `GenericFireArm` in the vehicle's tree, with
  the turret joints above it and its rest place.
- Every frame, `WorldView::vehicleGuns` runs each armed seat's weapon 0 on that
  seat's player's firing state (the player's 0x40):
  - `VehicleHudComp::getGuiIndex` (Linux 0x5bf4c0) takes weapon 0 first.
  - The seat's object is the vehicle's id plus the seat's index.
  - The weapon runs its own components at the 1/30 tick:
    - `game::WeaponFire`: the rate, and the rule that a single-fire weapon fires
      on a press only (`fire.addFireRate 0` for the tank guns);
    - `game::WeaponAmmo`: the magazine and the reload (`ammo.magSize 1`,
      `autoReload 1` for the M1A2 and the T-90).
  - That the firing state is the trigger is **inferred**, as it is for soldiers.
  - The first version reset a plain clock whenever that state dropped, and a
    tank fired twice in six frames. With the components, an M1A2 or a T-90
    fires about every six seconds.
- A round starts the gun's effects (`e_muzz_tank` and others) on the gun's frame
  this frame: the hull × the networked turret angles × the gun's rest place.
  It also plays the gun's `…fire3p…` sound (`gunSound`).
- **Checked live** with `--watch-gunner --screenshot-on-gun`:
  - a bot's T-90: the flash and glow stand at the end of the barrel, turned with
    the networked turret;
  - one run counted eight rounds in 5000 frames.
- **Not done:**
  - our own vehicle's guns (our seat's rounds come only through the server's
    firing state);
  - the first-person variants inside a vehicle;
  - the magazines a ghost's gun runs out of (it can run dry on a long life,
    because the server's ammunition is not read);
  - projectiles and impacts.

## Where the weapon object stands (inferred)

The flash's `setPosition` is measured from the weapon object's own frame. We
take that frame from the bone carrying the weapon's geometry part 0:

- **first person:** bone 0x36 (`kFirstWeaponBone1p`, BF2.exe 0x61f630), on
  `firstPersonRoot`;
- **third person:** bone 64 (`kFirstWeaponBone`).

That the object's frame **is** part 0's frame is inferred from the part binding
(the parts' vertices are in their bone's frame). The engine's own placement of
the weapon object was not read.

## Checked

On the live server (Karkand coop) the following was checked:

- **Our M4, `--fire-at`:** 19 rounds started the effect, 17 particles were
  drawn, and the flash is on screen on the frames after each round.
- **A bot's M249, `--watch-soldier`:** the third-person flash stands on the
  muzzle along the barrel, and the frame before shows none.
  `OBF2_TRACE_FIRE=1` prints each frame that draws one, with its position.
- **The original was not compared:** there is no frame dump of a round.

## Not done

- The start sound inside the bundle. Our fire sound is `CombatFeedback` and
  `gunSound`.
- The emitters' physics: `noPhysics 0` with speed and spin.
  - Particles with mobile physics are skipped and logged. These are the shell
    ejections (`p_shell_*`, `RotationalPoint`).
- The `intensityOverTime` and `sizeOverTime` curves (taken as 1; a template
  that sets one is logged).
- The alternate templates and `lodDistance`.
