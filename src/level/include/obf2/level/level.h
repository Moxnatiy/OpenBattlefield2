#pragma once
// Loading a BF2 level.
//
// A level describes itself in ordinary .con: Heightdata.con gives the size and
// scale of the height map, Terrain.con the patch split and the texture names,
// StaticObjects.con the object placement. So no reversing is needed here at all,
// the interpreter we already have is enough.
//
// One subtlety: a level's Init.con has two branches, and we take the game's —
// the same one the game takes, with no argument. It reads the compiled
// `terraindata.raw` (docs/formats/terraindata.md) where the editor's branch
// would read the source `.raw` height maps and set the `terrain.*` block by
// hand. We took the editor's for a long time because the blob had not been
// reversed; it has been now, and it is the only place the terrain's six near
// materials exist.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "obf2/core/math.h"
#include "obf2/level/terrain_raw.h"
#include "obf2/mesh/bf2_mesh.h"
#include "obf2/vfs/filesystem.h"

namespace obf2::level {

struct HeightmapInfo {
  int size = 0;                  // 1025 — nodes per side
  Vec3f scale{2.0f, 1.0f, 2.0f};  // world units per node / per unit of height
  int bitResolution = 16;
  std::string dataPath;
  // `heightmap.setMaterialScale` and `heightmap.loadMaterialData` (Heightdata.con):
  // the terrain's material map, one byte a cell times the scale squared
  // (`Heightmap::loadMaterialData`, Linux 0x6fc1c0).
  int materialScale = 1;
  std::string materialPath;
  int clusterX = 0;
  int clusterY = 0;
};

struct TerrainInfo {
  int patchSize = 128;
  std::string colormapBase;
  std::string lightmapBase;
  std::string detailmapBase;
  std::string lowDetailmapBase;
  float seaLevel = 0.0f;
  // Whether `heightmapcluster.setSeaWaterLevel` was given. Without it a
  // Heightmap's sea level stays at its ctor's −10000 (BF2.exe 0x6f48f0, +0x60).
  bool seaLevelSet = false;

  // The rest of the `terrain.*` block of Terrain.con. All of it, because it is
  // one block and going back for a field at a time is what rule 3 is about.
  //
  // The sizes are the tiles' own, in texels; the tilings say how many times the
  // level's single low-detail texture repeats over one patch. The engine hands
  // the three of them to the shader as one vector
  // (`RendDX9.dll`, 0x100d9c30, the FARTEXTILING push):
  //
  //   vFarTexTiling = (farSideTiling.x, farSideTiling.y, farTopTiling, farYOffset)
  //
  // and the top tiling has two values, of which the video setting picks one.
  int patchColormapSize = 512;
  int lowDetailmapSize = 512;
  float farSideTiling[2]{5.0f, 5.0f};  // the two side planes
  float farTopTilingHi = 24.0f;      // the top plane, high terrain quality
  float farTopTilingLow = 4.0f;      // the same at low quality
  float farYOffset = 0.0f;           // slides the side planes up the texture
  Vec3f subdivideScale{2.0f, 1.0f, 2.0f};  // terrain.primaryWorldScale, kept whole
  Vec3f waterColor{0.10f, 0.13f, 0.16f};  // renderer.waterColor from Water.con

  // The rest of the water's `Water.con` (`docs/functions/water.md`). The
  // defaults are the water renderer's own when a level names none
  // (`RendDX9.dll`, its constructor 0x100df7c0: +0x6c4 = 10.0, +0x6c8/+0x6cc =
  // 0.1/0.1); all 22 levels name both.
  float waterAnimSpeed = 10.0f;            // renderer.waterAnimSpeed: seconds per cycle
  float waterScroll[2]{0.1f, 0.1f};        // renderer.waterScroll
  // renderer.waterSpecularColor: rgb and a strength in w; ...SpecularPower the
  // exponent. Every level names both. The renderer's defaults for them are not
  // read, so a level without them gets no highlight rather than a made-up one.
  float waterSpecularColor[4]{0.0f, 0.0f, 0.0f, 0.0f};
  float waterSpecularPower = 1.0f;
  // `renderer.waterAlphaHeightMul` / `renderer.waterAlphaAdd`: the water's
  // alpha bias, `WaterColor.w` (`RendDX9.dll`, 0x100d9c30, see water.md). No
  // level sets either; the constructor's 0 and 0.32 (+0x738, +0x73c = 0x3ea3d70a).
  float waterAlphaHeightMul = 0.0f;
  float waterAlphaAdd = 0.32f;

