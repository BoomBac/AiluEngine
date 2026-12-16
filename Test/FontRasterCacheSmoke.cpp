#include "Render/Font.h"
#include "Render/FontRasterCache.h"
#include <fstream>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace Ailu::Render;

namespace
{
    using Ailu::Math::Vector2f;
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    template<class Function> void RequireFailure(Function function)
    {
        bool failed = false;
        try { function(); } catch (const std::exception &) { failed = true; }
        Require(failed, "Expected failure was accepted");
    }
    void CheckAtlasAndLayout(const std::filesystem::path &root, const std::filesystem::path &output)
    {
        const auto path = root / "Editor/Res/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf";
        FontRasterLimits limits;
        limits._page_size = 64;
        limits._max_pages_per_size = 16;
        FontRasterCache cache(limits);
        auto face = cache.LoadFace(path);
        const auto size = face->GetSize(14, EFontHinting::kAutoLight);
        const auto first_index = size->GlyphIndex('A');
        const auto first = size->EnsureGlyph(first_index);
        for (uint32_t codepoint = 33; codepoint < 127; ++codepoint)
            size->EnsureGlyph(size->GlyphIndex(codepoint));
        Require(size->Pages().size() > 1, "Forced multipage atlas did not grow");
        const auto &stable = size->EnsureGlyph(first_index);
        Require(stable._page == first._page && stable._x == first._x && stable._y == first._y,
                "Appending pages changed old glyph UVs");
        const auto count = size->RasterizedGlyphCount();
        const auto revision = size->Pages()[first._page]._revision;
        for (int repeat = 0; repeat < 100; ++repeat) size->EnsureGlyph(first_index);
        Require(size->RasterizedGlyphCount() == count, "Cache hits repeated rasterization");
        Require(size->Pages()[first._page]._revision == revision, "Cache hits dirtied the atlas");
        bool has_coverage = false;
        for (const auto &page : size->Pages())
            for (size_t i = 0; i < page._rgba.size(); i += 4)
            {
                Require(page._rgba[i] == 255 && page._rgba[i + 1] == 255 && page._rgba[i + 2] == 255,
                        "Atlas RGB must stay white and linear");
                has_coverage |= page._rgba[i + 3] > 0;
            }
        Require(has_coverage, "No raster coverage was generated");
        const auto &page = size->Pages()[first._page];
        Require(page._rgba[(first._y * 64 + first._x - 1) * 4 + 3] == 0, "Missing glyph border padding");
        const auto layout = LayoutRasterText("AV 123", {}, 14, Vector2f::kOne, face, EFontHinting::kAutoLight);
        Require(layout._raster_size == size, "Layout used a different metrics/atlas instance");
        Require(std::abs(layout._caret_positions.back().x - layout._size.x) < 0.0001f,
                "Final caret and measured width disagree");
        Require(LayoutRasterText("", {}, 14, Vector2f::kOne, face, EFontHinting::kAutoLight)._glyphs.empty(),
                "Empty layout emitted geometry");
        const auto spaces = LayoutRasterText(" \t", {}, 14, Vector2f::kOne, face, EFontHinting::kAutoLight);
        Require(spaces._glyphs.empty() && spaces._size.x > 0, "Whitespace layout failed");
        const auto missing = LayoutRasterText("\xf4\x8f\xbf\xbf", {}, 14, Vector2f::kOne,
                                             face, EFontHinting::kAutoLight);
        const auto fallback = LayoutRasterText("?", {}, 14, Vector2f::kOne, face, EFontHinting::kAutoLight);
        Require(missing._size.x == fallback._size.x, "Missing codepoint fallback changed advance");
        for (float phase : {0.0f, 0.25f, 0.5f, 0.75f})
        {
            const auto phased = LayoutRasterText("AV", {phase, phase}, 14, Vector2f::kOne,
                                                face, EFontHinting::kAutoLight);
            for (const auto &glyph : phased._glyphs)
                Require(glyph._pos.x == std::round(glyph._pos.x) &&
                        glyph._pos.y == std::round(glyph._pos.y), "Phase-zero bitmap origin is not pixel aligned");
        }
        TextLayoutResult retained_layout;
        {
            FontRasterCache transient;
            retained_layout = LayoutRasterText("Persistent", {}, 10.5f, Vector2f::kOne,
                transient.LoadFace(path), EFontHinting::kAutoLight);
        }
        Require(!retained_layout._glyphs.empty() && !retained_layout._raster_size->Pages().empty(),
                "Replacing the family destroyed a retained layout's atlas");
        const auto lines = LayoutRasterText("A\nB", {}, 14, Vector2f::kOne, face, EFontHinting::kAutoLight);
        Require(lines._size.y == 2 * size->Metrics()._line_height, "Multiline metrics mismatch");
        Require(lines._caret_positions[2].x == 0, "Newline caret did not reset");
        const auto baseline_layout = LayoutRasterText("AV 123.45 path", {}, 10.5f, Vector2f::kOne,
                                                      face, EFontHinting::kAutoLight, 1.0f);
        for (float ratio : {1.25f, 1.5f})
        {
            const auto scaled_layout = LayoutRasterText("AV 123.45 path", {}, 10.5f, Vector2f::kOne,
                                                        face, EFontHinting::kAutoLight, ratio);
            const auto expected_em = static_cast<int32_t>(std::lround(10.5f * ratio * 64.0f));
            Require(scaled_layout._raster_size->EmPixels26Dot6() == expected_em,
                    "Host pixel ratio did not select a fractional physical em size");
            Require(std::abs(scaled_layout._size.x - baseline_layout._size.x) < 2.0f &&
                    std::abs(scaled_layout._size.y - baseline_layout._size.y) < 2.0f,
                    "Host ratio changed logical layout metrics");
            Require(std::abs(scaled_layout._caret_positions.back().x - scaled_layout._size.x) < 0.0001f,
                    "Scaled final caret and measured width disagree");
            for (size_t i = 1; i < scaled_layout._caret_positions.size(); ++i)
                Require(scaled_layout._caret_positions[i].x >= scaled_layout._caret_positions[i - 1].x,
                        "Scaled caret hit-test positions are not monotonic");
        }
        FontRasterLimits tiny;
        tiny._page_size = 32;
        tiny._max_pages_per_size = 1;
        tiny._max_atlas_bytes = 4096;
        FontRasterCache limited(tiny);
        auto limited_face = limited.LoadFace(path);
        auto limited_size = limited_face->GetSize(14, EFontHinting::kNative);
        limited_size->EnsureGlyph(limited_size->GlyphIndex('A'));
        bool exhausted = false;
        for (uint32_t c = 34; c < 127; ++c)
        {
            try { limited_size->EnsureGlyph(limited_size->GlyphIndex(c)); }
            catch (const std::runtime_error &) { exhausted = true; break; }
        }
        Require(exhausted && limited_size->Pages().size() == 1, "Atlas budget was not enforced");
        limited_size->EnsureGlyph(limited_size->GlyphIndex('A'));
        RequireFailure([&] {
            auto other = limited_face->GetSize(12, EFontHinting::kNative);
            other->EnsureGlyph(other->GlyphIndex('B'));
        });
        RequireFailure([&] {
            auto oversized = limited_face->GetSize(256, EFontHinting::kNative);
            oversized->EnsureGlyph(oversized->GlyphIndex('W'));
        });
        tiny._max_glyphs_per_size = 1;
        FontRasterCache one_glyph(tiny);
        auto bounded = one_glyph.LoadFace(path)->GetSize(10.5f, EFontHinting::kNative);
        bounded->EnsureGlyph(bounded->GlyphIndex('A'));
        RequireFailure([&] { bounded->EnsureGlyph(bounded->GlyphIndex('B')); });
        if (!output.empty())
        {
            FontRasterCache comparison;
            auto comparison_face = comparison.LoadFace(path);
            for (auto mode : {EFontHinting::kNative, EFontHinting::kAutoLight})
            {
                const auto sample = LayoutRasterText("SceneView 12345  asset_name.gltf", {}, 10.5f,
                                                     Vector2f::kOne, comparison_face, mode);
                const auto sample_size = sample._raster_size;
                std::vector<unsigned char> pixels(512 * 40, 255);
                const auto edge = sample_size->PageSize();
                for (const auto &glyph : sample._glyphs)
                {
                    const auto &rgba = sample_size->Pages()[glyph._page]._rgba;
                    const auto source_x = static_cast<uint32_t>(std::lround(glyph._uv.x * edge));
                    const auto source_y = static_cast<uint32_t>(std::lround(glyph._uv.y * edge));
                    for (int y = 0; y < static_cast<int>(glyph._size.y); ++y)
                        for (int x = 0; x < static_cast<int>(glyph._size.x); ++x)
                        {
                            const int dx = static_cast<int>(glyph._pos.x) + x + 4;
                            const int dy = static_cast<int>(glyph._pos.y) + y + 4;
                            if (dx < 0 || dx >= 512 || dy < 0 || dy >= 40) continue;
                            const auto alpha = rgba[((source_y + y) * edge + source_x + x) * 4 + 3];
                            pixels[dy * 512 + dx] = std::min(pixels[dy * 512 + dx],
                                                            static_cast<unsigned char>(255 - alpha));
                        }
                }
                std::ofstream image(output / (mode == EFontHinting::kNative ? "native.pgm" : "auto-light.pgm"),
                                    std::ios::binary);
                image << "P5\n512 40\n255\n";
                image.write(reinterpret_cast<const char *>(pixels.data()), pixels.size());
            }
        }
        std::cout << "PASS: atlas hits, fixed UV/multipage, padding, budgets, phase zero, layout/caret, fallback\n";
    }

}

