using System.Text.Json.Nodes;

namespace AiluMcp;

/// <summary>
/// Builds MCP tool schemas from the editor's <c>automation.list_methods</c>
/// response so the editor stays the single source of truth for tool metadata.
/// </summary>
public static class ToolCatalog
{
    public static JsonArray Build(EditorConnection editor)
    {
        var tools = new JsonArray();
        var response = editor.Invoke("automation.list_methods", null);
        if (response is null || (response["success"]?.GetValue<bool>() ?? false) == false)
            return tools;

        var methods = response["data"]?["methods"]?.AsArray();
        if (methods is null)
            return tools;

        foreach (var methodNode in methods)
        {
            var method = methodNode?.AsObject();
            if (method is null)
                continue;
            var name = method["name"]?.GetValue<string>() ?? "";
            if (name.Length == 0)
                continue;
            var version = method["version"]?.GetValue<int>() ?? 1;
            var description = method["description"]?.GetValue<string>() ?? "";
            var permission = method["permission"]?.GetValue<string>() ?? "read_only";
            var tool = new JsonObject
            {
                ["name"] = name,
                ["description"] = $"[v{version}] {description} (permission: {permission})",
                ["inputSchema"] = BuildInputSchema(method["input_schema"]?.AsArray()),
                ["annotations"] = new JsonObject
                {
                    ["readOnlyHint"] = permission == "read_only",
                    ["destructiveHint"] = permission == "destructive_write" || permission == "external_effect",
                },
            };
            if (method["strict_input"]?.GetValue<bool>() ?? false)
                tool["inputSchema"]!["additionalProperties"] = false;
            if (method["output_schema"]?.AsArray() is { Count: > 0 } outputParams)
                tool["outputSchema"] = BuildInputSchema(outputParams);
            tools.Add(tool);
        }
        return tools;
    }

    private static JsonObject BuildInputSchema(JsonArray? paramsArray)
    {
        var properties = new JsonObject();
        var required = new JsonArray();

        if (paramsArray is not null)
        {
            foreach (var paramNode in paramsArray)
            {
                if (paramNode is not JsonObject param)
                    continue;
                var name = param["name"]?.GetValue<string>() ?? "";
                if (name.Length == 0)
                    continue;
                properties[name] = BuildValueSchema(param);
                if (param["required"]?.GetValue<bool>() ?? false)
                    required.Add(name);
            }
        }

        var inputSchema = new JsonObject
        {
            ["type"] = "object",
            ["properties"] = properties,
        };
        if (required.Count > 0)
            inputSchema["required"] = required;
        return inputSchema;
    }

    /// <summary>
    /// Converts one AutomationParamDesc into a JSON Schema node. Arrays use
    /// <c>_type</c> as the item type; object fields preserve nested required
    /// properties, enums and numeric ranges.
    /// </summary>
    private static JsonObject BuildValueSchema(JsonObject param)
    {
        var isArray = param["is_array"]?.GetValue<bool>() ?? false;
        if (isArray)
        {
            var arraySchema = new JsonObject
            {
                ["description"] = param["description"]?.GetValue<string>() ?? "",
                ["type"] = "array",
                ["items"] = BuildTypeSchema(param),
            };
            if (param["min_items"] is JsonNode minItems) arraySchema["minItems"] = minItems.DeepClone();
            if (param["max_items"] is JsonNode maxItems) arraySchema["maxItems"] = maxItems.DeepClone();
            return arraySchema;
        }
        var schema = BuildTypeSchema(param);
        schema["description"] = param["description"]?.GetValue<string>() ?? "";
        return schema;
    }

    private static JsonObject BuildTypeSchema(JsonObject param)
    {
        var automationType = param["type"]?.GetValue<string>() ?? "string";
        var jsonType = automationType switch
        {
            "integer" => "integer",
            "float" => "number",
            "bool" => "boolean",
            "vector" or "quaternion" or "color" or "array" => "array",
            "object" => "object",
            _ => "string", // string / guid / enum / null
        };
        // kAny is validated by the native reader; an unconstrained JSON schema must not advertise it as a string.
        var schema = automationType == "any" ? new JsonObject() : new JsonObject { ["type"] = jsonType };

        if (param["enum_values"]?.AsArray() is { Count: > 0 } enumValues)
        {
            var values = new JsonArray();
            foreach (var value in enumValues)
                values.Add(value?.GetValue<string>());
            schema["enum"] = values;
        }
        if (param["minimum"] is JsonNode minimum)
            schema["minimum"] = minimum.DeepClone();
        if (param["maximum"] is JsonNode maximum)
            schema["maximum"] = maximum.DeepClone();

        if (jsonType == "object" && param["fields"]?.AsArray() is { Count: > 0 } fields)
        {
            var properties = new JsonObject();
            var required = new JsonArray();
            foreach (var fieldNode in fields)
            {
                if (fieldNode is not JsonObject field)
                    continue;
                var name = field["name"]?.GetValue<string>() ?? "";
                if (name.Length == 0)
                    continue;
                properties[name] = BuildValueSchema(field);
                if (field["required"]?.GetValue<bool>() ?? false)
                    required.Add(name);
            }
            schema["properties"] = properties;
            if (param["strict"]?.GetValue<bool>() ?? false) schema["additionalProperties"] = false;
            if (required.Count > 0)
                schema["required"] = required;
        }
        return schema;
    }
}
