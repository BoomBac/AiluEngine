#pragma once

namespace Ailu::Build
{
    // ResourceMgr and default render features load these independently of the project asset graph.
    inline constexpr const char *kRuntimeInitializationFiles[] = {
        "Fonts/msdf/Open_Sans/atlas.png", "Fonts/msdf/Open_Sans/atlas.json",
        "Licenses/FreeType/FTL.TXT", "Licenses/FreeType/LICENSE.TXT", "Licenses/FreeType/NOTICE.txt",
        "Licenses/Jolt/LICENSE",
        "Materials/StandardPBR.alasset",
        "Textures/ltc_1.dds", "Textures/ltc_2.dds", "Textures/rgba-noise-medium.png",
        "Textures/blue_noise.alasset", "Textures/blue_noise.jpg",
        "Textures/terrain_height.alasset", "Textures/terrain_height.png",
        "Textures/terrain_color.alasset", "Textures/terrain_color.png",
        "Textures/ibl_brdf_lut.alasset", "Textures/ibl_brdf_lut.dds",
        "Textures/weather_map.alasset", "Textures/weather_map.png",
        "Meshs/src_res/cube.alasset", "Meshs/src_res/cube.fbx",
        "Meshs/src_res/sphere.alasset", "Meshs/src_res/sphere.fbx",
        "Meshs/src_res/plane.alasset", "Meshs/src_res/plane.fbx",
        "Meshs/src_res/monkey.alasset", "Meshs/src_res/monkey.fbx",
        "Meshs/src_res/capsule.alasset", "Meshs/src_res/capsule.fbx",
        "Meshs/src_res/cone.alasset", "Meshs/src_res/cone.fbx",
        "Meshs/src_res/cylinder.alasset", "Meshs/src_res/cylinder.fbx",
        "Meshs/src_res/torus.alasset", "Meshs/src_res/torus.fbx",
        "Meshs/src_res/terrain_plane.alasset", "Meshs/src_res/terrain_plane.fbx"
    };
}
