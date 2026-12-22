// Recursive fractal trees (Quality::fractal, HIGH only): bark + leaf geometry
// grown by an L-system-style recursion, pre-baked into templates so chunk
// workers only transform-and-append. Templates are keyed by family + variant +
// tier; each is a small PakMesh pair (bark opaque; leaves on the family's real
// cutout texture slice, so the alpha-test foliage path treats them exactly
// like pack leaves) so the existing scatter seating, collider and tree-group
// LOD paths treat them exactly like pack trees.
//
// Generation is pure CPU and happens once: Engine::stream prewarms every
// family before the first fractal job (first caller wins; a chunk worker can
// still generate lazily, e.g. headless-sync builds). The template set is
// immutable afterwards, so workers can read it concurrently. Tier 1/2 are
// truncations of the same per-node-seeded growth as tier 0, so an LOD swap
// coarsens the same tree instead of replacing it with an unrelated one.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "assets.h"
#include "mesh.h"

namespace ash {

// Families that grow fractal versions (pack meshes remain the fallback).
bool isFractalFamily(const std::string& family);

// Texture-array slices the templates bake in, resolved by name from the texture pack.
struct FractalLayers {
    int barkOak = 0, barkPine = 0, barkRedwood = 0, barkPalm = 0, barkCherry = 0, barkCharred = 0;
    int leafClump = 0, pineClump = 0, pineSnow = 0, cherryClump = 0, tropicFrond = 0;
};

// The one resolver every caller shares (Engine prewarm, World::build): a
// missing pack name falls back to a sibling slice (except bark_oak /
// anime_leaf_clump, which fall back to slice 0 — a pack missing those breaks
// the game elsewhere anyway) and logs once per name, so the first caller can
// never bake degraded layers.
FractalLayers resolveFractalLayers(const TexturePak& tex);

// Every family that grows a fractal version (the prewarm list; also why the
// Engine never hardcodes it). Layers-agnostic.
const std::vector<std::string>& fractalFamilies();

// Build every template for the given families (idempotent; safe to call early
// and often). `layers` selects the family's bark slice and its real cutout
// leaf slice (anime_leaf_clump / anime_pine_clump / anime_pine_snow /
// anime_cherry_clump / anime_tropic frond region) — see fractal_tree.cpp.
// `tex`, when given, supplies the per-slice cutout flags for PakMesh::cutout.
void ensureFractalTrees(const std::vector<std::string>& families, const FractalLayers& layers,
                        const TexturePak* tex = nullptr);
void ensureFractalTrees(const std::string& family, const FractalLayers& layers, const TexturePak* tex = nullptr);

// Bark + leaves for (family, variant, tier) under one lock (per placed tree,
// not per part); either pointer null when that part generated no geometry.
struct FractalPair { const PakMesh *bark = nullptr, *leaves = nullptr; };
FractalPair fractalPair(const std::string& family, int variant, int tier);

// How many variants each family has (0 = not fractal).
int fractalVariantCount(const std::string& family);

}  // namespace ash
