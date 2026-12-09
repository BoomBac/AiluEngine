#include "pch.h"
#include "Assets/AssetStorage.h"
#include "Assets/DerivedDataCache.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/StringEncoding.h"
#include <algorithm>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        const Array<String, 3> kSchemes = {"engine://", "editor://", "project://"};
        const Path kEmptyRoot;
    }

    AssetStorage::AssetStorage() = default;
    AssetStorage::~AssetStorage() = default;

    bool AssetStorage::Configure(const AssetSystemInitConfig &config, String &error)
    {
        error.clear();
        if (config._engine_root.empty())
        {
            error = "Engine resource root is required";
            return false;
        }
        if (config._mount_project && (config._project_root.empty() || config._project_asset_root.empty() ||
            config._project_library_root.empty() || config._project_database_path.empty()))
        {
            error = "Project mount requires root, asset, library and database paths";
            return false;
        }
        Vector<AssetMount> mounts;
        mounts.push_back({EAssetDomain::kEngine, kSchemes[0], config._engine_root.lexically_normal(),
                          config._engine_root / "assetdb.alasset", true});
        if (config._mount_editor && !config._editor_root.empty())
        {
            mounts.push_back({EAssetDomain::kEditor, kSchemes[1], config._editor_root.lexically_normal(),
                              config._editor_root / "assetdb.alasset", true});
        }
        if (config._mount_project)
        {
            mounts.push_back({EAssetDomain::kProject, kSchemes[2], config._project_asset_root.lexically_normal(),
                              config._project_database_path.lexically_normal(), config._read_only});
        }
        if (config._validate_builtin_roots)
        {
            for (const auto &mount : mounts)
            {
                if (mount._domain == EAssetDomain::kProject)
                {
                    continue;
                }
                std::error_code path_error;
                if (!std::filesystem::is_directory(mount._asset_root, path_error) || path_error ||
                    (config._runtime_manifest_path.empty() && !std::filesystem::is_regular_file(mount._database_path, path_error)) || path_error)
                {
                    error = "Builtin asset root/database is unavailable: " + PathUtils::ToUtf8(mount._asset_root);
                    return false;
                }
            }
        }
        Scope<DerivedDataCache> cache;
        if (!config._cpu_only && !config._read_only && !config._cache_root.empty())
        {
            try
            {
                cache = MakeScope<DerivedDataCache>(config._cache_root.wstring());
            }
            catch (const std::exception &exception)
            {
                error = "Cache root is unavailable: " + String(exception.what());
                return false;
            }
        }
        const bool changed = _mounts.size() != mounts.size() || !std::equal(_mounts.begin(), _mounts.end(), mounts.begin(),
            [](const AssetMount &a, const AssetMount &b)
            {
                return a._domain == b._domain && a._asset_root == b._asset_root && a._database_path == b._database_path && a._read_only == b._read_only;
            }) || _manifest_path != config._runtime_manifest_path.lexically_normal();
        _mounts = std::move(mounts);
        _project_root = config._mount_project ? config._project_root.lexically_normal() : Path{};
        _project_library_root = config._mount_project ? config._project_library_root.lexically_normal() : Path{};
        _manifest_path = config._runtime_manifest_path.lexically_normal();
        _cpu_only = config._cpu_only;
        _cache = std::move(cache);
        if (changed)
        {
            ++_mount_epoch;
        }
        return true;
    }

    bool AssetStorage::MountProject(const AssetSystemProjectMountConfig &config, String &error)
    {
        error.clear();
        if (FindMount(EAssetDomain::kProject) != nullptr)
        {
            error = "A project domain is already mounted";
            return false;
        }
        if (config._project_root.empty() || config._project_asset_root.empty() || config._project_library_root.empty() || config._project_database_path.empty())
        {
            error = "Project mount requires root, asset, library and database paths";
            return false;
        }
        Scope<DerivedDataCache> cache;
        if (!_cpu_only && !config._read_only && !config._cache_root.empty())
        {
            try
            {
                cache = MakeScope<DerivedDataCache>(config._cache_root.wstring());
            }
            catch (const std::exception &exception)
            {
                error = "Cache root is unavailable: " + String(exception.what());
                return false;
            }
        }
        _mounts.push_back({EAssetDomain::kProject, kSchemes[2], config._project_asset_root.lexically_normal(),
                           config._project_database_path.lexically_normal(), config._read_only});
        _project_root = config._project_root.lexically_normal();
        _project_library_root = config._project_library_root.lexically_normal();
        _cache = std::move(cache);
        ++_mount_epoch;
        return true;
    }

    void AssetStorage::UnmountProject(const Path &fallback_cache_root)
    {
        if (FindMount(EAssetDomain::kProject) == nullptr)
        {
            return;
        }
        std::erase_if(_mounts, [](const AssetMount &mount) { return mount._domain == EAssetDomain::kProject; });
        _project_root.clear();
        _project_library_root.clear();
        _cache.reset();
        if (!_cpu_only && !fallback_cache_root.empty())
        {
            try
            {
                _cache = MakeScope<DerivedDataCache>(fallback_cache_root.wstring());
            }
            catch (const std::exception &)
            {
                _cache.reset();
            }
        }
        ++_mount_epoch;
    }

    void AssetStorage::Clear()
    {
        if (!_mounts.empty())
        {
            ++_mount_epoch;
        }
        _mounts.clear();
        _project_root.clear();
        _project_library_root.clear();
        _manifest_path.clear();
        _cache.reset();
        _cooked_payloads.clear();
    }

    const AssetMount *AssetStorage::FindMount(EAssetDomain domain) const
    {
        const auto mount = std::find_if(_mounts.begin(), _mounts.end(), [domain](const AssetMount &entry) { return entry._domain == domain; });
        return mount == _mounts.end() ? nullptr : &*mount;
    }

    const Path &AssetStorage::Root(EAssetDomain domain) const
    {
        const auto *mount = FindMount(domain);
        return mount == nullptr ? kEmptyRoot : mount->_asset_root;
    }

    bool AssetStorage::IsReadOnly(EAssetDomain domain) const
    {
        const auto *mount = FindMount(domain);
        return mount == nullptr || mount->_read_only;
    }

    EAssetDomain AssetStorage::GetDomain(StringView uri, EAssetDomain default_domain)
    {
        for (size_t index = 0u; index < kSchemes.size(); ++index)
        {
            if (uri.starts_with(kSchemes[index]))
            {
                return static_cast<EAssetDomain>(index);
            }
        }
        return default_domain;
    }

    bool AssetStorage::NormalizeUri(StringView input, String &out_uri, EAssetDomain default_domain)
    {
        out_uri.clear();
        WString wide;
        if (input.empty() || input.find('\0') != StringView::npos || !Utf8ToWide(input, wide))
        {
            return false;
        }
        String path(input);
        std::replace(path.begin(), path.end(), '\\', '/');
        const bool has_scheme = PathUtils::IsLogicalAssetUri(path);
        if ((!has_scheme && (path.front() == '/' || path.find(':') != String::npos)) || default_domain == EAssetDomain::kRuntime)
        {
            return false;
        }
        const size_t start = has_scheme ? path.find("://") + 3u : 0u;
        size_t depth = 0u;
        for (size_t position = start; position < path.size();)
        {
            const size_t separator = path.find('/', position);
            const size_t end = separator == String::npos ? path.size() : separator;
            const StringView segment(path.data() + position, end - position);
            if (segment == "..")
            {
                if (depth == 0u)
                {
                    return false;
                }
                --depth;
            }
            else if (!segment.empty() && segment != ".")
            {
                if (segment.find(':') != StringView::npos)
                {
                    return false;
                }
                ++depth;
            }
            position = end == path.size() ? end : end + 1u;
        }
        if (has_scheme)
        {
            size_t relative_start = start;
            while (relative_start < path.size() && path[relative_start] == '/')
            {
                ++relative_start;
            }
            out_uri = path.substr(0u, start) + path.substr(relative_start);
        }
        else
        {
            out_uri = kSchemes[static_cast<size_t>(default_domain)] + path;
        }
        String canonical;
        if (!PathUtils::NormalizeLogicalAssetUri(out_uri, canonical))
        {
            out_uri.clear();
            return false;
        }
        out_uri = std::move(canonical);
        return true;
    }

    bool AssetStorage::Resolve(StringView input, Path &out_path, EAssetDomain default_domain) const
    {
        out_path.clear();
        String uri;
        if (!NormalizeUri(input, uri, default_domain))
        {
            return false;
        }
        const auto *mount = FindMount(GetDomain(uri, default_domain));
        if (mount == nullptr)
        {
            return false;
        }
        Path relative;
        if (!PathUtils::TryPathFromUtf8(StringView(uri).substr(uri.find("://") + 3u), relative))
        {
            return false;
        }
        out_path = (mount->_asset_root / relative).lexically_normal();
        return true;
    }

    Path AssetStorage::ResolvePath(const String &input) const
    {
        if (PathUtils::IsSystemPath(input))
        {
            return PathUtils::FromUtf8(input);
        }
        Path path;
        if (!Resolve(input, path))
        {
            throw std::invalid_argument("AssetStorage: invalid or unmounted asset URI");
        }
        return path;
    }

    String AssetStorage::GetUri(const Path &path) const
    {
        const Path normalized = path.lexically_normal();
        for (const auto &mount : _mounts)
        {
            const Path relative = normalized.lexically_relative(mount._asset_root);
            if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
            {
                continue;
            }
            String uri;
            const String suffix = relative == "." ? String{} : PathUtils::ToUtf8(relative);
            if (NormalizeUri(mount._scheme + suffix, uri, mount._domain))
            {
                return uri;
            }
        }
        return {};
    }

    void AssetStorage::SetCookedPayload(const Guid &guid, RuntimeCookedPayload payload)
    {
        _cooked_payloads.insert_or_assign(guid, std::move(payload));
    }

    bool AssetStorage::FindCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const
    {
        const auto found = _cooked_payloads.find(guid);
        if (found == _cooked_payloads.end())
        {
            return false;
        }
        out_payload = found->second;
        return true;
    }
}
