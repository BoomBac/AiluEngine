#pragma once

#include "Framework/Platform/Api.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace Ailu::Render
{
    enum class EFontHinting : uint8_t { kNative, kAutoLight };

    // Physical pixels, retained at FreeType's 26.6 precision. Convert to logical units exactly once.
    struct FontRasterMetrics
    {
        float _ascent = 0.0f;
        float _descent = 0.0f;
        float _line_height = 0.0f;
        float _space_advance = 0.0f;
    };

    struct FontRasterLimits
    {
        uint32_t _page_size = 512;
        uint32_t _max_pages_per_size = 8;
        uint32_t _max_glyphs_per_size = 4096;
        uint64_t _max_atlas_bytes = 128ull * 1024 * 1024;
    };

    struct FontRasterGlyph
    {
        uint32_t _glyph_index = 0;
        uint64_t _page_revision = 0;
        uint32_t _page = UINT32_MAX;
        uint32_t _x = 0, _y = 0, _width = 0, _height = 0;
        int32_t _left = 0, _top = 0;
        float _advance = 0.0f;
    };

    struct FontRasterPage
    {
        std::vector<uint8_t> _rgba;
        uint64_t _revision = 0;
    };

    class FontRasterFace;
    class AILU_API FontRasterSize
    {
    public:
        ~FontRasterSize();
        FontRasterSize(const FontRasterSize &) = delete;
        FontRasterSize &operator=(const FontRasterSize &) = delete;
        int32_t EmPixels26Dot6() const;
        EFontHinting Hinting() const;
        FontRasterMetrics Metrics() const;
        uint32_t GlyphIndex(uint32_t codepoint) const;
        float Advance(uint32_t glyph_index) const;
        const FontRasterGlyph &EnsureGlyph(uint32_t glyph_index);
        // Non-throwing variant used by UI layout; failures are counted and the caller keeps advancing.
        bool TryEnsureGlyph(uint32_t glyph_index, FontRasterGlyph &glyph);
        const std::vector<FontRasterPage> &Pages() const;
        uint32_t PageSize() const;
        uint64_t RasterizedGlyphCount() const;
        uint32_t FailedGlyphCount() const;
        float Kerning(uint32_t first, uint32_t second) const;

    private:
        friend class FontRasterFace;
        struct Impl;
        explicit FontRasterSize(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> _impl;
    };

    class AILU_API FontRasterFace
    {
    public:
        ~FontRasterFace();
        FontRasterFace(const FontRasterFace &) = delete;
        FontRasterFace &operator=(const FontRasterFace &) = delete;
        // No DPI multiplication here: caller supplies the final physical em size.
        std::shared_ptr<FontRasterSize> GetSize(float em_pixels, EFontHinting hinting);

    private:
        friend class FontRasterCache;
        struct Impl;
        explicit FontRasterFace(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> _impl;
    };

    // Construct/use/destroy on the UI owner thread. Instances retain face bytes and the FT library.
    // Failed loads never replace a live face. Reload is explicit through the caller's source revision.
    class AILU_API FontRasterCache
    {
    public:
        explicit FontRasterCache(const FontRasterLimits &limits = {});
        ~FontRasterCache();
        FontRasterCache(const FontRasterCache &) = delete;
        FontRasterCache &operator=(const FontRasterCache &) = delete;
        std::shared_ptr<FontRasterFace> LoadFace(const std::filesystem::path &path, uint64_t source_revision = 0);

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
