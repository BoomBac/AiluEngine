#include "Render/FontRasterCache.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <cassert>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <thread>
#include <vector>

namespace Ailu::Render
{
    namespace
    {
        constexpr size_t kMaxFaces = 64;
        constexpr size_t kMaxSizesPerFace = 32;
        constexpr size_t kMaxFontBytes = 32 * 1024 * 1024;

        struct Library
        {
            FT_Library _library = nullptr;
            std::thread::id _owner = std::this_thread::get_id();
            FontRasterLimits _limits;
            uint64_t _atlas_bytes = 0;
            explicit Library(const FontRasterLimits &limits) : _limits(limits)
            {
                const uint64_t page_bytes = uint64_t(limits._page_size) * limits._page_size * 4;
                if (limits._page_size < 32 || limits._page_size > 2048 || !limits._max_pages_per_size ||
                    limits._max_pages_per_size > 16 || !limits._max_glyphs_per_size ||
                    limits._max_glyphs_per_size > 65536 || limits._max_atlas_bytes < page_bytes ||
                    limits._max_atlas_bytes > 512ull * 1024 * 1024)
                    throw std::invalid_argument("Invalid font atlas resource limits");
                if (FT_Init_FreeType(&_library))
                    throw std::runtime_error("FreeType initialization failed");
            }
            ~Library()
            {
                assert(_owner == std::this_thread::get_id());
                FT_Done_FreeType(_library);
            }
            void CheckThread() const
            {
                if (_owner != std::this_thread::get_id())
                    throw std::logic_error("Font raster cache must be used on its owner thread");
            }
        };

        struct FaceData
        {
            std::shared_ptr<Library> _library;
            std::vector<FT_Byte> _bytes;
        };

        struct NativeFace
        {
            std::shared_ptr<FaceData> _data;
            FT_Face _face = nullptr;
            explicit NativeFace(std::shared_ptr<FaceData> data) : _data(std::move(data))
            {
                _data->_library->CheckThread();
                if (FT_New_Memory_Face(_data->_library->_library, _data->_bytes.data(),
                                       static_cast<FT_Long>(_data->_bytes.size()), 0, &_face))
                    throw std::runtime_error("FreeType cannot open font face");
                if (!FT_IS_SCALABLE(_face) || FT_Select_Charmap(_face, FT_ENCODING_UNICODE))
                {
                    FT_Done_Face(_face);
                    _face = nullptr;
                    throw std::runtime_error("Dynamic UI fonts require a scalable Unicode face");
                }
            }
            ~NativeFace()
            {
                assert(_data->_library->_owner == std::this_thread::get_id());
                FT_Done_Face(_face);
            }
            NativeFace(const NativeFace &) = delete;
            NativeFace &operator=(const NativeFace &) = delete;
        };

        float GlyphAdvance(FT_GlyphSlot slot, EFontHinting hinting)
        {
            const FT_Pos correction = hinting == EFontHinting::kAutoLight ? slot->lsb_delta - slot->rsb_delta : 0;
            return (slot->advance.x + correction) / 64.0f;
        }

        FT_Int32 LoadFlags(EFontHinting hinting)
        {
            return FT_LOAD_NO_BITMAP | (hinting == EFontHinting::kAutoLight
                ? FT_LOAD_FORCE_AUTOHINT | FT_LOAD_TARGET_LIGHT : FT_LOAD_TARGET_NORMAL);
        }
    }

    struct FontRasterSize::Impl
    {
        NativeFace _native;
        int32_t _em_pixels;
        EFontHinting _hinting;
        FontRasterMetrics _metrics;
        struct Shelf { uint32_t _x = 1, _y = 1, _height = 0; };
        std::map<uint32_t, FontRasterGlyph> _glyphs;
        std::vector<FontRasterPage> _pages;
        std::vector<Shelf> _shelves;
        uint64_t _rasterized_count = 0;
        uint32_t _failed_count = 0;
        Impl(std::shared_ptr<FaceData> data, int32_t em_pixels, EFontHinting hinting)
            : _native(std::move(data)), _em_pixels(em_pixels), _hinting(hinting)
        {
            if (FT_Set_Char_Size(_native._face, 0, em_pixels, 72, 72))
                throw std::runtime_error("FreeType cannot set fractional em size");
            const auto &metrics = _native._face->size->metrics;
            _metrics._ascent = metrics.ascender / 64.0f;
            _metrics._descent = metrics.descender / 64.0f;
            _metrics._line_height = metrics.height / 64.0f;
            if (FT_Load_Char(_native._face, ' ', LoadFlags(hinting)))
                throw std::runtime_error("FreeType cannot load space metrics");
            _metrics._space_advance = GlyphAdvance(_native._face->glyph, hinting);
        }
        ~Impl()
        {
            const auto &library = _native._data->_library;
            assert(library->_owner == std::this_thread::get_id());
            library->_atlas_bytes -= uint64_t(_pages.size()) * library->_limits._page_size *
                                     library->_limits._page_size * 4;
        }
        void CheckThread() const { _native._data->_library->CheckThread(); }
    };

