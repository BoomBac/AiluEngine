#include <set>
#include "Framework/Common/FileWatcher.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Framework/Script/ScriptSystem.h"
#include "Render/GraphicsContext.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/ShaderArtifactCache.h"
#include "Render/ShaderDependencyRegistry.h"
#include "Render/ShaderDependencyPath.h"
#include <algorithm>
#include <cwctype>

namespace Ailu
{
    namespace fs = std::filesystem;

    namespace
    {
        bool IsReloadableChange(FileChangeType type)
        {
            return type == FileChangeType::kAdded || type == FileChangeType::kModified || type == FileChangeType::kRenamed;
        }
    }

    void FileWatchService::AddDirectory(const fs::path &path)
    {
        _directories.emplace_back(path);
    }

    void FileWatchService::AddFile(const fs::path &path)
    {
        _files.emplace_back(path);
    }

    void FileWatchService::Clear()
    {
        _directories.clear();
        _files.clear();
        _known_files.clear();
        _has_snapshot = false;
    }

    void FileWatchService::Snapshot()
    {
        std::set<fs::path> files;
        CollectWatchedFiles(files);

        _known_files.clear();
        _known_files.reserve(files.size());
        for (const auto &file: files)
        {
            std::error_code error;
            const auto write_time = fs::last_write_time(file, error);
            if (!error)
                _known_files[PathUtils::FormatFilePath(file.wstring())] = write_time;
        }
        _has_snapshot = true;
    }

    Vector<FileChangeEvent> FileWatchService::PollChanges()
    {
        Vector<FileChangeEvent> events;
        std::set<fs::path> files;
        CollectWatchedFiles(files);

        if (!_has_snapshot)
        {
            _known_files.reserve(files.size());
            for (const auto &file: files)
            {
                std::error_code error;
                const auto write_time = fs::last_write_time(file, error);
                if (!error)
                    _known_files[PathUtils::FormatFilePath(file.wstring())] = write_time;
            }
            _has_snapshot = true;
            return events;
        }

        HashMap<WString, fs::file_time_type> current_files;
        current_files.reserve(files.size());
        for (const auto &file: files)
        {
            std::error_code error;
            const auto write_time = fs::last_write_time(file, error);
            if (!error)
                current_files[PathUtils::FormatFilePath(file.wstring())] = write_time;
        }

        Vector<WString> added_files;
        for (const auto &[file, last_write_time]: current_files)
        {
            auto it = _known_files.find(file);
            if (it == _known_files.end())
            {
                added_files.emplace_back(file);
                continue;
            }
            if (it->second != last_write_time)
                events.emplace_back(FileChangeEvent{FileChangeType::kModified, file, L""});
        }

        Vector<WString> removed_files;
        for (const auto &[file, last_write_time]: _known_files)
        {
            if (!current_files.contains(file))
                removed_files.emplace_back(file);
        }

        for (const WString &added_file: added_files)
        {
            auto removed_it = std::find_if(removed_files.begin(), removed_files.end(), [&](const WString &removed_file) {
                return _known_files.at(removed_file) == current_files.at(added_file);
            });
            if (removed_it == removed_files.end())
            {
                events.emplace_back(FileChangeEvent{FileChangeType::kAdded, added_file, L""});
                continue;
            }

            events.emplace_back(FileChangeEvent{FileChangeType::kRenamed, added_file, *removed_it});
            removed_files.erase(removed_it);
        }

        for (const WString &removed_file: removed_files)
            events.emplace_back(FileChangeEvent{FileChangeType::kRemoved, removed_file, L""});

        _known_files = std::move(current_files);
        return events;
    }

    Vector<FileChangeEvent> FileWatchService::PollFiles(std::span<const fs::path> files)
    {
        Vector<FileChangeEvent> events;
        for (const auto &path : files)
        {
            const WString key = PathUtils::FormatFilePath(path.wstring());
            auto known = _known_files.find(key);
            std::error_code error;
            const auto write_time = fs::last_write_time(path, error);
            if (error)
            {
                if (error == std::errc::no_such_file_or_directory && known != _known_files.end())
                {
                    events.emplace_back(FileChangeEvent{FileChangeType::kRemoved, key, L""});
                    _known_files.erase(known);
                }
                continue;
            }
            if (known == _known_files.end())
            {
                events.emplace_back(FileChangeEvent{FileChangeType::kAdded, key, L""});
                _known_files.emplace(key, write_time);
            }
            else if (known->second != write_time)
            {
                events.emplace_back(FileChangeEvent{FileChangeType::kModified, key, L""});
                known->second = write_time;
            }
        }
        return events;
    }

    void FileWatchService::AcknowledgeWrite(const fs::path &path)
    {
        std::error_code error;
        if (!fs::exists(path, error) || error)
            return;

        const fs::file_time_type write_time = fs::last_write_time(path, error);
        if (error)
            return;

        _known_files.insert_or_assign(PathUtils::FormatFilePath(path.wstring()), write_time);
    }

