#include "UI/FontAtlasCache.h"
#include "Render/Texture.h"

namespace Ailu::UI
{
    Ref<Render::Texture> FontAtlasCache::Resolve(const Ref<Render::FontRasterSize> &size, u32 page,
                                               u64 minimum_revision)
    {
        if (!size || page >= size->Pages().size()) return {};
        auto &entry = _entries[size.get()];
        // A recycled FontRasterSize address must not inherit another instance's published versions.
        if (entry._size.lock().get() != size.get())
        {
            entry._pages.clear();
            entry._size = size;
        }
        entry._pages.resize(size->Pages().size());
        const auto &version = entry._pages[page];
        return version._published_revision >= minimum_revision ? version._published : nullptr;
    }

    bool FontAtlasCache::Tick()
    {
        bool published = false;
        for (auto it = _entries.begin(); it != _entries.end();)
        {
            auto size = it->second._size.lock();
            if (!size)
            {
                it = _entries.erase(it);
                continue;
            }
            auto &entry = it->second;
            const auto &pages = size->Pages();
            entry._pages.resize(pages.size());
            for (size_t index = 0; index < pages.size(); ++index)
            {
                auto &version = entry._pages[index];
                if (version._pending)
                {
                    if (!version._pending->IsReady()) continue;
                    version._published = std::move(version._pending);
                    version._published_revision = version._pending_revision;
                    published = true;
                }
                const auto &page = pages[index];
                if (page._revision == version._published_revision) continue;
                // Never update an already-published Texture2D. Old draw/cache refs retire via the resource registry.
                Render::TextureDesc desc;
                desc._width = desc._height = static_cast<u16>(size->PageSize());
                desc._format = Render::ConvertTextureFormatToPixelFormat(Render::ETextureFormat::kRGBA32);
                desc._is_linear = true;
                desc._mip_num = 1;
                auto texture = Render::Texture2D::Create(desc);
                texture->Name(std::format("UIFontAtlas_{}px_{}_{}_{}",
                                          size->EmPixels26Dot6(), size->Hinting() == Render::EFontHinting::kAutoLight ?
                                              "autolight" : "native", index, page._revision));
                texture->FilterMode(Render::EFilterMode::kBilinear);
                texture->WrapMode(Render::EWrapMode::kClamp);
                texture->SetPixelData(const_cast<u8 *>(page._rgba.data()), 0);
                texture->Apply();
                version._pending = std::move(texture);
                version._pending_revision = page._revision;
                ++_upload_count;
                _upload_bytes += page._rgba.size();
            }
            ++it;
        }
        return published;
    }

    FontAtlasStats FontAtlasCache::Stats() const
    {
        FontAtlasStats stats;
        stats._upload_count = _upload_count;
        stats._upload_bytes = _upload_bytes;
        for (const auto &[key, entry] : _entries)
        {
            auto size = entry._size.lock();
            if (!size) continue;
            ++stats._size_count;
            stats._rasterized_glyphs += size->RasterizedGlyphCount();
            stats._raster_failures += size->FailedGlyphCount();
            const auto &pages = size->Pages();
            stats._page_count += static_cast<u32>(pages.size());
            for (size_t index = 0; index < pages.size(); ++index)
            {
                const auto bytes = pages[index]._rgba.size();
                stats._cpu_bytes += bytes;
                if (index < entry._pages.size() && entry._pages[index]._published) stats._published_bytes += bytes;
                if (index < entry._pages.size() && entry._pages[index]._pending) stats._pending_bytes += bytes;
            }
        }
        return stats;
    }
}
