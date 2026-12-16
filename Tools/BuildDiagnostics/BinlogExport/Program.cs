using Microsoft.Build.Framework;
using Microsoft.Build.Logging;
using System.Text.Json;

if (args.Length != 2)
    throw new ArgumentException("Usage: BinlogExport build.binlog output.jsonl");
using var output = new StreamWriter(args[1]);
var source = new BinaryLogReplayEventSource();
source.AnyEventRaised += (_, e) =>
{
    var context = e.BuildEventContext;
    var data = new Dictionary<string, object>
    {
        ["event"] = e.GetType().Name, ["timestamp"] = e.Timestamp.ToString("o"),
        ["node"] = context?.NodeId ?? -1, ["project"] = context?.ProjectContextId ?? -1,
        ["target"] = context?.TargetId ?? -1, ["task"] = context?.TaskId ?? -1
    };
    switch (e)
    {
        case ProjectStartedEventArgs p:
            data["file"] = p.ProjectFile; data["targets"] = p.TargetNames;
            data["parent_node"] = p.ParentProjectBuildEventContext?.NodeId ?? -1;
            data["parent_project"] = p.ParentProjectBuildEventContext?.ProjectContextId ?? -1;
            break;
        case ProjectFinishedEventArgs p:
            data["file"] = p.ProjectFile; data["success"] = p.Succeeded;
            break;
        case TargetStartedEventArgs t:
            data["name"] = t.TargetName; data["file"] = t.ProjectFile;
            break;
        case TargetFinishedEventArgs t:
            data["name"] = t.TargetName; data["success"] = t.Succeeded;
            break;
        case TaskStartedEventArgs t:
            data["name"] = t.TaskName; data["file"] = t.ProjectFile;
            break;
        case TaskFinishedEventArgs t:
            data["name"] = t.TaskName; data["success"] = t.Succeeded;
            break;
        case TaskCommandLineEventArgs t:
            data["name"] = t.TaskName; data["command"] = t.CommandLine;
            break;
        case BuildErrorEventArgs error:
            data["file"] = error.File; data["line"] = error.LineNumber;
            data["code"] = error.Code; data["message"] = error.Message;
            break;
        case BuildFinishedEventArgs b:
            data["success"] = b.Succeeded; data["message"] = b.Message;
            break;
        case BuildWarningEventArgs:
        case BuildStartedEventArgs:
            data["message"] = e.Message;
            break;
        default:
            return;
    }
    output.WriteLine(JsonSerializer.Serialize(data));
};
source.Replay(args[0]);
