using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AiluMcp;

/// <summary>
/// Minimal MCP stdio server. Reads newline-delimited JSON-RPC messages from
/// stdin, forwards tool calls to the editor over the named pipe and writes
/// JSON-RPC responses to stdout.
/// </summary>
public sealed class McpServer
{
    private readonly EditorConnection? _editor;

    public McpServer(EditorConnection? editor)
    {
        _editor = editor;
    }

    public void Run()
    {
        Console.InputEncoding = Encoding.UTF8;
        using var stdout = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false))
        {
            NewLine = "\n",
            AutoFlush = true,
        };

        string? line;
        while ((line = Console.ReadLine()) is not null)
        {
            if (string.IsNullOrWhiteSpace(line))
                continue;

            JsonObject? request;
            try
            {
                request = JsonNode.Parse(line)?.AsObject();
            }
            catch (JsonException)
            {
                WriteParseError(stdout);
                continue;
            }
            if (request is null)
                continue;

            var method = request["method"]?.GetValue<string>();
            if (method is null)
                continue; // Inbound response; not expected from the host.

            var id = request["id"];
            if (id is null)
            {
                HandleNotification(method);
                continue;
            }

            JsonObject? result = null;
            JsonObject? error = null;
            try
            {
                switch (method)
                {
                    case "initialize": result = HandleInitialize(); break;
                    case "ping": result = new JsonObject(); break;
                    case "tools/list": result = HandleToolsList(); break;
                    case "tools/call": result = HandleToolsCall(request["params"]?.AsObject()); break;
                    default:
                        error = new JsonObject { ["code"] = -32601, ["message"] = $"method not found: {method}" };
                        break;
                }
            }
            catch (Exception ex)
            {
                error = new JsonObject { ["code"] = -32603, ["message"] = ex.Message };
            }

            var response = new JsonObject { ["jsonrpc"] = "2.0", ["id"] = id?.DeepClone() };
            if (error is not null)
                response["error"] = error;
            else
                response["result"] = result;
            stdout.WriteLine(response.ToJsonString());
        }
    }

    private static void WriteParseError(TextWriter stdout)
    {
        var response = new JsonObject
        {
            ["jsonrpc"] = "2.0",
            ["id"] = null,
            ["error"] = new JsonObject { ["code"] = -32700, ["message"] = "parse error" },
        };
        stdout.WriteLine(response.ToJsonString());
    }

    private static void HandleNotification(string method)
    {
        // notifications/initialized, notifications/cancelled and others need no reply.
        _ = method;
    }

    private static JsonObject HandleInitialize()
    {
        return new JsonObject
        {
            ["protocolVersion"] = "2024-11-05",
            ["capabilities"] = new JsonObject
            {
                ["tools"] = new JsonObject { ["listChanged"] = false },
            },
            ["serverInfo"] = new JsonObject { ["name"] = "ailu-mcp", ["version"] = "0.1.0" },
        };
    }

    private JsonObject HandleToolsList()
    {
        // Rebuild per request: a reconnected editor session may expose a
        // different method set or schema without restarting this sidecar.
        return new JsonObject { ["tools"] = BuildTools() };
    }

    private JsonArray BuildTools()
    {
        if (_editor is null || !_editor.Connect())
            return new JsonArray();
        return ToolCatalog.Build(_editor);
    }

    private JsonObject HandleToolsCall(JsonObject? parameters)
    {
        var name = parameters?["name"]?.GetValue<string>() ?? "";
        // Deep-clone: the request node must not be shared between the inbound
        // JSON-RPC message and the editor pipe message.
        var arguments = parameters?["arguments"]?.DeepClone()?.AsObject() ?? new JsonObject();

        if (_editor is null)
        {
            return ToolError("editor_not_connected",
                "The Ailu editor is not reachable. Start the editor with a project open and retry.");
        }

        var response = _editor.Invoke(name, arguments);
        if (response is null)
        {
            return ToolError("transport_error", "Lost connection to the Ailu editor.");
        }

        var success = response["success"]?.GetValue<bool>() ?? false;
        if (success)
        {
            var content = new JsonArray();
            var data = response["data"] as JsonObject;
            var imageBase64 = data?["image_base64"]?.GetValue<string>();
            if (data is not null)
                data.Remove("image_base64");
            var text = data?.ToJsonString() ?? response["data"]?.ToJsonString() ?? "null";
            if (!string.IsNullOrEmpty(imageBase64))
            {
                content.Add(new JsonObject
                {
                    ["type"] = "image",
                    ["data"] = imageBase64,
                    ["mimeType"] = data?["mime_type"]?.GetValue<string>() ?? "image/png",
                });
            }
            content.Add(new JsonObject { ["type"] = "text", ["text"] = text });
            return new JsonObject
            {
                ["content"] = content,
                ["structuredContent"] = data?.DeepClone(),
                ["isError"] = false,
            };
        }

        var code = response["error"]?["code"]?.GetValue<string>() ?? "error";
        var message = response["error"]?["message"]?.GetValue<string>() ?? "unknown error";
        var request_id = response["request_id"]?.GetValue<long>() ?? 0;
        return ToolError(code, message, request_id, response["error"] as JsonObject);
    }

    private static JsonObject ToolError(string code, string message, long request_id = 0, JsonObject? error = null)
    {
        // JsonNode has one parent; retain the native error and its nested details without moving nodes out of the pipe response.
        var structured_error = error?.DeepClone() as JsonObject ?? new JsonObject();
        structured_error["code"] = code;
        structured_error["message"] = message;
        var text_message = request_id == 0 ? message : $"{message} (request_id={request_id})";
        return new JsonObject
        {
            ["content"] = new JsonArray { new JsonObject { ["type"] = "text", ["text"] = $"{code}: {text_message}" } },
            ["isError"] = true,
            ["structuredContent"] = new JsonObject
            {
                ["error"] = structured_error,
                ["request_id"] = request_id,
            },
        };
    }
}
