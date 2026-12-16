// Structures: villages, walled cities, outposts, ruins, oases, camps and shrines.
//
// A structure is laid out once, as a list of pieces in world space (a house here, a stretch of wall
// there, a person by the well), purely from its seed: layoutStructure() always gives the same list. Each
// chunk builds the pieces whose anchor (x, z) falls inside it, so a structure can spread over many chunks
// and still come out whole. Keep pieces small (a wall run longer than ~12 m should be split) so one chunk
// never draws far outside its own square. The ground under a structure is already flat at s.base within
// s.radius (WorldGen::ground), blending back to the natural land out to 1.35 x radius.
//
// Far chunks (LOD 1) build only pieces marked `landmark` (city walls, towers, the keep): what you'd see
// on the skyline from 100+ m.
#pragma once
#include <string>
#include <vector>

#include "worldgen.h"

namespace ash {

struct Piece {
    enum Type : int {
        HOUSE,      // a house: a = width, b = depth, c = wall height, d = roof height;
                    //   lit = warm windows, flag = chimney; color/color2 = plaster/roof tint (0 = default).
                    //   style 0 timber frame, 1 timber with snow on the roof, 2 flat-roofed adobe, 3 church nave.
                    //   A wall height over 4.2 gets a second storey of windows and a jetty band.
        FENCE,      // a fence from (x, z) to (a, b)
        FIRE,       // a camp or hearth fire: a = scale (0 = 1.35)
        LANTERN,    // a lantern post
        WOODPILE,
        PROP,       // a pack mesh: name = mesh, a = scale (0 = 1), b = collider fraction
        PERSON,     // someone standing here, facing rot: role = what they do; name = mesh ("" = pick by role)
        STREET,     // a dirt or cobbled street from (x, z) to (a, b), c = half width (0 = 1.6), d = arc length at start; flag = cobbles
        RUIN_WALL,  // a broken wall from (x, z) to (a, b): c = height, d = thickness
        WALL,       // a whole stone wall from (x, z) to (a, b): c = height, d = thickness; flag = battlements
        TOWER,      // a round stone tower: a = radius, b = height; flag = conical roof (color2 = its colour);
                    //   name "cross" = a church spire topped by a cross, "ruin" = a broken stump
        CAIRN,      // a stack of stones: a = scale
        SHRINE,     // an ember shrine: a = the ember's biome index
        WELL,
        STALL,      // a market stall: color = awning colour
        TENT,       // a canvas tent: a = size; color = canvas; flag = long A-frame tent instead of a cone
        GATE,       // a gatehouse: two round towers and an arched span. The passage runs along local z
                    //   (rot as for houses); a = clear passage width, b = tower height, c = wall height,
                    //   d = tower radius; color2 = roof / banner colour; flag = portcullis down
        KEEP,       // a castle keep with corner turrets: a = width (x), b = depth (z), c = wall height,
                    //   rot axis aligned, the door faces local +z; color2 = roof / banner colour
        BANNER,     // a banner on a pole: a = pole height, b = cloth width, c = cloth length; color = cloth
        FIELD,      // a farm field: a = width (x), b = depth (z) (rot 0 / PI/2 swaps them); name = crop
                    //   ("wheat", "greens", "soil", "pumpkin"); flag = a scarecrow stands in it
        FOUNTAIN,   // a stone fountain: a = radius
        POOL,       // a pond with a stone rim: a = radius
        PALISADE,   // a log palisade from (x, z) to (a, b): c = height
        BEAM,       // a log or rafter from (x, z) to (a, b), c / d = its height above the ground at each end;
                    //   name "char" = burnt black
        PALM,       // a palm tree: a = scale
        BLOCK,      // a plain box of stone or wood: a, b, c = width, height, depth; d = lift above the ground; name = "stone" | "wood" |
                    //   "plaster" | "sandstone"; color = tint
    };
    Type type = PROP;
    float x = 0, z = 0, rot = 0;
    float a = 0, b = 0, c = 0, d = 0;
    bool lit = false, flag = false, landmark = false;
    int style = 0;
    uint32_t color = 0, color2 = 0;
    std::string name, role;
};

// Optional visual budget for baked structures. Construct on the building thread around
// buildStructures(c), beside (not instead of) its normal GeoDetailScope. Pass true only for
// the review Balanced build. Thread-local, default off, restores the enclosing scope on exit.
// Does not select chunk LOD or pieces. FULL chunks retain the original meshes.
class StructureBudgetScope {
public:
    explicit StructureBudgetScope(bool enabled);
    ~StructureBudgetScope();
    StructureBudgetScope(const StructureBudgetScope&) = delete;
    StructureBudgetScope& operator=(const StructureBudgetScope&) = delete;
private:
    bool prev_;
};

// Wall-mounted window trim with its visible face towards local +Z. A box normally; under
// the visual budget in GEO_SIMPLE, just its front face (same position, normal and planar UV).
struct Geo;
Geo structureWindowBar(float width, float height, float depth);

// Lays out a structure (pure: same structure, same pieces).
void layoutStructure(const Structure& s, const WorldGen& gen, std::vector<Piece>& out);

// Whether a character model was made for a role (its entry in the cast table lists a matching word).
bool characterSuits(const std::string& mesh, const std::string& role);

}  // namespace ash
