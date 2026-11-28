// glTF 2.0 writer (v1.4). Serializes the current in-memory Scene — the merged
// sources plus every runtime edit the tables carry (M17-01 structure, M7-03
// transforms, material factor writes, light writes) — as a `.gltf` + `.bin`
// pair any glTF 2.0 consumer can read.
//
// v1 surface: node hierarchy (TRS or matrix), mesh primitives (POSITION /
// TEXCOORD_0 / NORMAL / TANGENT / COLOR_0 + indices + material), materials
// (all factor groups, alpha mode, double-sided, unlit/ior/specular/clearcoat/
// sheen/anisotropy/iridescence/transmission/volume/dispersion/
// emissive_strength extensions, the 22 texture slots via image URIs from
// ImageData::sourceKey), samplers, KHR_lights_punctual, skins (joints + IBM),
// animations (M20-02: translation/rotation/scale/weights channels over
// STEP/LINEAR/CUBICSPLINE samplers — the v1.4 gap closed; clip *bindings*
// stay a runtime concept, glTF has no per-node play-this-clip field).
//
// v1 omissions (registered in the checklist): mesh-level morph targets
// (blend shapes; morph weight *animation* IS written via weights channels),
// LOD chains, GLB-embedded images (no PNG encoder in the asset layer),
// texCoord slots > 0 (already dropped by the importer), cameras, extras.

#pragma once

#include <string>

#include "asset/gltf.h"

namespace mr::asset {

// Writes `<gltfPath>` (JSON) and a sibling `<stem>.bin` buffer next to it.
// Image URIs are relative paths from the gltf file's directory back to each
// image's source file (ImageData::sourceKey); embedded images are skipped.
bool writeGltf(const Scene& scene, const std::string& gltfPath, std::string& error);

}
