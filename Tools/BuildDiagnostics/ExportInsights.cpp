// Raw SDK export complements the unmodified Microsoft sample analyzers.
#include <CppBuildInsights.hpp>
#include <fstream>
#include <iomanip>
#include <string>
#include <windows.h>

using namespace Microsoft::Cpp::BuildInsights;
using namespace Microsoft::Cpp::BuildInsights::Activities;

static std::string Utf8(const wchar_t *value)
{
    if (!value)
    {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, result.data(), size, nullptr, nullptr);
    result.pop_back();
    return result;
}

static std::string Clean(std::string value)
{
    for (auto &character : value)
    {
        if (character == '\t' || character == '\r' || character == '\n')
        {
            character = ' ';
        }
    }
    return value;
}

class ExportInsights : public IAnalyzer
{
public:
    explicit ExportInsights(const std::string &prefix)
        : _events(prefix + ".tsv"), _symbols(prefix + "-symbols.tsv"), _commands(prefix + "-commands.tsv")
    {
        _events << "id\tparent\tkind\tpid\ttid\tstart\tstop\tfrequency\texclusive\tresponsibility\tfe\tfile\tinvocation\tkey\tprimary\tpath\n";
        _symbols << "key\tname\n";
        _commands << "invocation\tcommand\n";
    }

    AnalysisControl OnStopActivity(const EventStack &stack) override
    {
        const auto raw = stack.Back();
        const Activity activity(raw);
        std::string kind;
        std::string path;
        unsigned long long key = 0;
        unsigned long long primary = 0;
        switch (raw.EventId())
        {
        case EVENT_ID_FRONT_END_PASS:
        case EVENT_ID_BACK_END_PASS:
        {
            kind = raw.EventId() == EVENT_ID_FRONT_END_PASS ? "fe" : "be";
            const CompilerPass pass(raw);
            path = Utf8(pass.InputSourcePath() ? pass.InputSourcePath() : pass.OutputObjectPath());
            break;
        }
        case EVENT_ID_FRONT_END_FILE:
            kind = "file";
            path = FrontEndFile(raw).Path();
            break;
        case EVENT_ID_TEMPLATE_INSTANTIATION:
        {
            kind = "template";
            const TemplateInstantiation instance(raw);
            key = instance.SpecializationSymbolKey();
            primary = instance.PrimaryTemplateSymbolKey();
            break;
        }
        case EVENT_ID_COMPILER:
        case EVENT_ID_LINKER:
            kind = raw.EventId() == EVENT_ID_COMPILER ? "cl" : "link";
            path = Utf8(Invocation(raw).WorkingDirectory());
            break;
        default:
            return AnalysisControl::CONTINUE;
        }
        unsigned long long fe = 0;
        unsigned long long file = 0;
        unsigned long long invocation = 0;
        for (size_t index = 0; index + 1 < stack.Size(); ++index)
        {
            const auto ancestor = stack[index];
            if (ancestor.EventId() == EVENT_ID_COMPILER || ancestor.EventId() == EVENT_ID_LINKER)
            {
                invocation = ancestor.EventInstanceId();
            }
            if (ancestor.EventId() == EVENT_ID_FRONT_END_PASS)
            {
                fe = ancestor.EventInstanceId();
            }
            if (ancestor.EventId() == EVENT_ID_FRONT_END_FILE)
            {
                file = ancestor.EventInstanceId();
            }
        }
        const auto parent = stack.Size() > 1 ? stack[stack.Size() - 2].EventInstanceId() : 0;
        _events << raw.EventInstanceId() << '\t' << parent << '\t' << kind << '\t' << raw.ProcessId() << '\t' << raw.ThreadId() << '\t'
                << activity.StartTimestamp() << '\t' << activity.StopTimestamp() << '\t' << raw.TickFrequency() << '\t'
                << activity.ExclusiveDurationTicks() << '\t' << activity.WallClockTimeResponsibilityTicks() << '\t' << fe << '\t' << file << '\t'
                << invocation << '\t' << key << '\t' << primary << '\t' << Clean(path) << '\n';
        return AnalysisControl::CONTINUE;
    }

    AnalysisControl OnSimpleEvent(const EventStack &stack) override
    {
        MatchEventStackInMemberFunction(stack, this, &ExportInsights::OnSymbol);
        MatchEventStackInMemberFunction(stack, this, &ExportInsights::OnCommand);
        return AnalysisControl::CONTINUE;
    }

    void OnSymbol(SimpleEvents::SymbolName symbol)
    {
        _symbols << symbol.Key() << '\t' << Clean(symbol.Name()) << '\n';
    }

    void OnCommand(Invocation invocation, SimpleEvents::CommandLine command)
    {
        _commands << invocation.EventInstanceId() << '\t' << Clean(Utf8(command.Value())) << '\n';
    }

private:
    std::ofstream _events;
    std::ofstream _symbols;
    std::ofstream _commands;
};

int main(int count, char **arguments)
{
    if (count != 3)
    {
        return 2;
    }
    ExportInsights exporter(arguments[2]);
    auto group = MakeStaticAnalyzerGroup(&exporter);
    return Analyze(arguments[1], 1, group);
}
