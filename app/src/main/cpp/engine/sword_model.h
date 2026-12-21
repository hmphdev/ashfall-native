#pragma once
#include "mesh.h"

namespace ash {
// Duel props, shared by the first-person and world draws. Y=0 is the mouth of
// the scabbard, Y=1 is the tip; the renderer scales Y to the animated span.
MeshBuilder makeDuelSword();
MeshBuilder makeDuelScabbard();
}  // namespace ash