  // Fog. `Renderer.fogColor` is 0..255, not 0..1, and
  // `Renderer.fogStartEndAndBase` carries four numbers, not three: start, end,
  // base, and a floor on visibility that ends up as the fog colour's alpha.
  // What each does is measured, see docs/formats/shaders.md.
  Vec3f fogColor{0.69f, 0.72f, 0.77f};
  float fogStart = 0.0f;
  float fogEnd = 0.0f;   // 0 = no fog
  float fogBase = 0.0f;  // the near ramp's slope
  float fogFloor = 1.0f; // the floor that ramp cannot go below

  // Lightmanager.* from Sky.con — stored only, for now.
  Vec3f ambientColor{0.9f, 0.9f, 0.9f};
  Vec3f sunColor{1.0f, 1.0f, 1.0f};

  // The two colours the terrain's baked light map is multiplied by. Sky.con
  // sets them twice, under a condition, and the game takes the second pair:
  //
  //   if v_arg1 == BF2Editor
  //     LightSettings.TerrainSunColor 0.75/0.71/0.57
  //     LightSettings.TerrainSkyColor 0.73/0.64/0.33
  //   else
  //     terrain.sunColor 0.75/0.71/0.57
  //     terrain.GIColor  0.73/0.64/0.33
  //   endIf
  //
  // (`levels/strike_at_karkand/server.zip:Sky.con:7`). `v_arg1` is the editor's
  // own argument, so in the game the `else` runs — the `terrain.*` pair is what
  // must be read, and the `LightSettings.*` pair is the editor's spelling of the
  // same two numbers. The shader calls the second one GI, not sky
  // (`Shaders_client.zip:TerrainShader_Hi.fx:588`, `vGIColor`).
  //
  // The values can exceed 1: they do not merely tint, they brighten.
  Vec3f terrainSunColor{1.0f, 1.0f, 1.0f};
  Vec3f terrainSkyColor{0.6f, 0.7f, 0.9f};

  // The ground's near detail: six materials, each a texture with its own
  // tiling, and the level's chart maps say which of them owns a texel. Terrain.con
  // does not carry them at all — they live only in the compiled blob
  // (docs/formats/terraindata.md), so this is filled from `terraindata.raw` and
  // is empty when the level does not ship one.
  std::vector<TerrainMaterial> materials;
};

// The `Lightmanager.*` block of a level's Sky.con — how the level is lit.
// All twenty-one commands are here; every one of the game's 13 levels sets
// every one of them (rule 3). Which of them the renderer uses is said beside
// each field.
struct Lighting {
  // What static meshes are lit by (`RaShaderSTM.fx:382`): the sun's colour, the
  // sky's, and the direction the sun's light travels — negative Y on every
  // level, since it comes down.
  Vec3f staticSunColor{0.8f, 0.8f, 0.8f};
  Vec3f staticSkyColor{0.3f, 0.35f, 0.4f};
  Vec3f staticSpecularColor{0.4f, 0.38f, 0.32f};  // read; no specular yet
  Vec3f sunDirection{-0.26f, -0.80f, -0.54f};
  // The shader adds this whole, gated by the light map's red channel. Zero on
  // most levels, 0.30 grey on some.
  Vec3f singlePointColor{0.0f, 0.0f, 0.0f};
  bool enableSun = true;

