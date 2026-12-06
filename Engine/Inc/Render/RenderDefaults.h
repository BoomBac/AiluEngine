#pragma once

#include "Assets/AssetResidency.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu
{
    class ResourceMgr;
    namespace Render
    {
        class Texture2D;
        class Mesh;
        class Material;
        struct Font;

        // Runtime-owned generated defaults only. Persistent asset current versions remain in AssetRegistry.
        class AILU_API RenderDefaults final
        {
        public:
            RenderDefaults() = default;
            RenderDefaults(const RenderDefaults &) = delete;
            RenderDefaults &operator=(const RenderDefaults &) = delete;
            ~RenderDefaults();
            bool Initialize(ResourceMgr &resources);
            void Shutdown();
            const Ref<Texture2D> &WhiteTexture() const { return _white_texture; }
            const Ref<Texture2D> &BlackTexture() const { return _black_texture; }
            const Ref<Texture2D> &GrayTexture() const { return _gray_texture; }
            const Ref<Texture2D> &NormalTexture() const { return _normal_texture; }
            const Ref<Texture2D> &LtcLut1() const { return _ltc_lut1; }
            const Ref<Texture2D> &LtcLut2() const { return _ltc_lut2; }
            const Ref<Mesh> &FullscreenQuad() const { return _fullscreen_quad; }
            const Ref<Mesh> &FullscreenTriangle() const { return _fullscreen_triangle; }
            const Ref<Material> &WireframeMaterial() const { return _wireframe_material; }
            const Ref<Material> &SkyboxMaterial() const { return _skybox_material; }
            const Ref<Material> &CubemapGenMaterial() const { return _cubemap_gen_material; }
            const Ref<Material> &EnvmapFilterMaterial() const { return _envmap_filter_material; }
            const Ref<Material> &BlitMaterial() const { return _blit_material; }
            const Ref<Material> &GizmoMaterial() const { return _gizmo_material; }
            const Ref<Material> &GridMaterial() const { return _grid_material; }
            const Ref<Material> &ForwardLitMaterial() const { return _forward_lit_material; }
            const Ref<Material> &Texture3dDrawerMaterial() const { return _texture3d_drawer_material; }
            const Ref<Font> &DefaultFont() const { return _default_font; }

        private:
            Vector<AssetResidencyPin> _builtin_pins;
            Ref<Texture2D> _white_texture;
            Ref<Texture2D> _black_texture;
            Ref<Texture2D> _gray_texture;
            Ref<Texture2D> _normal_texture;
            Ref<Texture2D> _ltc_lut1;
            Ref<Texture2D> _ltc_lut2;
            Ref<Mesh> _fullscreen_quad;
            Ref<Mesh> _fullscreen_triangle;
            Ref<Material> _wireframe_material;
            Ref<Material> _skybox_material;
            Ref<Material> _cubemap_gen_material;
            Ref<Material> _envmap_filter_material;
            Ref<Material> _blit_material;
            Ref<Material> _gizmo_material;
            Ref<Material> _grid_material;
            Ref<Material> _forward_lit_material;
            Ref<Material> _texture3d_drawer_material;
            Ref<Font> _default_font;
        };
    }
}
