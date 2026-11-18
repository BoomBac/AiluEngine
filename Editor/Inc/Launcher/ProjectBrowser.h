#pragma once

#include "Framework/Math/Guid.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"

#include <filesystem>

namespace Ailu::Editor
{
    struct RecentProjectEntry
    {
        WString _project_file;
        String _display_name;
        String _last_opened_utc;
    };

    struct ProjectPreflightResult
    {
        bool _is_valid = false;
        String _error_code;
        String _message;
        WString _project_file;
        String _display_name;
        Guid _project_guid;
        WString _startup_scene;
    };

    class RecentProjectStore final
    {
    public:
        explicit RecentProjectStore(std::filesystem::path file_path);
        bool Load(Vector<RecentProjectEntry> &out_entries, String &out_warning) const;
        bool RecordOpened(const WString &project_file, const String &display_name, String &out_error) const;
        bool Remove(const WString &project_file, String &out_error) const;
        static std::filesystem::path DefaultPath();

    private:
        std::filesystem::path _file_path;
    };

    ProjectPreflightResult PreflightProject(const WString &project_file);
}
