#include "obf2/server/materials.h"

#include "obf2/con/interpreter.h"

namespace obf2::server {
namespace {

class NoFiles : public con::FileProvider {
 public:
  std::optional<std::string> loadText(std::string_view) override { return std::nullopt; }
};

// `Material.active <id>` makes a material current; the properties after it write
// into it (`MaterialManager`'s console commands, the names as the data spells them).
con::Interpreter::CommandFn feeder(std::array<SurfaceMaterial, MaterialTable::kCount>& materials) {
  return [&materials, current = static_cast<SurfaceMaterial*>(nullptr)](
             const con::Command& command) mutable {
    const std::string& path = command.lowerPath;
    if (path == "material.active") {
      const int id = command.argInt(0).value_or(-1);
      current = id >= 0 && id < MaterialTable::kCount ? &materials[static_cast<std::size_t>(id)]
                                                      : nullptr;
      if (current != nullptr) current->defined = true;
      return;
    }
    if (current == nullptr) return;
    if (path == "material.name") current->name = std::string(command.argStr(0));
    else if (path == "material.type") current->type = command.argInt(0).value_or(current->type);
    else if (path == "material.friction") {
      current->friction = command.argFloat(0).value_or(current->friction);
    } else if (path == "material.elasticity") {
      current->elasticity = command.argFloat(0).value_or(current->elasticity);
    } else if (path == "material.resistance") {
      current->resistance = command.argFloat(0).value_or(current->resistance);
    } else if (path == "material.haswaterphysics") {
      current->hasWaterPhysics = command.argBool(0).value_or(false);
    }
  };
}

}  // namespace

MaterialTable MaterialTable::load(FileSystem& files) {
  MaterialTable table;
  con::Interpreter interpreter(files, feeder(table.materials_));
  interpreter.runFile("common/material/materialManagerDefine.con");
  return table;
}

MaterialTable MaterialTable::parse(const std::string& text) {
  MaterialTable table;
  NoFiles none;
  con::Interpreter interpreter(none, feeder(table.materials_));
  interpreter.runText(text, "materialManagerDefine.con");
  return table;
}

int MaterialTable::count() const {
  int n = 0;
  for (const auto& material : materials_) n += material.defined ? 1 : 0;
  return n;
}

}  // namespace obf2::server
