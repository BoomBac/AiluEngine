#pragma once
#ifndef __IPARSER_H__
#define __IPARSER_H__
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/SmartPtr.h"
#include "generated/IParser.gen.h"

namespace Ailu
{
    class AnimationClip;
    class SkeletonAsset;
    namespace Render
    {
        class Mesh;
        class Texture2D;
        class CubeMap;
    }
}

using Ailu::Render::Mesh;
using Ailu::Render::Texture2D;
using Ailu::Render::CubeMap;

namespace Ailu
{
    class IMeshParser
    {
    public:
        virtual ~IMeshParser() = default;
        virtual void Parser(const WString &sys_path, const MeshImportSetting &import_setting) = 0;
        virtual const List<Ref<AnimationClip>> &GetAnimationClips() const = 0;
        virtual void GetMeshes(List<Ref<Mesh>> &out_mesh) = 0;
        virtual Ref<SkeletonAsset> GetSkeletonAsset() const { return nullptr; }
    };

}// namespace Ailu


#endif// !IPARSER_H__
