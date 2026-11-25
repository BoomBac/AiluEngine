#include "Render/RenderingData.h"

#include <array>
#include <iostream>

using namespace Ailu::Render;

int main()
{
    struct Case
    {
        ERenderPurpose _purpose;
        bool _requested;
        bool _ready;
        ERenderPath _expected;
    };

    constexpr std::array cases{
        Case{ERenderPurpose::kCamera, false, false, ERenderPath::kDeferred},
        Case{ERenderPurpose::kCamera, false, true, ERenderPath::kDeferred},
        Case{ERenderPurpose::kCamera, true, false, ERenderPath::kDeferred},
        Case{ERenderPurpose::kCamera, true, true, ERenderPath::kPathTracing},
        Case{ERenderPurpose::kReflectionProbe, true, true, ERenderPath::kDeferred},
        Case{ERenderPurpose::kStaticDiffuseProbe, true, true, ERenderPath::kDeferred}
    };

    for (const auto &test_case : cases)
    {
        const auto actual = ResolveRenderPath(test_case._purpose, test_case._requested, test_case._ready);
        if (actual != test_case._expected)
        {
            std::cerr << "RenderPath resolution mismatch: purpose=" << static_cast<unsigned>(test_case._purpose)
                      << " requested=" << test_case._requested << " ready=" << test_case._ready << '\n';
            return 1;
        }
    }

    std::cout << "RenderPathContractSmoke PASS: " << cases.size() << " cases\n";
    return 0;
}
