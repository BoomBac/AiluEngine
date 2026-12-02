#include "UI/TextRenderer.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::UI;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    size_t Utf8CodepointSize(const String &text, size_t offset)
    {
        const auto first = static_cast<u8>(text[offset]);
        if (first < 0x80u) return 1u;
        if ((first & 0xe0u) == 0xc0u) return 2u;
        if ((first & 0xf0u) == 0xe0u) return 3u;
        if ((first & 0xf8u) == 0xf0u) return 4u;
        return 1u;
    }

    size_t CodepointCount(const String &text)
    {
        size_t count = 0u;
        for (size_t offset = 0u; offset < text.size(); offset += Utf8CodepointSize(text, offset)) ++count;
        return count;
    }

    String RestoreSource(const TextWrapResult &wrapped)
    {
        String restored;
        for (size_t display_offset = 0u; display_offset < wrapped._text.size(); ++display_offset)
        {
            const bool inserted_soft_newline = wrapped._text[display_offset] == '\n' &&
                                               wrapped._source_offsets[display_offset] == wrapped._source_offsets[display_offset + 1u];
            if (!inserted_soft_newline) restored.push_back(wrapped._text[display_offset]);
        }
        return restored;
    }

    void CheckMapping(const String &source, const TextWrapResult &wrapped)
    {
        Require(wrapped._source_offsets.size() == wrapped._text.size() + 1u, "Caret map length must match display bytes plus one");
        Require(!wrapped._source_offsets.empty() && wrapped._source_offsets.front() == 0u, "Caret map must start at source offset zero");
        for (size_t i = 1u; i < wrapped._source_offsets.size(); ++i)
            Require(wrapped._source_offsets[i] >= wrapped._source_offsets[i - 1u], "Caret map must be monotonic");
        Require(wrapped._source_offsets.back() == source.size(), "Final caret must map to the original source end");
        Require(!wrapped._truncated, "Unlimited wrapping must not report truncation");
        Require(RestoreSource(wrapped) == source, "Removing mapped soft newlines must restore the source byte-for-byte");
    }

    void CheckPrefixMapping(const String &source, const TextWrapResult &wrapped)
    {
        Require(wrapped._source_offsets.size() == wrapped._text.size() + 1u, "Truncated caret map length mismatch");
        Require(!wrapped._source_offsets.empty() && wrapped._source_offsets.front() == 0u, "Truncated caret map must start at zero");
        for (size_t i = 1u; i < wrapped._source_offsets.size(); ++i)
            Require(wrapped._source_offsets[i] >= wrapped._source_offsets[i - 1u], "Truncated caret map must be monotonic");
        const u32 consumed = wrapped._source_offsets.back();
        Require(consumed <= source.size(), "Truncated caret map cannot pass the source end");
        Require(RestoreSource(wrapped) == source.substr(0u, consumed), "Truncated output must restore exactly its consumed source prefix");
    }

    void CheckLineWidths(const TextWrapResult &wrapped, f32 width, const std::function<f32(const String &)> &measure)
    {
        size_t start = 0u;
        while (start <= wrapped._text.size())
        {
            const size_t end = wrapped._text.find('\n', start);
            const String line = wrapped._text.substr(start, end == String::npos ? String::npos : end - start);
            if (!line.empty() && measure(line) > width)
                Require(CodepointCount(line) == 1u, "Only one overwide codepoint may exceed the requested line width");
            if (end == String::npos) break;
            start = end + 1u;
        }
    }

    void CheckText(const String &source, f32 width)
    {
        const std::function<f32(const String &)> measure = [](const String &line)
        { return static_cast<f32>(CodepointCount(line)); };
        const auto wrapped = TextRenderer::WrapTextToWidthResult(source, width, measure);
        CheckMapping(source, wrapped);
        CheckLineWidths(wrapped, width, measure);
    }

    void CheckIdentity(const String &source, f32 width, const std::function<f32(const String &)> &measure)
    {
        const auto wrapped = TextRenderer::WrapTextToWidthResult(source, width, measure);
        Require(wrapped._text == source, "Identity wrap must preserve display text");
        Require(wrapped._source_offsets.size() == source.size() + 1u, "Identity map length mismatch");
        for (size_t i = 0u; i < wrapped._source_offsets.size(); ++i)
            Require(wrapped._source_offsets[i] == i, "Identity map must map each byte to itself");
    }

    void Run()
    {
        const std::function<f32(const String &)> measure = [](const String &line)
        { return static_cast<f32>(CodepointCount(line)); };
        CheckIdentity("ASCII\n中文🙂", 0.0f, measure);
        CheckIdentity("ASCII\n中文🙂", std::numeric_limits<f32>::quiet_NaN(), measure);
        CheckIdentity("ASCII\n中文🙂", 4.0f, {});

        const auto oversized = TextRenderer::WrapTextToWidthResult("界", 0.5f, measure);
        Require(oversized._text == "界", "A single overwide codepoint must be emitted without an extra trailing line");
        CheckMapping("界", oversized);

        CheckText("alpha beta gamma", 6.0f);
        CheckText("supercalifragilistic", 4.0f);
        CheckText("界面内存归因", 3.0f);
        CheckText("A🧠B🧵C", 2.0f);
        CheckText("ABCD\n\nEF\n", 2.0f);
        CheckText("A\n\n尾行\n", 8.0f);

        const auto explicit_lines = TextRenderer::WrapTextToWidthResult("ABCD\n\nEF\n", 2.0f, measure);
        Require(explicit_lines._text.find("\n\n") != String::npos, "Consecutive explicit newlines must remain represented");
        Require(!explicit_lines._text.empty() && explicit_lines._text.back() == '\n', "A source trailing newline must remain trailing");
        Require(!TextRenderer::WrapTextToWidthResult("longtoken", 1.0f, measure)._text.ends_with('\n'),
                "Wrapping must not add an empty trailing line after a final token");

        const auto exact_fit = TextRenderer::WrapTextToWidthResult("abc", 3.0f, measure, 1u);
        Require(exact_fit._text == "abc" && !exact_fit._truncated, "A fully consumed last line must not be marked truncated");
        CheckMapping("abc", exact_fit);

        const auto bounded_soft = TextRenderer::WrapTextToWidthResult("abcdef", 3.0f, measure, 1u);
        Require(bounded_soft._truncated && bounded_soft._text == "abc", "Bounded wrap must stop before an unneeded soft newline");
        CheckPrefixMapping("abcdef", bounded_soft);

        const String hard_source = "first\nsecond\nthird";
        const auto bounded_hard = TextRenderer::WrapTextToWidthResult(hard_source, 20.0f, measure, 2u);
        Require(bounded_hard._truncated && bounded_hard._text == "first\nsecond", "Bounded wrap must stop before an unneeded hard newline");
        CheckPrefixMapping(hard_source, bounded_hard);

        size_t max_measured_bytes = 0u;
        const std::function<f32(const String &)> counting_measure = [&max_measured_bytes](const String &line)
        {
            max_measured_bytes = std::max(max_measured_bytes, line.size());
            return static_cast<f32>(CodepointCount(line));
        };
        const String long_token(10000u, 'x');
        const auto bounded_long = TextRenderer::WrapTextToWidthResult(long_token, 3.0f, counting_measure, 1u);
        Require(bounded_long._truncated && bounded_long._text == "xxx", "Long token must stop after its last visible line");
        CheckPrefixMapping(long_token, bounded_long);
        Require(max_measured_bytes < 100u, "Bounded wrapping must measure prefixes, not the full long remaining token");
    }
}

int main()
{
    try
    {
        Run();
        std::cout << "Text wrapping smoke passed\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "Text wrapping smoke failed: " << error.what() << '\n';
        return 1;
    }
}
