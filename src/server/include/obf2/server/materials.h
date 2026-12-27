#pragma once
// The game's physical materials — `Common/Material/materialManagerDefine.con`,
// `Material.active <id>` and the properties that follow it, the way
// `MaterialManager` keeps them (OpenBF2 MaterialManager; the command names are
// the data's). A contact's friction and resistance are the means of its two
// materials' (`SoldierResponsePhysics::internalImpulseOn`, Linux
// 0x6f2930..0x6f28cf: +0xf4 friction, +0xfc resistance).
#include <array>
#include <optional>
#include <string>

#include "obf2/vfs/filesystem.h"

namespace obf2::server {

struct SurfaceMaterial {
  bool defined = false;
  std::string name;
  int type = 0;
  float friction = 0.0f;
  float elasticity = 0.0f;
  float resistance = 0.0f;
  bool hasWaterPhysics = false;
};

class MaterialTable {
 public:
  // The material ids are a byte (the terrain's map stores one per cell).
  static constexpr int kCount = 256;

  // `Common/Material/materialManagerDefine.con` from the mounted archives.
  static MaterialTable load(FileSystem& files);
  // The table from the script's text (for the test).
  static MaterialTable parse(const std::string& text);

  const SurfaceMaterial* get(int id) const {
    if (id < 0 || id >= kCount || !materials_[static_cast<std::size_t>(id)].defined) return nullptr;
    return &materials_[static_cast<std::size_t>(id)];
  }
  int count() const;

 private:
  std::array<SurfaceMaterial, kCount> materials_{};
};

// A soldier is `Human_body`, material 24 (materialManagerDefine.con) — the one the
// stand-in constants of physics.h were measured against.
inline constexpr int kHumanBodyMaterial = 24;

}  // namespace obf2::server