    struct FontRasterFace::Impl
    {
        std::shared_ptr<FaceData> _data;
        std::map<std::pair<int32_t, EFontHinting>, std::shared_ptr<FontRasterSize>> _sizes;
    };

    struct FontRasterCache::Impl
    {
        std::shared_ptr<Library> _library;
        explicit Impl(const FontRasterLimits &limits) : _library(std::make_shared<Library>(limits)) {}
        std::map<std::pair<std::filesystem::path, uint64_t>, std::shared_ptr<FontRasterFace>> _faces;
    };

    FontRasterSize::FontRasterSize(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}
    FontRasterSize::~FontRasterSize() = default;
    int32_t FontRasterSize::EmPixels26Dot6() const { _impl->CheckThread(); return _impl->_em_pixels; }
    EFontHinting FontRasterSize::Hinting() const { _impl->CheckThread(); return _impl->_hinting; }
    FontRasterMetrics FontRasterSize::Metrics() const { _impl->CheckThread(); return _impl->_metrics; }

    uint32_t FontRasterSize::GlyphIndex(uint32_t codepoint) const
    {
        _impl->CheckThread();
        return FT_Get_Char_Index(_impl->_native._face, codepoint);
    }

    float FontRasterSize::Advance(uint32_t glyph_index) const
    {
        _impl->CheckThread();
        if (auto it = _impl->_glyphs.find(glyph_index); it != _impl->_glyphs.end())
            return it->second._advance;
        auto face = _impl->_native._face;
        if (FT_Load_Glyph(face, glyph_index, LoadFlags(_impl->_hinting)))
            throw std::runtime_error("FreeType cannot load glyph metrics");
        return GlyphAdvance(face->glyph, _impl->_hinting);
    }

    const std::vector<FontRasterPage> &FontRasterSize::Pages() const
    {
        _impl->CheckThread();
        return _impl->_pages;
    }
    uint32_t FontRasterSize::PageSize() const
    {
        _impl->CheckThread();
        return _impl->_native._data->_library->_limits._page_size;
    }
    uint64_t FontRasterSize::RasterizedGlyphCount() const
    {
        _impl->CheckThread();
        return _impl->_rasterized_count;
    }

    uint32_t FontRasterSize::FailedGlyphCount() const
    {
        _impl->CheckThread();
        return _impl->_failed_count;
    }

    bool FontRasterSize::TryEnsureGlyph(uint32_t glyph_index, FontRasterGlyph &glyph)
    {
        _impl->CheckThread();
        if (auto it = _impl->_glyphs.find(glyph_index); it != _impl->_glyphs.end())
        {
            glyph = it->second;
            return true;
        }
        try
        {
            glyph = EnsureGlyph(glyph_index);
            return true;
        }
        catch (const std::exception &)
        {
            ++_impl->_failed_count;
            return false;
        }
    }