    void FileWatchService::CollectWatchedFiles(std::set<fs::path> &out_files) const
    {
        for (const auto &dir: _directories)
        {
            if (!fs::exists(dir))
                continue;

            for (const auto &entry: fs::recursive_directory_iterator(dir))
            {
                if (entry.is_regular_file())
                    out_files.insert(entry.path());
            }
        }

        for (const auto &file: _files)
        {
            if (fs::exists(file) && fs::is_regular_file(file))
                out_files.insert(file);
        }
    }

    void ResourceReloadService::SetEngineConfigPath(const WString &path)
    {
        _engine_config_path = PathUtils::FormatFilePath(path);
    }

    void ResourceReloadService::SetConfigReloadCallback(ConfigReloadCallback callback)
    {
        _config_reload_callback = std::move(callback);
    }

    void ResourceReloadService::Clear()
    {
        _engine_config_path.clear();
        _config_reload_callback = nullptr;
    }

    void ResourceReloadService::ReloadForFile(const FileChangeEvent &event)
    {
        if (!IsReloadableChange(event._type))
        {
            if (event._type == FileChangeType::kRemoved && HasExtension(event._path, {L".lua"}))
                ReloadScript(fs::path(event._path));
            return;
        }

        const WString sys_path = PathUtils::FormatFilePath(event._path);
        // A rename removes the old source identity as well as adding the new path.
        if (event._type == FileChangeType::kRenamed && !event._old_path.empty() && HasExtension(event._old_path, {L".lua"}))
            ReloadScript(fs::path(event._old_path));
        Render::ShaderFileFingerprintCache::Get().Invalidate(sys_path);
        for (const u64 artifact_key : Render::ShaderDependencyRegistry::Get().FindAffectedArtifacts(sys_path))
            Render::ShaderArtifactCache::Get().InvalidateArtifact(artifact_key);
        u16 reload_shader_count = 0;
        u16 reload_compute_count = 0;
        u16 reload_rt_shader_count = 0;
        u16 reload_tex2d_count = 0;

        if (ReloadConfig(sys_path))
            return;

        if (HasExtension(sys_path, {L".hlsl", L".hlsli"}))
        {
            reload_shader_count = ReloadShaderDependencies(sys_path);
            reload_compute_count = ReloadComputeShaderDependencies(sys_path);
            reload_rt_shader_count = ReloadRayTracingShaderDependencies(sys_path);
        }

        if (HasExtension(sys_path, {L".png", L".tga", L".jpg", L".jpeg", L".exr", L".hdr", L".dds", L".ies"}))
            reload_tex2d_count = ReloadTextureDependencies(sys_path);

        if (HasExtension(sys_path, {L".lua"}))
            ReloadScript(fs::path(sys_path));

        if ((reload_shader_count + reload_compute_count + reload_rt_shader_count + reload_tex2d_count) > 0)
        {
            LOG_INFO("Reload {} shader, {} compute shader, {} ray tracing shader, {} texture2d",
                     reload_shader_count, reload_compute_count, reload_rt_shader_count, reload_tex2d_count);
        }
    }

    u16 ResourceReloadService::ReloadShaderDependencies(const WString &sys_path) const
    {
        u16 count = 0;
        const WString normalized_path = Render::NormalizeShaderDependencyPath(sys_path);
        auto &resources = AssetSystem::Get();
        for (const auto &record : resources.Database().Query(AssetQuery{{}, Render::Shader::StaticType()}))
        {
            auto shader = resources.GetHandle<Render::Shader>(record._guid).Resolve();
            if (!shader)
                continue;

            bool match_file = false;
            for (i16 i = 0; i < shader->PassCount(); i++)
            {
                if (match_file)
                    break;
                const auto &pass = shader->GetPassInfo(i);
                for (const auto &source_file: pass._source_files)
                {
                    if (source_file == normalized_path)
                    {
                        match_file = true;
                        resources.MarkAssetForReload(record._guid, EAssetUpdateReason::kSourceChanged);
                        ++count;
                        break;
                    }
                }
            }
        }
        return count;
    }

    u16 ResourceReloadService::ReloadComputeShaderDependencies(const WString &sys_path) const
    {
        u16 count = 0;
        auto &resources = AssetSystem::Get();
        for (const auto &record : resources.Database().Query(AssetQuery{{}, Render::ComputeShader::StaticType()}))
        {
            auto cs = resources.GetHandle<Render::ComputeShader>(record._guid).Resolve();
            if (cs && cs->IsDependencyFile(sys_path))
            {
                resources.MarkAssetForReload(record._guid, EAssetUpdateReason::kSourceChanged);
                ++count;
            }
        }
        return count;
    }

