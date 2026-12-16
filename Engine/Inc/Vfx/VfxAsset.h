#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Vfx/VfxTypes.h"
#include <utility>
#include "generated/VfxAsset.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API VfxAsset : public Object
    {
        GENERATED_BODY()

    public:
        static constexpr const char *kDefaultTemplatePath = "engine://Vfx/DefaultParticle.alasset";

        VfxAsset();
        explicit VfxAsset(const String &name);

        const VfxEffectDesc &GetDescription() const { return _description; }
        void SetDescription(const VfxEffectDesc &description) { _description = description; }
        void SetDescription(VfxEffectDesc &&description) { _description = std::move(description); }

    private:
        VfxEffectDesc _description;
    };

    ACLASS()
    class AILU_API VfxAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _body;
    };
}// namespace Ailu