  // Vegetation has lighting of its own (`RaShaderTrunkOG.fx`, `RaShaderLeaf.fx`).
  // Read; not used yet.
  Vec3f treeAmbientColor{0.2f, 0.25f, 0.3f};
  Vec3f treeSunColor{0.7f, 0.6f, 0.5f};
  Vec3f treeSkyColor{0.0f, 0.0f, 0.0f};

  // Effects (particles, explosions). Read; not used yet.
  Vec3f effectSunColor{0.9f, 0.88f, 0.86f};
  Vec3f effectShadowColor{0.15f, 0.22f, 0.3f};
  float defaultEffectLightAffectionFactor = 1.0f;

  // The general ambient and sun, and the specular tint of the sun. The
  // renderer's own passes use the `static*` triple instead.
  Vec3f skyColor{0.4f, 0.55f, 0.7f};
  Vec3f ambientColor{0.6f, 0.7f, 0.8f};
  Vec3f sunColor{0.7f, 0.7f, 0.7f};
  Vec3f sunSpecColor{0.45f, 0.4f, 0.35f};

  // The hemisphere map: a top-down map of the ground's colour that the engine
  // tints objects near the ground with. `hemiMapManager.setBaseHemiMap <path>
  // <centre> <size> <height>`. Read; not used yet.
  float hemiLerpBias = 0.0f;
  std::string baseHemiMap;
  float hemiMapSize = 0.0f;
  float hemiMapHeight = 0.0f;
};

// The `Skydome.*` block of a level's Sky.con. All fourteen commands are here
// even though only three are drawn yet (rule 3): every one of the game's 13
// levels sets all of them, and leaving a field out is how a format quietly
// stops being whole.
//
// The paths come with Windows separators and no extension —
// `common\textures\sky\karkand_cloudy` — so they are normalised on the way in
// and `.dds` is appended.
struct Sky {
  std::string domeTemplate;   // Skydome.skyTemplate; "skydome" on every level
  std::string cloudTemplate;  // Skydome.cloudTemplate; "cloudlayer" on every level
  std::string texture;        // Skydome.skyTexture — the dome's own map
  float domeRotation = 0.0f;  // Skydome.domeRotation, degrees about Y

  // The cloud layers. Not drawn: they need the scrolling offsets the engine
  // advances per frame, and a second dome.
  bool hasCloudLayer = false;
  bool hasCloudLayer2 = false;
  std::string cloudTexture;
  std::string cloudTexture2;
  float scrollDirection[2]{};
  float scrollDirection2[2]{};
  float fadeCloudsDistances[2]{};  // near/far, the fade the dome's own shader does
  float cloudLerpFactors[2]{};

  // The sun's flare: its own sprite object, drawn additively. Not done.
  std::string flareTexture;
  Vec3f flareDirection{0.0f, 0.0f, 0.0f};
};

// A road from CompiledRoads.con. The `.mesh` format differs from the other
// meshes: the vertices lie relative to the `start` point, and the position is
// accompanied by two pairs of texture coordinates and an alpha for edge fading.
//
// The layout (after Project Dalian, engine/formats/mesh/bf2_road_mesh.cpp):
//   0  u32   version
//   4  float3 start
//   16 float length
//   20 float3 end
//   32 float3 misc
//   48 u32   vertex count      (the header is 52 bytes)
//   then   vertices of 32 bytes each: position, u/v, u1/v1, alpha
//   then   u32 index count and the indices themselves, 16 bits each
struct Road {
  std::string templateName;
  // How hard the markings are mixed over the tiling surface, from the
  // template's `SetBlendFactor`.
  float blendFactor = 1.0f;
  std::string meshPath;
  Vec3f position;
  mesh::RenderMesh geometry;
};

std::optional<mesh::RenderMesh> loadRoadMesh(std::span<const std::byte> bytes,
                                             std::string* error = nullptr);

// Placement from StaticObjects.con: `Object.create` + absolutePosition/rotation.
struct StaticObject {
  std::string templateName;
  Vec3f position;
  Vec3f rotation;  // yaw/pitch/roll in degrees
  bool hasRotation = false;

