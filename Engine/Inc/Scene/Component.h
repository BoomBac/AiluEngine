#pragma once
#ifndef __COMPONENT_H__
#define __COMPONENT_H__

// SDK compatibility aggregate. Internal users include only the required Scene/Components family contracts.
#include "Scene/ComponentTypes.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/AudioComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Components/WaterComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"

// Preserve the legacy opaque texture declaration without importing the resource implementation.
namespace Ailu
{
    namespace Render
    {
        class Texture2D;
    }
}

// Retain the legacy global resource aliases for callers of this compatibility entry point.
using Ailu::Render::Camera;
using Ailu::Render::Material;
using Ailu::Render::Mesh;
using Ailu::Render::RenderTexture;
using Ailu::Render::SkeletonMesh;

#endif// __COMPONENT_H__
