#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Utils.h"

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <iostream>
#include <string>

int wmain(int argc, wchar_t **argv)
{
    using namespace Ailu;
    using namespace Ailu::Build;
    bool passed = false;
    String error;
    Vector<String> missing;
    RuntimeSuite suite;
    if (argc == 5 && std::wstring(argv[1]) == L"seal")
        passed = RuntimeSuiteProducer::Seal(argv[2], ToChar(argv[3]), ToChar(argv[4]), error);
    else if (argc == 4 && std::wstring(argv[1]) == L"inspect")
        passed = RuntimeSuiteReader::InspectEngineImports(argv[2], argv[3], missing, error);
    else if (argc == 3 && std::wstring(argv[1]) == L"validate")
        passed = RuntimeSuiteReader::Load(argv[2], suite, error);
    else
    {
        std::cerr << "AiluRuntimeSuite seal <suite-root> <player-name> <engine-name>\n"
                     "AiluRuntimeSuite inspect <Player.exe> <Engine.dll>\n"
                     "AiluRuntimeSuite validate <RuntimeSuite.json>\n";
        return 2;
    }

    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(passed);
    writer.Key("error"); writer.String(error.data(), static_cast<rapidjson::SizeType>(error.size()));
    writer.Key("missingImports"); writer.StartArray();
    for (const auto &symbol : missing)
        writer.String(symbol.data(), static_cast<rapidjson::SizeType>(symbol.size()));
    writer.EndArray();
    if (!suite._suite_id.empty())
    {
        writer.Key("suiteId"); writer.String(suite._suite_id.c_str());
        writer.Key("configuration"); writer.String(suite._configuration.c_str());
        writer.Key("fileCount"); writer.Uint64(suite._files.size());
    }
    writer.EndObject();
    std::cout << buffer.GetString() << '\n';
    return passed && std::cout.good() ? 0 : 3;
}
