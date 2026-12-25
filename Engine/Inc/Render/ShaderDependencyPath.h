#pragma once

#include "Framework/Common/Path.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <set>

namespace Ailu::Render
{
    inline Vector<WString> GetEngineShaderIncludePaths(const Path &engine_root)
    {
        Vector<WString> paths;
        if (!engine_root.empty())
        {
            const Path root = std::filesystem::absolute(engine_root).lexically_normal();
            for (const auto *relative : {L"Shaders/", L"Shaders/hlsl/", L"Shaders/hlsl/Compute/", L"Shaders/hlsl/PostProcess/"})
            {
                paths.push_back((root / relative).wstring());
            }
        }
        return paths;
    }

    inline WString NormalizeShaderDependencyPath(const Path &path)
    {
        if (path.empty())
            return {};
        WString normalized = std::filesystem::absolute(path).lexically_normal().wstring();
#ifdef AL_PLATFORM_WINDOWS
        std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                       [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
#endif
        return normalized;
    }

    inline WString NormalizeShaderDependencyPath(const WString &path)
    {
        return NormalizeShaderDependencyPath(Path(path));
    }

    inline std::set<WString> NormalizeShaderDependencyPaths(const std::set<WString> &paths)
    {
        std::set<WString> normalized_paths;
        for (const auto &path : paths)
        {
            if (!path.empty())
                normalized_paths.insert(NormalizeShaderDependencyPath(path));
        }
        return normalized_paths;
    }
}
