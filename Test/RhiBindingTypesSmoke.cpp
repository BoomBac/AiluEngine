#include "RHI/Types/Binding.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <limits>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI binding headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    unsigned s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }
    BindingDesc Binding(EBindingType type, unsigned binding = 0, unsigned set = 0, unsigned count = 1,
                        EShaderStage stages = EShaderStage::kCompute)
    {
        return {set, binding, type, stages, count, EBindingFlags::kNone};
    }
    ViewHandle View()
    {
        ViewHandle view;
        view._device_id = 11;
        view._resource_index = 7;
        view._resource_generation = 3;
        view._resource_version = 19;
        view._view_index = 2;
        return view;
    }
    void LayoutValidation()
    {
        constexpr std::array types{EBindingType::kConstantBuffer, EBindingType::kSampledTexture, EBindingType::kStorageTexture,
            EBindingType::kReadOnlyBuffer, EBindingType::kStorageBuffer, EBindingType::kSampler, EBindingType::kAccelerationStructure};
        constexpr std::array stages{EShaderStage::kVertex, EShaderStage::kPixel, EShaderStage::kCompute, EShaderStage::kGeometry,
            EShaderStage::kHull, EShaderStage::kDomain, EShaderStage::kMesh, EShaderStage::kAmplification, EShaderStage::kRayGen,
            EShaderStage::kHit, EShaderStage::kMiss, EShaderStage::kCallable};
        for (const auto type : types)
            for (const auto stage : stages)
                Check(!ValidateBindingLayout({{Binding(type, 2, 3, 4, stage)}, {}}), "BIND-01 each type/stage has a portable layout");
        Check(!ValidateBindingLayout({}), "BIND-01 empty shader layout");
        BindingLayoutDesc layout{{Binding(EBindingType::kSampledTexture), Binding(EBindingType::kStorageTexture),
                                  Binding(EBindingType::kConstantBuffer), Binding(EBindingType::kSampler)}, {}};
        Check(!ValidateBindingLayout(layout), "BIND-01 independent t/u/b/s namespaces may use register zero");
        for (const auto type : {EBindingType::kReadOnlyBuffer, EBindingType::kAccelerationStructure, EBindingType::kSampledTexture})
        {
            auto bad = layout;
            bad._bindings.push_back(Binding(type));
            Check(ValidateBindingLayout(bad), "BIND-02 conflicting SRV types cannot occupy the same register");
        }
        layout = {{Binding(EBindingType::kSampledTexture, 7, 3, 4)}, {}};
        for (unsigned binding = 7; binding < 11; ++binding)
        {
            auto bad = layout;
            bad._bindings.push_back(Binding(EBindingType::kReadOnlyBuffer, binding, 3));
            Check(ValidateBindingLayout(bad), "BIND-02 every overlapping array element rejects");
        }
        layout._bindings.push_back(Binding(EBindingType::kReadOnlyBuffer, 11, 3));
        Check(!ValidateBindingLayout(layout), "BIND-01 adjacent descriptor arrays do not overlap");
        layout._bindings.push_back(Binding(EBindingType::kReadOnlyBuffer, 7, 4));
        Check(!ValidateBindingLayout(layout), "BIND-01 identical registers in separate sets do not overlap");
        for (const auto count : {0u, UINT32_MAX})
            Check(ValidateBindingLayout({{Binding(EBindingType::kSampledTexture, 7, 0, count)}, {}}), "BIND-02 zero/overflow array counts reject");
        auto bad = Binding(EBindingType::kSampledTexture);
        bad._type = static_cast<EBindingType>(255);
        Check(ValidateBindingLayout({{bad}, {}}), "BIND-02 invalid binding type rejects");
        bad = Binding(EBindingType::kSampledTexture);
        bad._stages = static_cast<EShaderStage>(0);
        Check(ValidateBindingLayout({{bad}, {}}), "BIND-02 empty visibility rejects");
        bad._stages = static_cast<EShaderStage>(0x80000000u);
        Check(ValidateBindingLayout({{bad}, {}}), "BIND-02 unknown visibility bit rejects");
        bad = Binding(EBindingType::kSampledTexture);
        bad._flags = static_cast<EBindingFlags>(128);
        Check(ValidateBindingLayout({{bad}, {}}), "BIND-02 unknown binding flags reject");
    }
    void CanonicalLayout()
    {
        BindingLayoutDesc original{{Binding(EBindingType::kSampledTexture, 7, 3, 4), Binding(EBindingType::kStorageBuffer, 4, 2),
                                    Binding(EBindingType::kSampler, 1, 11, 2048)}, {}};
        auto reversed = original;
        std::reverse(reversed._bindings.begin(), reversed._bindings.end());
        const auto normalized = NormalizeBindingLayout(original);
        Check(CanonicalBindingLayoutEqual(normalized, NormalizeBindingLayout(reversed)), "BIND-01 input order does not change canonical layout");
        Check(CanonicalBindingLayoutHash(normalized) == CanonicalBindingLayoutHash(NormalizeBindingLayout(reversed)),
              "BIND-01 input order does not change canonical hash");
        Check(CanonicalBindingLayoutEqual(normalized, NormalizeBindingLayout(normalized)), "BIND-01 normalization is idempotent");
        Check(original._bindings.front()._binding == 7, "BIND-01 normalization does not mutate caller description");
        for (unsigned field = 0; field < 6; ++field)
        {
            auto changed = original;
            auto &binding = changed._bindings.front();
            if (field == 0) ++binding._set;
            if (field == 1) ++binding._binding;
            if (field == 2) binding._type = EBindingType::kReadOnlyBuffer;
            if (field == 3) binding._stages = EShaderStage::kPixel;
            if (field == 4) ++binding._count;
            if (field == 5) binding._flags = EBindingFlags::kBindless;
            Check(!CanonicalBindingLayoutEqual(normalized, NormalizeBindingLayout(changed)), "BIND-02 canonical equality includes every binding field");
        }
    }
    void ReflectionValidation()
    {
        BindingLayoutDesc reflected{{Binding(EBindingType::kSampledTexture, 2, 3, 4, EShaderStage::kPixel)}, {}};
        auto layout = reflected;
        Check(!ValidateBindingLayout(layout, reflected), "BIND-01 exact reflection match");
        layout._bindings.front()._stages = EShaderStage::kPixel | EShaderStage::kVertex;
        layout._bindings.push_back(Binding(EBindingType::kConstantBuffer));
        Check(!ValidateBindingLayout(layout, reflected), "BIND-01 explicit layout may cover additional stages/resources");
        for (unsigned field = 0; field < 5; ++field)
        {
            auto bad = reflected;
            auto &binding = bad._bindings.front();
            if (field == 0) ++binding._set;
            if (field == 1) ++binding._binding;
            if (field == 2) binding._type = EBindingType::kReadOnlyBuffer;
            if (field == 3) binding._stages = EShaderStage::kVertex;
            if (field == 4) --binding._count;
            Check(ValidateBindingLayout(bad, reflected), "BIND-02 reflection mismatch reports failure");
        }
        Check(ValidateBindingLayout({}, reflected), "BIND-02 missing reflection resource rejects");
        layout = reflected;
        ++layout._bindings.front()._count;
        Check(ValidateBindingLayout(layout, reflected), "BIND-02 oversized reflection array also rejects schema mismatch");
    }
    void PushConstants()
    {
        BindingLayoutDesc layout;
        layout._push_constants.push_back({2, 3, 0, 16, EShaderStage::kCompute});
        Check(!ValidateBindingLayout(layout), "BIND-01 aligned push constants accepted");
        for (unsigned field = 0; field < 5; ++field)
        {
            auto bad = layout;
            auto &range = bad._push_constants.front();
            if (field == 0) range._size = 0;
            if (field == 1) range._offset = 1;
            if (field == 2) range._size = 3;
            if (field == 3) range._offset = UINT32_MAX - 3;
            if (field == 4) range._stages = static_cast<EShaderStage>(0);
            Check(ValidateBindingLayout(bad), "BIND-02 malformed push constant range rejects");
        }
        auto bad = layout;
        bad._push_constants.push_back({2, 3, 12, 8, EShaderStage::kCompute});
        Check(ValidateBindingLayout(bad), "BIND-02 overlapping push constants reject");
        bad = layout;
        bad._bindings.push_back(Binding(EBindingType::kConstantBuffer, 3, 2));
        Check(ValidateBindingLayout(bad), "BIND-02 push constant register cannot alias CBV");
        auto reordered = layout;
        reordered._push_constants.push_back({4, 5, 0, 4, EShaderStage::kPixel});
        auto reverse = reordered;
        std::reverse(reverse._push_constants.begin(), reverse._push_constants.end());
        Check(CanonicalBindingLayoutEqual(NormalizeBindingLayout(reverse), NormalizeBindingLayout(reordered)), "BIND-01 push range order canonicalized");
        Check(CanonicalBindingLayoutHash(NormalizeBindingLayout(reverse)) == CanonicalBindingLayoutHash(NormalizeBindingLayout(reordered)),
              "BIND-01 push range hash order independent");
    }
    void BindingSets()
    {
        BindingLayoutDesc layout{{Binding(EBindingType::kSampledTexture, 3, 2, 2)}, {}};
        BindingValue value;
        value._set = 2;
        value._binding = 3;
        value._type = EBindingType::kSampledTexture;
        value._view = View();
        BindingSetDesc set;
        set._bindings.push_back(value);
        Check(ValidateBindingSet(layout, set), "BIND-02 partial descriptor array rejects");
        ++value._array_element;
        set._bindings.push_back(value);
        Check(!ValidateBindingSet(layout, set), "BIND-01 complete typed descriptor array accepted");
        auto bad = set;
        bad._bindings.push_back(value);
        Check(ValidateBindingSet(layout, bad), "BIND-02 duplicate array element rejects");
        bad = set;
        bad._bindings.back()._array_element = 2;
        Check(ValidateBindingSet(layout, bad), "BIND-02 array element outside layout rejects");
        for (unsigned field = 0; field < 6; ++field)
        {
            bad = set;
            auto &binding = bad._bindings.front();
            if (field == 0) ++binding._set;
            if (field == 1) ++binding._binding;
            if (field == 2) binding._type = EBindingType::kStorageTexture;
            if (field == 3) binding._view = {};
            if (field == 4) binding._view._view_generation = 0;
            if (field == 5) binding._bindless = {11, 3, 7, EBindingType::kReadOnlyBuffer};
            Check(ValidateBindingSet(layout, bad), "BIND-02 wrong address/type/missing/ambiguous typed value rejects");
        }
        Check(ValidateBindingSet({{Binding(EBindingType::kSampler)}, {}}, {{{}}}), "BIND-02 missing sampler handle rejects");
        BindingLayoutDesc static_sampler{{Binding(EBindingType::kSampler)}, {}};
        static_sampler._bindings.front()._flags = EBindingFlags::kStaticSampler;
        Check(!ValidateBindingSet(static_sampler, {}), "BIND-01 static sampler needs no mutable set value");
        BindingValue static_value;
        static_value._type = EBindingType::kSampler;
        Check(ValidateBindingSet(static_sampler, {{static_value}}), "BIND-02 static sampler cannot be updated");
        BindingLayoutDesc bindless{{Binding(EBindingType::kReadOnlyBuffer)}, {}};
        bindless._bindings.front()._flags = EBindingFlags::kBindless;
        bindless._bindings.front()._count = 4096;
        BindingValue table;
        table._type = EBindingType::kReadOnlyBuffer;
        table._bindless = {5, 2, 19, EBindingType::kReadOnlyBuffer};
        Check(!ValidateBindingSet(bindless, {{table}}), "BIND-01 shared bindless table needs one typed publication without array expansion");
        for (unsigned field = 0; field < 4; ++field)
        {
            auto bad_table = table;
            if (field == 0) bad_table._bindless._owner = 0;
            if (field == 1) bad_table._bindless._index = UINT32_MAX;
            if (field == 2) bad_table._bindless._generation = 0;
            if (field == 3) bad_table._bindless._type = EBindingType::kStorageBuffer;
            Check(ValidateBindingSet(bindless, {{bad_table}}), "BIND-02 invalid or mismatched bindless handle rejects structurally");
        }
        Check(!ValidateBindingSet({}, {}), "BIND-01 empty binding set matches empty layout");
    }
}

int main()
{
    LayoutValidation();
    CanonicalLayout();
    ReflectionValidation();
    PushConstants();
    BindingSets();
    std::cout << (s_failures ? "FAIL" : "PASS") << " checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures ? 1 : 0;
}
