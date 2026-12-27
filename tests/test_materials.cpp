// The game's materials (obf2/server/materials.h): `Material.active <id>` and the
// properties after it, as `Common/Material/materialManagerDefine.con` writes them.
#include <cmath>

#include "check.h"
#include "obf2/server/materials.h"

using obf2::server::MaterialTable;

static void testParse() {
  const MaterialTable table = MaterialTable::parse(
      "Material.active 1\n"
      "Material.name \"Water_deep\"\n"
      "Material.type 0\n"
      "Material.friction 1.1\n"
      "Material.elasticity 0\n"
      "Material.resistance 0.02\n"
      "Material.hasWaterPhysics 1\n"
      "\n"
      "Material.active 4\n"
      "Material.name \"Tarmac\"\n"
      "Material.friction 1.2\n"
      "Material.resistance 0.04\n");
  CHECK(table.count() == 2);
  const auto* water = table.get(1);
  CHECK(water != nullptr && water->name == "Water_deep" && water->hasWaterPhysics);
  const auto* tarmac = table.get(4);
  CHECK(tarmac != nullptr && std::fabs(tarmac->friction - 1.2f) < 1e-6f &&
        std::fabs(tarmac->resistance - 0.04f) < 1e-6f && !tarmac->hasWaterPhysics);
  CHECK(table.get(2) == nullptr);
  CHECK(table.get(300) == nullptr);
}

TEST_MAIN({ testParse(); })