    const FontRasterGlyph &FontRasterSize::EnsureGlyph(uint32_t glyph_index)
    {
        _impl->CheckThread();
        if (auto it = _impl->_glyphs.find(glyph_index); it != _impl->_glyphs.end())
            return it->second;
        auto &library = *_impl->_native._data->_library;
        const auto &limits = library._limits;
        if (_impl->_glyphs.size() >= limits._max_glyphs_per_size)
            throw std::runtime_error("Font glyph cache budget exhausted");
        auto face = _impl->_native._face;
        if (FT_Load_Glyph(face, glyph_index, LoadFlags(_impl->_hinting)))
            throw std::runtime_error("FreeType glyph load failed");
        const float advance = GlyphAdvance(face->glyph, _impl->_hinting);
        if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL))
            throw std::runtime_error("FreeType grayscale rasterization failed");
        ++_impl->_rasterized_count;
        const auto &bitmap = face->glyph->bitmap;
        FontRasterGlyph glyph;
        glyph._glyph_index = glyph_index;
        glyph._advance = advance;
        glyph._left = face->glyph->bitmap_left;
        glyph._top = face->glyph->bitmap_top;
        glyph._width = bitmap.width;
        glyph._height = bitmap.rows;
        if (glyph._width && glyph._height)
        {
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.num_grays != 256)
                throw std::runtime_error("Font requires 8-bit grayscale coverage");
            const auto edge = limits._page_size;
            if (glyph._width + 2 > edge || glyph._height + 2 > edge)
                throw std::runtime_error("Font glyph exceeds atlas page dimensions");
            Impl::Shelf shelf;
            uint32_t page_index = 0;
            for (; page_index < _impl->_pages.size(); ++page_index)
            {
                shelf = _impl->_shelves[page_index];
                if (shelf._x + glyph._width + 1 > edge)
                {
                    shelf._x = 1;
                    shelf._y += shelf._height + 2;
                    shelf._height = 0;
                }
                if (shelf._y + glyph._height + 1 <= edge) break;
            }
            if (page_index == _impl->_pages.size())
            {
                const uint64_t page_bytes = uint64_t(edge) * edge * 4;
                if (page_index >= limits._max_pages_per_size ||
                    library._atlas_bytes + page_bytes > limits._max_atlas_bytes)
                    throw std::runtime_error("Font atlas page/memory budget exhausted");
                FontRasterPage page;
                page._rgba.resize(static_cast<size_t>(page_bytes), 255);
                for (size_t i = 3; i < page._rgba.size(); i += 4) page._rgba[i] = 0;
                _impl->_pages.push_back(std::move(page));
                _impl->_shelves.emplace_back();
                library._atlas_bytes += page_bytes;
                shelf = {};
            }
            glyph._page = page_index;
            glyph._x = shelf._x;
            glyph._y = shelf._y;
            auto &page = _impl->_pages[page_index];
            // FreeType defines pitch as the signed offset for moving down one row.
            for (uint32_t y = 0; y < glyph._height; ++y)
            {
                const auto row = bitmap.buffer + static_cast<ptrdiff_t>(y) * bitmap.pitch;
                for (uint32_t x = 0; x < glyph._width; ++x)
                    page._rgba[((glyph._y + y) * edge + glyph._x + x) * 4 + 3] = row[x];
            }
            shelf._x += glyph._width + 2;
            shelf._height = std::max(shelf._height, glyph._height);
            _impl->_shelves[page_index] = shelf;
            glyph._page_revision = ++page._revision;
        }
        return _impl->_glyphs.emplace(glyph_index, glyph).first->second;
    }

    float FontRasterSize::Kerning(uint32_t first, uint32_t second) const
    {
        _impl->CheckThread();
        FT_Vector kerning{};
        // Keep fractional pair adjustment; do not round every pen advance to whole pixels.
        if (FT_Get_Kerning(_impl->_native._face, first, second, FT_KERNING_UNFITTED, &kerning))
            throw std::runtime_error("FreeType cannot read pair kerning");
        return kerning.x / 64.0f;
    }

    FontRasterFace::FontRasterFace(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}
    FontRasterFace::~FontRasterFace() = default;

    std::shared_ptr<FontRasterSize> FontRasterFace::GetSize(float em_pixels, EFontHinting hinting)
    {
        _impl->_data->_library->CheckThread();
        if (!std::isfinite(em_pixels) || em_pixels < 1.0f || em_pixels > 256.0f)
            throw std::invalid_argument("Font em size must be finite and within [1, 256] physical pixels");
        if (hinting != EFontHinting::kNative && hinting != EFontHinting::kAutoLight)
            throw std::invalid_argument("Unknown font hinting mode");
        const auto em_26dot6 = static_cast<int32_t>(std::lround(em_pixels * 64.0f));
        const auto key = std::make_pair(em_26dot6, hinting);
        if (auto it = _impl->_sizes.find(key); it != _impl->_sizes.end())
            return it->second;
        if (_impl->_sizes.size() >= kMaxSizesPerFace)
            throw std::runtime_error("Font size cache budget exhausted (32 instances per face)");
        auto impl = std::make_unique<FontRasterSize::Impl>(_impl->_data, em_26dot6, hinting);
        auto instance = std::shared_ptr<FontRasterSize>(new FontRasterSize(std::move(impl)));
        _impl->_sizes.emplace(key, instance);
        return instance;
    }

    FontRasterCache::FontRasterCache(const FontRasterLimits &limits) : _impl(std::make_unique<Impl>(limits)) {}
    FontRasterCache::~FontRasterCache() = default;

    std::shared_ptr<FontRasterFace> FontRasterCache::LoadFace(const std::filesystem::path &path,
                                                           uint64_t source_revision)
    {
        _impl->_library->CheckThread();
        const auto key = std::make_pair(std::filesystem::weakly_canonical(path), source_revision);
        if (auto it = _impl->_faces.find(key); it != _impl->_faces.end())
            return it->second;
        if (_impl->_faces.size() >= kMaxFaces)
            throw std::runtime_error("Font face cache budget exhausted (64 faces)");
        std::ifstream stream(key.first, std::ios::binary | std::ios::ate);
        const auto byte_count = stream.tellg();
        if (!stream || byte_count <= 0 || byte_count > static_cast<std::streamoff>(kMaxFontBytes))
            throw std::runtime_error("Font file is unavailable, empty or exceeds the 32 MiB budget");
        auto data = std::make_shared<FaceData>();
        data->_library = _impl->_library;
        data->_bytes.resize(static_cast<size_t>(byte_count));
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char *>(data->_bytes.data()), byte_count))
            throw std::runtime_error("Font file read failed");
        NativeFace validation(data);
        auto impl = std::make_unique<FontRasterFace::Impl>();
        impl->_data = std::move(data);
        auto face = std::shared_ptr<FontRasterFace>(new FontRasterFace(std::move(impl)));
        _impl->_faces.emplace(key, face);
        return face;
    }
}