  // Vegetation is given not by angles but by a ready matrix
  // (`Object.absoluteTransformation`) — with rotation and scale at once.
  bool hasTransform = false;
  Mat4 transform = Mat4::identity();

  // `Object.isOvergrowth 1`: in the original such objects are drawn by a separate
  // vegetation system, and in the file they exist for collision.
  bool isOvergrowth = false;
};

struct Level {
  std::string name;
  TerrainInfo terrain;
  Sky sky;
  Lighting lighting;
  HeightmapInfo primary;
  std::vector<StaticObject> objects;
  std::vector<Road> roads;
  // A road template's name -> how the game paints it. A template names **two**
  // textures and a factor to mix them by:
  //
  //   RoadTemplate.SetBlendFactor 0.85
  //   RoadTemplate.SetIsPrimaryTexture 1
  //   RoadTemplateTexture.SetTextureFile "…/road_desert_2lane_512_2"
  //   RoadTemplate.SetIsPrimaryTexture 0
  //   RoadTemplateTexture.SetTextureFile "…/tarmac_layer1_lowtiling"
  //
  // and the shader mixes them exactly that way (`Road.fx:77`,
  // `lerp(tex1.rgb, tex0.rgb, saturate(fBlendFactor))`): the primary carries
  // the markings on its own UV set, the secondary is the tiling surface under
  // them on a second set.
  struct RoadTemplate {
    std::string primary;    // the markings, sampled with the mesh's uv
    std::string secondary;  // the tiling surface, sampled with uv2
    float blendFactor = 1.0f;
  };
  std::unordered_map<std::string, RoadTemplate> roadTextures;

  // Heights in world units, size*size of them, rows running north to south.
  std::vector<float> heights;
  // The material map (`HeightmapPrimary.mat`), as the file has it; empty when
  // the level names none.
  std::vector<std::uint8_t> materials;

  // The spawn screen's camera — set by the level itself in Init.con:
  //
  //   gameLogic.setBeforeSpawnCamera -50/185/-285 -16/-3/0
  //
  // The first triple is the position, the second the rotation in degrees (yaw,
  // pitch, roll). Until the player has spawned the game looks from exactly
  // there, rather than orbiting the map.
  bool hasBeforeSpawnCamera = false;

  // How far this level lets anyone see, from its own Init.con:
  //
  //   GameLogic.MaximumLevelViewDistance 140
  //
  // It is **not** the fog's end and the two must not be confused: on Strike at
  // Karkand the view distance is 140 and the fog ends at 135, but on Gulf of
  // Oman the view distance is 400 while the fog runs to 450, and on Songhua
  // Stalemate 250 against 300. Every one of the game's levels sets it, from 90
  // (Operation Blue Pearl) to 610 (Dalian Plant).
  //
  // The player's own `VideoSettings.setViewDistanceScale` scales it.
  float maximumViewDistance = 0.0f;

  // The team names also come from the level's Init.con:
  //
  //   gameLogic.setTeamName 1 "CH"
  //   gameLogic.setTeamName 2 "US"
  //
  // This is not merely a caption: it is the string the game substitutes for %s
  // in the point icon's template `Ingame/Flags/Icons/Minimap/%s/miniMap_CP.tga`
  // (BF2.exe, 0x74fb70 — the calls gameLogic->[0x48](1) and (2) are right
  // before the sprintf). The icon directories in the game are called Ch, Eu,
  // Mec, US, Neutral, and the set of team names across all 22 levels is exactly
  // CH, EU, MEC, US. Index 0 is the neutral side.
  std::string teamNames[3];
  // `gameLogic.setTeamFlag <team> <template>` (the level's Init.con: Karkand's 0
  // `flag_neutral`, 1 `flag_mec`, 2 `flag_us`): the flag a control point hoists for
  // a team when its own template names none (`ControlPoint::addFlags`, OpenBF2
  // ControlPoint.cpp; `GameLogic::getTeamFlag`).
  std::string teamFlags[3];

