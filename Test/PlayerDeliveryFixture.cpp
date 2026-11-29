#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Project/ProjectTemplate.h"

#include <filesystem>
#include <iostream>

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc != 4)
    {
        std::cerr << "usage: PlayerDeliveryFixture <template-root> <artifact-parent> <project-name>\n";
        return 2;
    }
    std::error_code error;
    const auto parent = fs::weakly_canonical(fs::absolute(argv[2]), error);
    if (error || !parent.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || !fs::is_directory(parent))
    {
        std::cerr << "Use an existing parent under F:/AiluEngine/TestArtifacts\n";
        return 2;
    }
    LogMgr::Init();
    Allocator::Init();
    std::cout << std::unitbuf;
    const auto result = CreateProjectFromTemplate(fs::path(argv[1]), "empty", parent.wstring(), PathUtils::ToUtf8(fs::path(argv[3])));
    if (result._succeeded)
        std::cout << "Created through CreateProjectFromTemplate: " << PathUtils::ToUtf8(fs::path(result._project_file)) << '\n';
    else
        std::cerr << result._error_code << ": " << result._message << '\n';
    // Like LauncherProjectTemplateSmoke, this one-shot API tool retains process-lifetime reflection metadata until module unload.
    return result._succeeded ? 0 : 1;
}
