#include "AnimationRuntimeFixture.h"

int main(int argc, char **argv)
{
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    std::cout << std::unitbuf;
    try
    {
        Environment environment(CheckRoot(argc, argv));
        environment.Initialize();
        {
            Assets assets;
            assets.Create();
            Run(assets);
        }
        std::ofstream("report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}";
        std::cout << "AnimationRuntimeSmoke checks=" << s_checks << " result=PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AnimationRuntimeSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
