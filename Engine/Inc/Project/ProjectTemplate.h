#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Project/Project.h"

#include <filesystem>
#include <atomic>

namespace Ailu
{
    struct ProjectTemplateInfo
    {
        String _id;
        String _name;
        String _description;
        std::filesystem::path _content_directory;
        String _project_descriptor;
        WString _startup_scene;
        String _unavailable_reason;
        bool _is_available = false;
    };

    struct ProjectCreationResult
    {
        bool _succeeded = false;
        WString _project_file;
        String _error_code;
        String _message;
    };

    AILU_API bool LoadProjectTemplates(const std::filesystem::path &template_root,
                                       Vector<ProjectTemplateInfo> &out_templates, String &out_error);
    AILU_API ProjectCreationResult CreateProjectFromTemplate(const std::filesystem::path &template_root,
                                                              const String &template_id,
                                                              const WString &parent_directory,
                                                              const String &project_name,
                                                              const std::atomic_bool *cancel_requested = nullptr);
}
