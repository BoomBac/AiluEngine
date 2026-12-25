#include "Render/Vfx/VfxGpuAbi.h"
#include "Render/Buffer.h"
#include "RHI/DX12/D3DDeviceCaps.h"
#include "Vfx/VfxCodec.h"
#include <Ext/rapidjson/inc/document.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdio>
#include <type_traits>

using Ailu::Render::GpuParticleState;
using DrawIndexedArgs = Ailu::Render::DrawIndexedArguments;
static_assert(std::is_trivially_copyable_v<GpuParticleState> && std::is_standard_layout_v<GpuParticleState>);
static_assert(sizeof(GpuParticleState) == 80 && alignof(GpuParticleState) == 16);
static_assert(offsetof(GpuParticleState, _position) == 0 && offsetof(GpuParticleState, _age) == 12);
static_assert(offsetof(GpuParticleState, _velocity) == 16 && offsetof(GpuParticleState, _lifetime) == 28);
static_assert(offsetof(GpuParticleState, _base_color) == 32 && offsetof(GpuParticleState, _base_size) == 48);
static_assert(offsetof(GpuParticleState, _rotation) == 56 && offsetof(GpuParticleState, _angular_velocity) == 60);
static_assert(offsetof(GpuParticleState, _seed) == 64 && offsetof(GpuParticleState, _serial_lo) == 68);
static_assert(offsetof(GpuParticleState, _serial_hi) == 72 && offsetof(GpuParticleState, _reserved) == 76);
// Indirect records are five DWORDs, not alignas(16): that would silently change the array stride to 32.
static_assert(sizeof(DrawIndexedArgs) == 20 && alignof(DrawIndexedArgs) == 4);
static_assert(sizeof(DrawIndexedArgs) == sizeof(D3D12_DRAW_INDEXED_ARGUMENTS));
static_assert(offsetof(DrawIndexedArgs, _index_count_per_instance) == 0 && offsetof(DrawIndexedArgs, _instance_count) == 4);
static_assert(offsetof(DrawIndexedArgs, _start_index_location) == 8 && offsetof(DrawIndexedArgs, _base_vertex_location) == 12);
static_assert(offsetof(DrawIndexedArgs, _start_instance_location) == 16 && std::is_signed_v<decltype(DrawIndexedArgs::_base_vertex_location)>);
static_assert(Ailu::RHI::DeviceCaps{}._shader_model_major == 0 && Ailu::RHI::DeviceCaps{}._shader_model_minor == 0);

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace Ailu;
    RHI::DeviceCaps caps{};
    caps._shader_model_major = 99;
    CHECK(RHI::DX12::QueryD3D12DeviceCapabilities(nullptr, caps) == E_INVALIDARG);
    CHECK(caps._shader_model_major == 0 && caps._shader_model_minor == 0);
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))));
    CHECK(SUCCEEDED(RHI::DX12::QueryD3D12DeviceCapabilities(device.Get(), caps)));
    // Independent reference: ask successively for every version from 5.1 through the SDK maximum.
    UINT highest = 0;
    for (UINT v = D3D_SHADER_MODEL_5_1; v <= D3D_HIGHEST_SHADER_MODEL; v = v == D3D_SHADER_MODEL_5_1 ? D3D_SHADER_MODEL_6_0 : v + 1)
    {
        D3D12_FEATURE_DATA_SHADER_MODEL sm{static_cast<D3D_SHADER_MODEL>(v)};
        const HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm));
        CHECK(SUCCEEDED(hr) || hr == E_INVALIDARG);
        if (SUCCEEDED(hr) && sm.HighestShaderModel > highest)
            highest = sm.HighestShaderModel;
    }
    CHECK((UINT(caps._shader_model_major) << 4 | caps._shader_model_minor) == highest);

    VfxEffectDesc effect;
    VfxCodecResult result;
    CHECK(DecodeVfxEffect(R"({"emitters":[{}]})", effect, &result));
    CHECK(!effect._emitters.front()._bounds && EncodeVfxEffect(effect).find("\"bounds\"") == String::npos);
    rapidjson::Document schema;
    schema.Parse(DescribeVfxSchema().c_str());
    CHECK(!schema.HasParseError() && schema.HasMember("schema_version") && schema["schema_version"].IsInt() && schema["schema_version"].GetInt() == 1);
    CHECK(DecodeVfxEffect(R"({"emitters":[{"space":"world","bounds":{"bounds_min":[-2,0,-4],"bounds_max":[2,1,4]}}]})", effect, &result));
    const auto encoded = EncodeVfxEffect(effect);
    CHECK(DecodeVfxEffect(encoded, effect, &result) && encoded == EncodeVfxEffect(effect));
    CHECK(effect._emitters.front()._bounds->_bounds_min.x == -2 && effect._emitters.front()._bounds->_bounds_max.z == 4);
    CHECK(!DecodeVfxEffect(R"({"emitters":[{"bounds":{"bounds_min":[0,0,0]}}]})", effect, &result));
    CHECK(!DecodeVfxEffect(R"({"emitters":[{"bounds":{"bounds_min":[3,0,0],"bounds_max":[2,3,4]}}]})", effect, &result));
    CHECK(!DecodeVfxEffect(R"({"emitters":[{"backend":"gpu"}]})", effect, &result) && result._error_code == "unsupported_backend");
    std::printf("VfxGpuAbiSmoke PASS particle=80/align16 indexed=20/align4 DeviceCaps SM=%u.%u native=0x%x bounds/schema1 CPU default intact\n",
                UINT(caps._shader_model_major), UINT(caps._shader_model_minor), highest);
    return 0;
}