  // The seven kits of each side, in the order the spawn screen shows them. The
  // level names them itself:
  //
  //   gameLogic.setKit 2 0 "US_Specops" "us_light_soldier"
  //
  // — team, row, the kit's ObjectTemplate, the soldier's. The row is the index,
  // so the order is the level's and not ours; across the game's levels it is
  // always Specops, Sniper, Assault, Support, Engineer, Medic, AT, the same
  // order in which `Kits/ai/Objects.ai` creates its seven `kitTemplate`s. The
  // spawn screen asks for exactly this list — `HudInformationLayer`'s kit rows
  // walk seven indices and ask the kit manager for (team, index) (`BF2.exe`,
  // 0x468510, the loop that stops when its running field offset passes 0xe7).
  static constexpr int kKitsPerTeam = 7;
  std::string kits[3][kKitsPerTeam];
  std::string kitSoldiers[3][kKitsPerTeam];

  Vec3f beforeSpawnCameraPos;
  Vec3f beforeSpawnCameraRot;

  float heightAt(int x, int z) const {
    if (x < 0 || z < 0 || x >= primary.size || z >= primary.size) return 0.0f;
    return heights[static_cast<std::size_t>(z) * primary.size + x];
  }

  // The terrain is centred on the origin, as the objects' positions are.
  float worldX(int x) const { return (static_cast<float>(x) - halfExtent()) * primary.scale.x; }
  float worldZ(int z) const { return (static_cast<float>(z) - halfExtent()) * primary.scale.z; }
  float halfExtent() const { return static_cast<float>(primary.size - 1) * 0.5f; }

  // The terrain's height under a point — by bilinear sampling of the height map.
  //
  // Without smoothing a soldier would step from grid node to grid node. It is
  // needed both by the server (it moves the bodies) and by the client (it
  // predicts its own soldier's movement while waiting for a correction), so it
  // lives here, next to the height map itself.
  float groundHeightAt(const Vec3f& position) const;

  // The terrain's height and normal under a point, the engine's way —
  // `Heightmap::getHeightAndNormalInLocalCoords` (Linux server 0x6fbc00), the
  // physics' query (`HeightmapCluster` vtable 0x108, from
  // `SoldierResponsePhysics::internal_checkVsTerrain` 0x6f6128). A grid cell is two
  // triangles split along the diagonal from (x+1, z) to (x, z+1):
  //
  //   fx + fz < 1:  h = h00 + fx (h10 - h00) + fz (h01 - h00)
  //                 normal = (-(h10 - h00) / sx, 1, -(h01 - h00) / sx)
  //   otherwise:    h = h11 + (1 - fx)(h01 - h11) + (1 - fz)(h10 - h11)
  //                 normal = ((h01 - h11) / sx, 1, (h10 - h11) / sx)
  //
  // normalised (0x6fbf53). A cell edge (fx or fz at zero) takes the first triangle
  // (0x6fbf85, 0x6fc018). The engine scales both slopes by the x spacing
  // (`+0x48`, 0x6fbcfd). Phong normals (`+0x54`, 0x6fbdb7) are off: no level sets
  // them. Not read: the material byte the same call returns (0x6fbc7b,
  // `getMaterialFromGrid`, the level's `.mat` file).
  struct GroundContact {
    float height = 0.0f;
    Vec3f normal{0.0f, 1.0f, 0.0f};
    // The cell's material (`getMaterialInWorldCoords`, PE 0x6a9070 →
    // `getMaterialFromGrid`): the coordinate truncated toward zero, not floored as
    // the heights are; the map's byte at scale·gz·scale·size + scale·gx. −1 with
    // no map, or outside it (the engine answers 0 there).
    int material = -1;
  };
  // The material alone, as `getMaterialInWorldCoords` takes it.
  int materialAt(const Vec3f& position) const;
  GroundContact groundContactAt(const Vec3f& position) const;

