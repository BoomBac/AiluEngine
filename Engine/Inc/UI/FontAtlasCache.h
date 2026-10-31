#pragma once
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Vector.h"
#include "Render/FontRasterCache.h"
#include <map>

namespace Ailu::Render { class Texture; }

namespace Ailu::UI
{
    struct FontAtlasStats
    {
        u64 _cpu_bytes = 0, _published_bytes = 0, _pending_bytes = 0;
        u64 _upload_count = 0, _upload_bytes = 0, _rasterized_glyphs = 0, _raster_failures = 0;
        u32 _size_count = 0, _page_count = 0;
    };

    // UI owner thread. Resolve only registers requests; Tick submits immutable snapshots at the frame update point.
    class AILU_API FontAtlasCache
    {
    public:
        Ref<Render::Texture> Resolve(const Ref<Render::FontRasterSize> &size, u32 page, u64 minimum_revision);
        bool Tick();
        FontAtlasStats Stats() const;

    private:
        struct Page
        {
            Ref<Render::Texture> _published, _pending;
            u64 _published_revision = 0, _pending_revision = 0;
        };
        struct Entry
        {
            // Cache registrations must not extend the face/size lifetime beyond fonts and layouts.
            Weak<Render::FontRasterSize> _size;
            Vector<Page> _pages;
        };
        std::map<Render::FontRasterSize *, Entry> _entries;
        u64 _upload_count = 0, _upload_bytes = 0;
    };
}