int main(int argc, char **argv)
{
    try
    {
        Require(argc == 2 || argc == 3, "Usage: FontRasterCacheSmoke <source-root> [evidence-dir]");
        const std::filesystem::path root(argv[1]);
        CheckAtlasAndLayout(root, argc == 3 ? std::filesystem::path(argv[2]) : std::filesystem::path{});
        std::shared_ptr<FontRasterFace> retained_face;
        std::shared_ptr<FontRasterSize> retained_size;
        for (int cycle = 0; cycle < 20; ++cycle)
        {
            FontRasterCache cache;
            for (const auto &relative : {
                "Editor/Res/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf",
                "Editor/Res/Fonts/IBMPlexSansSemiBold/IBMPlexSans-SemiBold.ttf",
                "Editor/Res/Fonts/IBMPlexMono/IBMPlexMono-Regular.ttf"})
            {
                const auto path = root / relative;
                const auto face = cache.LoadFace(path);
                Require(cache.LoadFace(path) == face, "Face cache miss");
                for (const auto mode : {EFontHinting::kNative, EFontHinting::kAutoLight})
                {
                    const auto size = face->GetSize(10.5f, mode);
                    Require(size->EmPixels26Dot6() == 672, "10.5px was rounded to an integer");
                    Require(face->GetSize(10.5f, mode) == size, "Size cache miss");
                    Require(face->GetSize(11.0f, mode) != size, "Different sizes share mutable state");
                    const auto metrics = size->Metrics();
                    Require(metrics._ascent > 0 && metrics._descent < 0 && metrics._line_height > 0,
                            "Invalid line metrics");
                    Require(metrics._space_advance > 0, "Space must advance the pen");
                    const auto glyph_index = size->GlyphIndex('A');
                    Require(glyph_index != 0 && size->Advance(glyph_index) > 0, "Invalid glyph metrics");
                    Require(size->GlyphIndex(0x10ffff) == 0, "Missing glyph must report .notdef");
                    Require(std::isfinite(size->Kerning(glyph_index, size->GlyphIndex('V'))),
                            "Invalid pair adjustment");
                    bool rejected_thread = false;
                    std::thread worker([&] {
                        try { size->Advance(glyph_index); }
                        catch (const std::logic_error &) { rejected_thread = true; }
                    });
                    worker.join();
                    Require(rejected_thread, "Cross-thread face use was allowed");
                    if (cycle == 0)
                        std::cout << relative << " mode=" << static_cast<int>(mode) << " em=672/64"
                                  << " ascent=" << metrics._ascent << " descent=" << metrics._descent
                                  << " line=" << metrics._line_height << " space=" << metrics._space_advance
                                  << '\n';
                    retained_size = size;
                }
                RequireFailure([&] { cache.LoadFace(root / "missing-font.ttf"); });
                RequireFailure([&] { cache.LoadFace(root / "CMakeLists.txt"); });
                RequireFailure([&] { face->GetSize(std::numeric_limits<float>::quiet_NaN(), EFontHinting::kNative); });
                RequireFailure([&] { face->GetSize(0, EFontHinting::kNative); });
                Require(cache.LoadFace(path) == face, "Failed load changed the live face");
                Require(cache.LoadFace(path, 1) != face, "Explicit source revision was ignored");
                retained_face = face;
            }
        }
        // Cache destruction must not invalidate retained instances or the library they depend on.
        Require(retained_size->Advance(retained_size->GlyphIndex('A')) > 0, "Retained instance expired");
        Require(retained_face->GetSize(12, EFontHinting::kNative)->EmPixels26Dot6() == 768,
                "Retained face expired");
        for (int size = 1; size <= 30; ++size)
        {
            try { retained_face->GetSize(static_cast<float>(size), EFontHinting::kNative); }
            catch (const std::runtime_error &) { break; }
        }
        RequireFailure([&] { retained_face->GetSize(255, EFontHinting::kAutoLight); });
        retained_size.reset();
        retained_face.reset();
        std::cout << "PASS: fractional sizes, roles, cache identity, rollback, affinity, budgets, 20 lifecycles\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