  // A segment cast at the terrain, the engine's way —
  // `HeightmapCluster::intersectRayInWorldCoords` (Linux 0x701030) and the
  // height map's `intersectRay` (0x6fc510, docs/functions/ragdoll.md):
  //
  //   * a vertical segment (dx² + dz² < 1e-8) asks the height and normal at its
  //     end: a hit when the end is at or under the terrain, `t = end.y − height`
  //     in world units;
  //   * any other walks the cells it crosses, nearest first (the engine descends
  //     a tree of height maxima to the same cells), and in each piece tests the
  //     triangle under the piece's start, then the other one: `t` is the piece's
  //     end's signed distance from the triangle's plane, **in grid units**, and the
  //     hit is where the piece crosses the plane — or its start, when that is under
  //     the plane too.
  //
  // `t` keeps the engine's units: its callers use it as they find it. Water and
  // the material byte are not modelled.
  struct SegmentHit {
    Vec3f point;
    float t = 0.0f;
    Vec3f normal{0.0f, 1.0f, 0.0f};
  };
  std::optional<SegmentHit> castSegment(const Vec3f& start, const Vec3f& end) const;
};

// Mounts the level's server.zip and client.zip at the point Levels/<name>.
bool mountLevel(FileSystem& files, const std::filesystem::path& modDir, std::string_view levelName,
                std::string* error = nullptr);

std::optional<Level> loadLevel(FileSystem& files, std::string_view levelName,
                               std::string* error = nullptr);

// One terrain patch: a grid of patchSize x patchSize quads with its own texture.
struct TerrainPatch {
  int column = 0;
  int row = 0;
  mesh::RenderMesh geometry;
  std::string colormap;  // the path to this patch's .dds
  std::string lightmap;  // the same patch's baked lighting, if present
  // How much of the level's low-detail texture shows through here — the game
  // calls it `lowComponent` and samples it with the patch's own UV
  // (`Shaders_client.zip:TerrainShader_Shared.fx:177`, sampler5Clamp). Red is
  // the top plane's share and blue the mountain sides'.
  std::string lowDetailmap;
  // `Detailmaps/txCCxRR_1.dds` and `_2.dds`: which of the level's six terrain
  // materials owns which texel here. Three channels each, and the six sum to
  // one. A patch that uses only the first three ships no `_2`.
  std::string detailmap;
  std::string detailmap2;
};

// The one texture every patch tiles for its close-up structure, and where it
// comes from: `Levels/<name>/lowdetailtexture.dds`, with the game's own
// fallback when a level ships none (`RendDX9.dll`, 0x1010b380, which builds the
// name as `GLGameLevelPath + "/lowDetailTexture.dds"` and falls back to
// `common/terrain/textures/Default.dds`).
std::string lowDetailTexturePath(const Level& level, const FileSystem& files);

// Patches with no colour map in the game are entirely under water — the game
// does not draw them either. So they are skipped, and the water plane covers the sea.
std::vector<TerrainPatch> buildTerrainPatches(const Level& level, const FileSystem& files);

// The sky dome: the mesh the level's `Skydome.skyTemplate` names, with the
// level's own sky texture put in place of the template's default.
//
// The dome is drawn around the camera, so its geometry comes back in its own
// coordinates — the caller places it. Empty when the level names no sky or the
// mesh is not in the archives.
std::optional<mesh::RenderMesh> buildSkyDome(const Level& level, const FileSystem& files);

// The water surface as the original lays it out: one 65x65 grid per terrain
// patch that reaches down to the water, each a range of its own whose one map
// is that patch's light map (`Lightmaps/txCCxRR.dds`, empty when the level has
// none) — its red channel is the water's opacity, its green the shade
// (`docs/functions/water.md`). The grid's [0, 1] is in each vertex's `uv`.
mesh::RenderMesh buildWater(const Level& level, const FileSystem& files);

}  // namespace obf2::level
