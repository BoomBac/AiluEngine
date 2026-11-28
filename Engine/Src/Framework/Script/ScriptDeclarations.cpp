#include "Framework/Script/ScriptDeclarations.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace Ailu
{
    namespace
    {
        enum class EToken { kIdentifier, kNumber, kString, kSymbol, kComment, kProperty };
        struct Token
        {
            EToken _kind;
            String _text;
            size_t _begin = 0u;
            size_t _end = 0u;
            u32 _line = 1u;
            u32 _end_line = 1u;
        };

        bool IsSpace(char value) { return std::isspace(static_cast<unsigned char>(value)) != 0; }
        bool IsIdentifierStart(char value) { return std::isalpha(static_cast<unsigned char>(value)) != 0 || value == '_'; }
        bool IsIdentifier(char value) { return IsIdentifierStart(value) || std::isdigit(static_cast<unsigned char>(value)) != 0; }
        bool IsDigit(char value) { return std::isdigit(static_cast<unsigned char>(value)) != 0; }
        int Hex(char value)
        {
            if (value >= '0' && value <= '9') return value - '0';
            if (value >= 'a' && value <= 'f') return value - 'a' + 10;
            if (value >= 'A' && value <= 'F') return value - 'A' + 10;
            return -1;
        }
        String Trim(StringView text)
        {
            while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1u);
            while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1u);
            return String(text);
        }
        void Diagnose(ScriptDeclarationAnalysis &analysis, const char *code, const String &message, u32 line, bool dynamic = true)
        {
            analysis._diagnostics.push_back({code, message, line});
            analysis._has_dynamic_resources |= dynamic;
        }
        bool LongBracket(StringView source, size_t begin, size_t &width)
        {
            if (begin >= source.size() || source[begin] != '[') return false;
            size_t cursor = begin + 1u;
            while (cursor < source.size() && source[cursor] == '=') ++cursor;
            if (cursor >= source.size() || source[cursor] != '[') return false;
            width = cursor - begin + 1u;
            return true;
        }
        void AppendCodePoint(String &text, u32 value)
        {
            if (value < 0x80u) text += static_cast<char>(value);
            else if (value < 0x800u)
            {
                text += static_cast<char>(0xc0u | (value >> 6u));
                text += static_cast<char>(0x80u | (value & 0x3fu));
            }
            else if (value < 0x10000u)
            {
                text += static_cast<char>(0xe0u | (value >> 12u));
                text += static_cast<char>(0x80u | ((value >> 6u) & 0x3fu));
                text += static_cast<char>(0x80u | (value & 0x3fu));
            }
            else
            {
                text += static_cast<char>(0xf0u | (value >> 18u));
                text += static_cast<char>(0x80u | ((value >> 12u) & 0x3fu));
                text += static_cast<char>(0x80u | ((value >> 6u) & 0x3fu));
                text += static_cast<char>(0x80u | (value & 0x3fu));
            }
        }

        Vector<Token> Lex(StringView source, ScriptDeclarationAnalysis &analysis)
        {
            Vector<Token> tokens;
            size_t cursor = source.starts_with("\xef\xbb\xbf") ? 3u : 0u;
            u32 line = 1u;
            if (cursor < source.size() && source[cursor] == '#')
                while (cursor < source.size() && source[cursor] != '\n') ++cursor;
            while (cursor < source.size())
            {
                if (IsSpace(source[cursor])) { if (source[cursor++] == '\n') ++line; continue; }
                const size_t begin = cursor;
                const u32 begin_line = line;
                const bool comment = source.substr(cursor, 2u) == "--";
                if (comment) cursor += 2u;
                size_t bracket_width = 0u;
                if (LongBracket(source, cursor, bracket_width))
                {
                    const size_t content = cursor + bracket_width;
                    const String closing = "]" + String(bracket_width - 2u, '=') + "]";
                    const size_t end = source.find(closing, content);
                    const size_t content_end = end == StringView::npos ? source.size() : end;
                    cursor = end == StringView::npos ? source.size() : end + bracket_width;
                    for (size_t index = begin; index < cursor; ++index) if (source[index] == '\n') ++line;
                    if (end == StringView::npos) Diagnose(analysis, "SCRIPT_DECLARATION_LEX_INVALID", "Unterminated Lua long string/comment", begin_line);
                    if (!comment)
                    {
                        size_t value_begin = content;
                        if (value_begin < content_end && source[value_begin] == '\r') ++value_begin;
                        if (value_begin < content_end && source[value_begin] == '\n') ++value_begin;
                        tokens.push_back({EToken::kString, String(source.substr(value_begin, content_end - value_begin)), begin, cursor, begin_line, line});
                    }
                    continue;
                }
                if (comment)
                {
                    const size_t content = cursor;
                    while (cursor < source.size() && source[cursor] != '\n' && source[cursor] != '\r') ++cursor;
                    String text = Trim(source.substr(content, cursor - content));
                    const bool property = text == "@property" || text.starts_with("@property ") || text.starts_with("@property\t");
                    tokens.push_back({property ? EToken::kProperty : EToken::kComment, std::move(text), begin, cursor, begin_line, line});
                    continue;
                }
                if (source[cursor] == '\'' || source[cursor] == '"')
                {
                    const char quote = source[cursor++];
                    String value;
                    bool valid = true;
                    bool closed = false;
                    while (cursor < source.size())
                    {
                        char next = source[cursor++];
                        if (next == quote) { closed = true; break; }
                        if (next == '\n' || next == '\r') { valid = false; if (next == '\n') ++line; break; }
                        if (next != '\\') { value += next; continue; }
                        if (cursor == source.size()) { valid = false; break; }
                        next = source[cursor++];
                        switch (next)
                        {
                        case 'a': value += '\a'; break;
                        case 'b': value += '\b'; break;
                        case 'f': value += '\f'; break;
                        case 'n': value += '\n'; break;
                        case 'r': value += '\r'; break;
                        case 't': value += '\t'; break;
                        case 'v': value += '\v'; break;
                        case '\\': case '\'': case '"': value += next; break;
                        case '\r': if (cursor < source.size() && source[cursor] == '\n') ++cursor; ++line; value += '\n'; break;
                        case '\n': ++line; value += '\n'; break;
                        case 'z':
                            while (cursor < source.size() && IsSpace(source[cursor])) { if (source[cursor++] == '\n') ++line; }
                            break;
                        case 'x':
                            if (cursor + 1u < source.size() && Hex(source[cursor]) >= 0 && Hex(source[cursor + 1u]) >= 0)
                            {
                                value += static_cast<char>(Hex(source[cursor]) * 16 + Hex(source[cursor + 1u]));
                                cursor += 2u;
                            }
                            else valid = false;
                            break;
                        case 'u':
                        {
                            if (cursor == source.size() || source[cursor++] != '{') { valid = false; break; }
                            u32 point = 0u;
                            size_t digits = 0u;
                            while (cursor < source.size() && Hex(source[cursor]) >= 0)
                            {
                                if (++digits > 6u) valid = false;
                                point = point * 16u + static_cast<u32>(Hex(source[cursor++]));
                            }
                            if (cursor == source.size() || source[cursor++] != '}' || digits == 0u || point > 0x10ffffu ||
                                (point >= 0xd800u && point <= 0xdfffu)) valid = false;
                            else AppendCodePoint(value, point);
                            break;
                        }
                        default:
                            if (IsDigit(next))
                            {
                                u32 decimal = static_cast<u32>(next - '0');
                                for (u32 count = 1u; count < 3u && cursor < source.size() && IsDigit(source[cursor]); ++count)
                                    decimal = decimal * 10u + static_cast<u32>(source[cursor++] - '0');
                                if (decimal > 255u) valid = false;
                                else value += static_cast<char>(decimal);
                            }
                            else valid = false;
                            break;
                        }
                    }
                    if (!valid || !closed) Diagnose(analysis, "SCRIPT_DECLARATION_LEX_INVALID", "Invalid or unterminated Lua quoted string", begin_line);
                    tokens.push_back({EToken::kString, std::move(value), begin, cursor, begin_line, line});
                    continue;
                }
                if (IsIdentifierStart(source[cursor]))
                {
                    while (cursor < source.size() && IsIdentifier(source[cursor])) ++cursor;
                    tokens.push_back({EToken::kIdentifier, String(source.substr(begin, cursor - begin)), begin, cursor, begin_line, line});
                    continue;
                }
                if (IsDigit(source[cursor]) || (source[cursor] == '.' && cursor + 1u < source.size() && IsDigit(source[cursor + 1u])))
                {
                    const bool hex = source.substr(cursor, 2u) == "0x" || source.substr(cursor, 2u) == "0X";
                    if (hex) cursor += 2u;
                    while (cursor < source.size() && (hex ? Hex(source[cursor]) >= 0 : IsDigit(source[cursor]))) ++cursor;
                    if (cursor < source.size() && source[cursor] == '.' && source.substr(cursor, 2u) != "..")
                    {
                        ++cursor;
                        while (cursor < source.size() && (hex ? Hex(source[cursor]) >= 0 : IsDigit(source[cursor]))) ++cursor;
                    }
                    if (cursor < source.size() && (hex ? source[cursor] == 'p' || source[cursor] == 'P' : source[cursor] == 'e' || source[cursor] == 'E'))
                    {
                        ++cursor;
                        if (cursor < source.size() && (source[cursor] == '+' || source[cursor] == '-')) ++cursor;
                        while (cursor < source.size() && IsDigit(source[cursor])) ++cursor;
                    }
                    tokens.push_back({EToken::kNumber, String(source.substr(begin, cursor - begin)), begin, cursor, begin_line, line});
                    continue;
                }
                ++cursor;
                const auto pair = source.substr(begin, 2u);
                if (pair == ".." || pair == "==" || pair == "~=" || pair == "<=" || pair == ">=" || pair == "::") ++cursor;
                tokens.push_back({EToken::kSymbol, String(source.substr(begin, cursor - begin)), begin, cursor, begin_line, line});
            }
            return tokens;
        }

        const char *AssetType(StringView constructor)
        {
            if (constructor == "Widget") return "WidgetAsset";
            if (constructor == "InputAction") return "InputActionAsset";
            if (constructor == "Script") return "ScriptAsset";
            if (constructor == "Prefab") return "PrefabAssetDocument";
            for (const char *name : {"Sprite", "Texture2D", "Material", "Mesh", "SkeletonMesh", "AnimationClip", "AudioClip"})
                if (constructor == name) return name;
            return nullptr;
        }
        const char *FactoryType(StringView factory)
        {
            if (factory == "sprite") return "Sprite";
            if (factory == "texture2d") return "Texture2D";
            if (factory == "material") return "Material";
            if (factory == "mesh") return "Mesh";
            if (factory == "skeleton_mesh") return "SkeletonMesh";
            if (factory == "animation_clip") return "AnimationClip";
            if (factory == "audio_clip") return "AudioClip";
            if (factory == "script") return "ScriptAsset";
            if (factory == "prefab") return "PrefabAssetDocument";
            if (factory == "widget") return "WidgetAsset";
            if (factory == "input_action") return "InputActionAsset";
            return nullptr;
        }
        bool IsReference(StringView value)
        {
            if (value.find('\0') != StringView::npos) return false;
            if (value.starts_with("project://") || value.starts_with("engine://") || value.starts_with("editor://"))
                return value.size() > value.find("://") + 3u;
            if (value.size() < 36u) return false;
            if (value.size() > 36u && (!value.substr(36u).starts_with(":EmbeddedMaterial:") || value.size() == 54u)) return false;
            bool nonzero = false;
            for (size_t index = 0u; index < 36u; ++index)
            {
                if (index == 8u || index == 13u || index == 18u || index == 23u) { if (value[index] != '-') return false; }
                else { if (Hex(value[index]) < 0) return false; nonzero |= value[index] != '0'; }
            }
            return nonzero;
        }
        bool IsComment(const Token &token) { return token._kind == EToken::kComment || token._kind == EToken::kProperty; }
        bool Symbol(const Token &token, StringView text) { return token._kind == EToken::kSymbol && token._text == text; }
        bool Continuation(const Token &token)
        {
            if (token._kind == EToken::kIdentifier) return token._text == "and" || token._text == "or";
            if (token._kind != EToken::kSymbol) return false;
            for (const char *text : {"+", "-", "*", "/", "^", "%", "..", "<", ">", "==", "~=", "<=", ">=", "&", "|", "~", ".", ":", "(", "["})
                if (token._text == text) return true;
            return false;
        }
        size_t NextCode(const Vector<Token> &tokens, size_t cursor)
        {
            while (cursor < tokens.size() && IsComment(tokens[cursor])) ++cursor;
            return cursor;
        }
        bool IsMemberName(const Vector<Token> &tokens, size_t cursor)
        {
            while (cursor > 0u && IsComment(tokens[cursor - 1u])) --cursor;
            return cursor > 0u && (Symbol(tokens[cursor - 1u], ".") || Symbol(tokens[cursor - 1u], ":"));
        }
        const char *ConstructorAt(const Vector<Token> &tokens, size_t cursor, size_t &open)
        {
            if (cursor >= tokens.size() || tokens[cursor]._kind != EToken::kIdentifier || IsMemberName(tokens, cursor)) return nullptr;
            const char *type = AssetType(tokens[cursor]._text);
            open = NextCode(tokens, cursor + 1u);
            if (tokens[cursor]._text == "ScriptAssetValue" && open < tokens.size() && Symbol(tokens[open], "."))
            {
                const size_t factory = NextCode(tokens, open + 1u);
                if (factory == tokens.size() || tokens[factory]._kind != EToken::kIdentifier) return nullptr;
                type = FactoryType(tokens[factory]._text);
                open = NextCode(tokens, factory + 1u);
            }
            return type != nullptr && open < tokens.size() && Symbol(tokens[open], "(") ? type : nullptr;
        }
        size_t ExpressionEnd(const Vector<Token> &tokens, size_t begin)
        {
            i32 depth = 0;
            u32 previous_line = tokens[begin]._line;
            size_t previous = begin;
            for (size_t cursor = begin; cursor < tokens.size(); ++cursor)
            {
                const auto &token = tokens[cursor];
                if (IsComment(token))
                {
                    if (depth == 0 && token._line > previous_line && !Continuation(tokens[previous]))
                    {
                        const size_t next = NextCode(tokens, cursor + 1u);
                        if (next == tokens.size() || !Continuation(tokens[next])) return cursor;
                    }
                    continue;
                }
                if (depth == 0 && (Symbol(token, ";") || (token._kind == EToken::kIdentifier && (token._text == "end" || token._text == "local")) ||
                                   (token._line > previous_line && !Continuation(token) && !Continuation(tokens[previous]))))
                    return cursor;
                if (Symbol(token, "(") || Symbol(token, "[") || Symbol(token, "{")) ++depth;
                if (Symbol(token, ")") || Symbol(token, "]") || Symbol(token, "}")) { if (depth == 0) return cursor; --depth; }
                previous_line = token._end_line;
                previous = cursor;
            }
            return tokens.size();
        }
        Vector<size_t> CodeRange(const Vector<Token> &tokens, size_t begin, size_t end)
        {
            Vector<size_t> result;
            for (size_t cursor = begin; cursor < end; ++cursor) if (!IsComment(tokens[cursor])) result.push_back(cursor);
            return result;
        }
        bool NumericLiteral(const Vector<Token> &tokens, const Vector<size_t> &expression, size_t begin, size_t end)
        {
            if (begin < end && (tokens[expression[begin]]._text == "-" || tokens[expression[begin]]._text == "+")) ++begin;
            return begin + 1u == end && tokens[expression[begin]]._kind == EToken::kNumber;
        }
        String ScalarType(const Vector<Token> &tokens, const Vector<size_t> &expression)
        {
            if (expression.empty()) return {};
            const auto &first = tokens[expression.front()];
            if (expression.size() == 1u)
            {
                if (first._kind == EToken::kString) return "string";
                if (first._text == "true" || first._text == "false") return "bool";
                if (first._text == "nil") return "nil";
            }
            if (NumericLiteral(tokens, expression, 0u, expression.size()))
            {
                const String &number = tokens[expression.back()]._text;
                const bool hex = number.starts_with("0x") || number.starts_with("0X");
                return number.find_first_of(hex ? ".pP" : ".eE") == String::npos ? "int" : "float";
            }
            if (expression.size() < 3u || tokens[expression[1u]]._text != "(" || tokens[expression.back()]._text != ")") return {};
            String type;
            u32 expected = 0u;
            if (first._text == "Vector2" || first._text == "Vec2") { type = "vec2"; expected = 2u; }
            if (first._text == "Vector3" || first._text == "Vec3") { type = "vec3"; expected = 3u; }
            if (first._text == "Vector4" || first._text == "Vec4") { type = "vec4"; expected = 4u; }
            if (first._text == "Color") { type = "color"; expected = 4u; }
            if (type.empty()) return {};
            if (expression.size() == 3u) return type;
            size_t begin = 2u;
            u32 components = 0u;
            for (size_t cursor = begin; cursor < expression.size(); ++cursor)
                if (tokens[expression[cursor]]._text == "," || cursor + 1u == expression.size())
                {
                    if (!NumericLiteral(tokens, expression, begin, cursor)) return {};
                    ++components;
                    begin = cursor + 1u;
                }
            return components == expected ? type : String{};
        }

        struct Binding { String _type; String _reference; bool _conflict = false; };
    }

    ScriptDeclarationAnalysis AnalyzeScriptDeclarations(StringView source)
    {
        ScriptDeclarationAnalysis analysis;
        const auto tokens = Lex(source, analysis);
        Vector<bool> handled_constructor(tokens.size(), false);
        std::unordered_map<String, Binding> bindings;
        bool property_marker = false;
        for (size_t cursor = 0u; cursor < tokens.size();)
        {
            if (tokens[cursor]._kind == EToken::kProperty) { property_marker = true; ++cursor; continue; }
            if (IsComment(tokens[cursor])) { ++cursor; continue; }
            const bool property = property_marker;
            property_marker = false;
            const size_t declaration = cursor;
            const bool local = tokens[cursor]._text == "local";
            size_t name_index = NextCode(tokens, cursor + (local ? 1u : 0u));
            if (name_index >= tokens.size() || tokens[name_index]._kind != EToken::kIdentifier) { ++cursor; continue; }
            String key = tokens[name_index]._text;
            String name = key;
            size_t equals = NextCode(tokens, name_index + 1u);
            u32 member_depth = 0u;
            while (equals + 1u < tokens.size() && tokens[equals]._text == ".")
            {
                const size_t part = NextCode(tokens, equals + 1u);
                if (part == tokens.size() || tokens[part]._kind != EToken::kIdentifier) break;
                name = tokens[part]._text;
                key += "." + name;
                ++member_depth;
                equals = NextCode(tokens, part + 1u);
            }
            if (equals >= tokens.size() || tokens[equals]._text != "=")
            { ++cursor; continue; }
            const size_t rhs = NextCode(tokens, equals + 1u);
            if (rhs == tokens.size()) { Diagnose(analysis, "SCRIPT_DECLARATION_INVALID", "Assignment has no value", tokens[declaration]._line); break; }
            const size_t end = ExpressionEnd(tokens, rhs);
            const auto expression = CodeRange(tokens, rhs, end);
            if (expression.empty()) { ++cursor; continue; }
            ScriptPropertyDeclaration result;
            result._name = name;
            result._line = tokens[name_index]._line;
            for (size_t index = rhs; index < end; ++index)
                if (tokens[index]._kind == EToken::kComment && tokens[index]._line == tokens[expression.back()]._end_line)
                    result._type_hint = tokens[index]._text;
            const bool exposed_property = property && member_depth == 1u && !local;
            if (property && !exposed_property)
                Diagnose(analysis, "SCRIPT_PROPERTY_DECLARATION_UNSUPPORTED", "Inspector properties require a module.field assignment: " + key,
                         result._line, false);
            size_t open = 0u;
            const char *asset_type = ConstructorAt(tokens, rhs, open);
            if (asset_type != nullptr)
            {
                result._is_asset = true;
                result._asset_type = asset_type;
                handled_constructor[rhs] = true;
                const size_t argument = static_cast<size_t>(std::find(expression.begin(), expression.end(), open) - expression.begin()) + 1u;
                const bool empty = expression.size() == argument + 1u && Symbol(tokens[expression.back()], ")");
                const bool literal = expression.size() == argument + 2u && tokens[expression[argument]]._kind == EToken::kString &&
                                     Symbol(tokens[expression.back()], ")");
                if (literal && IsReference(tokens[expression[argument]]._text)) result._reference = tokens[expression[argument]]._text;
                else if (!empty)
                    Diagnose(analysis, "SCRIPT_RESOURCE_NONLITERAL", "Asset constructor requires one literal URI/GUID or no argument", result._line);
                auto [binding, inserted] = bindings.emplace(key, Binding{asset_type, result._reference});
                if (!inserted && (binding->second._type != asset_type || binding->second._reference != result._reference))
                {
                    binding->second._conflict = true;
                    Diagnose(analysis, "SCRIPT_RESOURCE_DECLARATION_CONFLICT", "Conflicting resource assignments for " + key, result._line);
                }
                if (!result._reference.empty()) analysis._resources.push_back({name, asset_type, result._reference, result._line});
                if (result._type_hint.empty()) result._type_hint = "asset";
            }
            else
            {
                if (bindings.contains(key))
                {
                    bindings[key]._conflict = true;
                    Diagnose(analysis, "SCRIPT_RESOURCE_DECLARATION_CONFLICT", "Typed resource variable reassigned to an unsupported expression: " + key,
                             result._line);
                }
                if (exposed_property)
                {
                    const String inferred = ScalarType(tokens, expression);
                    if (!inferred.empty())
                    {
                        if (inferred == "string")
                        {
                            result._default_value = String(source.substr(tokens[rhs]._begin, tokens[expression.back()]._end - tokens[rhs]._begin));
                            result._string_default = tokens[expression.front()]._text;
                            result._has_string_default = true;
                        }
                        else
                            for (const size_t token_index : expression) result._default_value += tokens[token_index]._text;
                        if (result._type_hint.empty() && inferred != "nil") result._type_hint = inferred;
                    }
                    else Diagnose(analysis, "SCRIPT_PROPERTY_DEFAULT_UNSUPPORTED", "Property default is not a supported static literal: " + name,
                                  result._line, false);
                }
            }
            if (exposed_property) analysis._properties.push_back(std::move(result));
            cursor = end > declaration ? end : declaration + 1u;
        }

        // This is deliberately conservative rather than a Lua scope/data-flow analysis. A potentially shadowed
        // constructor, typed variable or loader receiver cannot certify a closed resource set.
        std::unordered_set<String> resource_names;
        for (const auto &[key, binding] : bindings)
        {
            resource_names.emplace(key);
            const size_t dot = key.rfind('.');
            if (dot != String::npos) resource_names.emplace(key.substr(dot + 1u));
        }
        for (size_t index = 0u; index < tokens.size(); ++index)
        {
            if (tokens[index]._kind != EToken::kIdentifier) continue;
            const String &name = tokens[index]._text;
            const size_t next = NextCode(tokens, index + 1u);
            if (next == tokens.size()) continue;
            size_t open = 0u;
            if (ConstructorAt(tokens, index, open) != nullptr) resource_names.emplace(name);
            if ((name == "ui" || name == "input") && (Symbol(tokens[next], ".") || Symbol(tokens[next], ":")))
            {
                const size_t method = NextCode(tokens, next + 1u);
                if (method < tokens.size() && (tokens[method]._text == "create_widget" || tokens[method]._text == "load_action_asset"))
                    resource_names.emplace(name);
            }
        }
        const auto used_resource_name = [&](const String &name) { return resource_names.contains(name); };
        for (size_t cursor = 0u; cursor < tokens.size(); ++cursor)
        {
            if (tokens[cursor]._kind != EToken::kIdentifier) continue;
            const String &name = tokens[cursor]._text;
            const size_t next = NextCode(tokens, cursor + 1u);
            if ((AssetType(name) != nullptr || name == "ScriptAssetValue") && !IsMemberName(tokens, cursor) && used_resource_name(name) &&
                next < tokens.size() && Symbol(tokens[next], "="))
                Diagnose(analysis, "SCRIPT_RESOURCE_SHADOWED", "Resource constructor is reassigned: " + name, tokens[cursor]._line);
            if (name == "ScriptAssetValue" && !IsMemberName(tokens, cursor) && used_resource_name(name) &&
                next < tokens.size() && Symbol(tokens[next], "."))
            {
                const size_t factory = NextCode(tokens, next + 1u);
                const size_t equals = factory < tokens.size() ? NextCode(tokens, factory + 1u) : tokens.size();
                if (factory < tokens.size() && FactoryType(tokens[factory]._text) != nullptr && equals < tokens.size() && Symbol(tokens[equals], "="))
                    Diagnose(analysis, "SCRIPT_RESOURCE_SHADOWED", "Qualified resource factory is reassigned: " + tokens[factory]._text, tokens[factory]._line);
            }
            if (name == "local" && next < tokens.size() && (AssetType(tokens[next]._text) != nullptr || tokens[next]._text == "ScriptAssetValue") &&
                used_resource_name(tokens[next]._text))
                Diagnose(analysis, "SCRIPT_RESOURCE_SHADOWED", "Local variable shadows a resource constructor: " + tokens[next]._text, tokens[next]._line);
            if (name != "function") continue;
            size_t open = next;
            while (open < tokens.size() && !Symbol(tokens[open], "("))
            {
                if (tokens[open]._kind != EToken::kIdentifier && !Symbol(tokens[open], ".") && !Symbol(tokens[open], ":")) break;
                if (AssetType(tokens[open]._text) != nullptr && !IsMemberName(tokens, open) && used_resource_name(tokens[open]._text))
                    Diagnose(analysis, "SCRIPT_RESOURCE_SHADOWED", "Function declaration shadows a resource constructor: " + tokens[open]._text,
                             tokens[open]._line);
                open = NextCode(tokens, open + 1u);
            }
            if (open == tokens.size() || !Symbol(tokens[open], "(")) continue;
            for (size_t parameter = NextCode(tokens, open + 1u); parameter < tokens.size() && !Symbol(tokens[parameter], ")");
                 parameter = NextCode(tokens, parameter + 1u))
            {
                if (tokens[parameter]._kind == EToken::kIdentifier && used_resource_name(tokens[parameter]._text))
                    Diagnose(analysis, "SCRIPT_RESOURCE_SHADOWED", "Function parameter may shadow a typed resource, constructor or loader receiver: " +
                             tokens[parameter]._text, tokens[parameter]._line);
            }
        }

        for (size_t cursor = 0u; cursor < tokens.size(); ++cursor)
        {
            if (tokens[cursor]._kind != EToken::kIdentifier) continue;
            const size_t next = NextCode(tokens, cursor + 1u);
            size_t constructor_open = 0u;
            if (ConstructorAt(tokens, cursor, constructor_open) != nullptr && !handled_constructor[cursor])
                Diagnose(analysis, "SCRIPT_RESOURCE_EXPRESSION_UNSUPPORTED", "Asset constructor must be a direct module/local variable declaration",
                         tokens[cursor]._line);
            if (tokens[cursor]._text != "ui" && tokens[cursor]._text != "input") continue;
            if (next == tokens.size() || (tokens[next]._text != "." && tokens[next]._text != ":")) continue;
            const size_t method = NextCode(tokens, next + 1u);
            if (method == tokens.size()) continue;
            const bool widget = tokens[cursor]._text == "ui" && tokens[method]._text == "create_widget";
            const bool input = tokens[cursor]._text == "input" && tokens[method]._text == "load_action_asset";
            if (!widget && !input) continue;
            const size_t open = NextCode(tokens, method + 1u);
            if (open == tokens.size() || tokens[open]._text != "(") continue;
            i32 depth = 1;
            size_t close = open + 1u;
            for (; close < tokens.size(); ++close)
            {
                if (Symbol(tokens[close], "(")) ++depth;
                if (Symbol(tokens[close], ")") && --depth == 0) break;
            }
            const auto argument = CodeRange(tokens, open + 1u, close);
            const String expected = widget ? "WidgetAsset" : "InputActionAsset";
            bool resolved = false;
            if (argument.size() == 1u && tokens[argument.front()]._kind == EToken::kString && IsReference(tokens[argument.front()]._text))
            {
                analysis._resources.push_back({tokens[method]._text, expected, tokens[argument.front()]._text, tokens[cursor]._line});
                resolved = true;
            }
            else if (!argument.empty() && argument.size() % 2u == 1u)
            {
                String key;
                bool simple = true;
                for (size_t index = 0u; index < argument.size(); ++index)
                {
                    const auto &token = tokens[argument[index]];
                    if (index % 2u == 0u ? token._kind != EToken::kIdentifier : token._text != ".") { simple = false; break; }
                    key += token._text;
                }
                if (simple)
                {
                    if (key.ends_with(".path")) key.resize(key.size() - 5u);
                    auto binding = bindings.find(key);
                    if (binding == bindings.end() && key.starts_with("self."))
                    {
                        const String suffix = key.substr(4u);
                        for (auto candidate = bindings.begin(); candidate != bindings.end(); ++candidate)
                            if (candidate->first.ends_with(suffix))
                            {
                                if (binding != bindings.end()) { simple = false; break; }
                                binding = candidate;
                            }
                    }
                    resolved = simple && binding != bindings.end() && !binding->second._conflict && binding->second._type == expected;
                }
            }
            if (!resolved || close == tokens.size())
                Diagnose(analysis, "SCRIPT_RESOURCE_LOAD_DYNAMIC", "Resource loader requires a literal URI/GUID or a matching declared typed variable",
                         tokens[cursor]._line);
        }
        return analysis;
    }
}