    u16 ResourceReloadService::ReloadRayTracingShaderDependencies(const WString &sys_path) const
    {
        u16 count = 0;
        for (auto *shader: Render::RayTracingShader::GetLiveInstances())
        {
            if (shader != nullptr && shader->IsDependencyFile(sys_path))
            {
                const Guid guid = AssetSystem::Get().GetAssetGuid(shader);
                if (!guid.IsEmpty())
                    AssetSystem::Get().MarkAssetForReload(guid, EAssetUpdateReason::kSourceChanged);
                else if (Render::g_pGfxContext != nullptr)
                    Render::g_pGfxContext->CompileShaderAsync(shader);
                ++count;
            }
        }
        return count;
    }

    u16 ResourceReloadService::ReloadTextureDependencies(const WString &sys_path) const
    {
        u16 count = 0;
        const auto normalized_path = fs::path(sys_path).lexically_normal();
        auto &resources = AssetSystem::Get();
        for (const auto &record : resources.Database().Query(AssetQuery{{}, Render::Texture2D::StaticType()}))
        {
            auto tex = resources.GetHandle<Render::Texture2D>(record._guid).Resolve();
            if (!tex || record._source_reference.empty())
                continue;
            String source = record._source_reference;
            if (!PathUtils::IsSystemPath(source) && source.find("://") == String::npos && source.find('/') == String::npos)
                source = record._uri.substr(0u, record._uri.find_last_of('/') + 1u) + source;
            const Path source_path = PathUtils::IsSystemPath(source) ? PathUtils::FromUtf8(source) : resources.Storage().ResolvePath(source);
            if (source_path.lexically_normal() == normalized_path)
            {
                resources.MarkAssetForReload(record._guid, EAssetUpdateReason::kSourceChanged);
                ++count;
            }
        }
        return count;
    }

    bool ResourceReloadService::ReloadConfig(const WString &sys_path) const
    {
        if (_engine_config_path.empty() || sys_path != _engine_config_path)
            return false;

        if (_config_reload_callback)
            _config_reload_callback();
        return true;
    }

    bool ResourceReloadService::ReloadScript(const fs::path &sys_path) const
    {
        ScriptSystem::Get().OnScriptFileChanged(sys_path);
        return true;
    }

    bool ResourceReloadService::HasExtension(const WString &path, std::initializer_list<WStringView> exts)
    {
        const WString ext = fs::path(path).extension().wstring();
        for (auto candidate: exts)
        {
            if (_wcsicmp(ext.c_str(), WString(candidate).c_str()) == 0)
                return true;
        }
        return false;
    }

    void FileChangeDispatcher::SetReloadService(ResourceReloadService *reload_service)
    {
        _reload_service = reload_service;
    }

    void FileChangeDispatcher::RegisterPathHandler(const WString &path, Handler handler)
    {
        _path_handlers[PathUtils::FormatFilePath(path)].emplace_back(std::move(handler));
    }

    void FileChangeDispatcher::RegisterExtensionHandler(const WString &ext, Handler handler)
    {
        WString normalized_ext = ext;
        if (!normalized_ext.empty() && normalized_ext.front() != L'.')
            normalized_ext.insert(normalized_ext.begin(), L'.');
        std::transform(normalized_ext.begin(), normalized_ext.end(), normalized_ext.begin(), ::towlower);
        _extension_handlers[normalized_ext].emplace_back(std::move(handler));
    }

    void FileChangeDispatcher::AddPostDispatchHandler(Handler handler)
    {
        _post_dispatch_handlers.emplace_back(std::move(handler));
    }

    void FileChangeDispatcher::Clear()
    {
        _reload_service = nullptr;
        _path_handlers.clear();
        _extension_handlers.clear();
        _post_dispatch_handlers.clear();
    }

    void FileChangeDispatcher::Dispatch(const FileChangeEvent &event) const
    {
        FileChangeEvent normalized_event = event;
        normalized_event._path = PathUtils::FormatFilePath(event._path);
        if (!normalized_event._old_path.empty())
            normalized_event._old_path = PathUtils::FormatFilePath(event._old_path);

        if (auto it = _path_handlers.find(normalized_event._path); it != _path_handlers.end())
        {
            for (const auto &handler: it->second)
                handler(normalized_event);
        }

        const WString ext = NormalizeExtension(fs::path(normalized_event._path));
        if (auto it = _extension_handlers.find(ext); it != _extension_handlers.end())
        {
            for (const auto &handler: it->second)
                handler(normalized_event);
        }

        if (_reload_service)
            _reload_service->ReloadForFile(normalized_event);

        for (const auto &handler: _post_dispatch_handlers)
            handler(normalized_event);
    }

    WString FileChangeDispatcher::NormalizeExtension(const fs::path &path)
    {
        WString ext = path.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        return ext;
    }
} // namespace Ailu
