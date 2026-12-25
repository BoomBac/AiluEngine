#include "Assets/VolumeTextureImport.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Texture.h"
#if AL_PLATFORM_WINDOWS
#include <Windows.h>
#endif

namespace Ailu
{
    bool ReadVolumeTextureMetadata(const Path &path, VolumeTextureFile::Metadata &metadata, String &error)
    {
        return VolumeTextureFile::Read(path, metadata, nullptr, error);
    }

    Ref<Render::Texture3D> CreateVolumeTexture(const VolumeTextureFile::Metadata &metadata, const std::vector<u16> &pixels)
    {
        if (!VolumeTextureFile::Valid(metadata) || pixels.size() != VolumeTextureFile::VoxelCount(metadata))
            return nullptr;
        Render::TextureDesc desc;
        desc._width = static_cast<u16>(metadata._size[0]);
        desc._height = static_cast<u16>(metadata._size[1]);
        desc._depth = static_cast<u16>(metadata._size[2]);
        desc._dimension = Render::ETextureDimension::kTex3D;
        desc._mip_num = 1;
        desc._format = EALGFormat::kALGFormatR16_FLOAT;
        desc._is_readable = true;
        desc._is_linear = true;
        auto result = Render::Texture3D::Create(desc);
        if (result)
        {
            result->SetVolumeMetadata(MakeRef<VolumeTextureFile::Metadata>(metadata));
            result->SetPixelData(reinterpret_cast<u8 *>(const_cast<u16 *>(pixels.data())), 0u);
        }
        return result;
    }

    bool BuildVolumeTexturePlacement(const VolumeTextureFile::Metadata &metadata,
        const Math::Matrix4x4f &local_to_world, std::array<Math::Vector4f, 3> &world_to_uvw,
        std::array<Math::Vector3f, 8> *corners)
    {
        using namespace Math;
        if (!VolumeTextureFile::Valid(metadata))
            return false;

        // Center the imported active extent at the ECS pivot. Scene Transform, not the
        // source file's placement, positions the instance. UV 0/1 are voxel edges.
        const auto &m = metadata._source_world_from_local_index;
        auto local_axis = [&m, &metadata](size_t i) -> Vector3f
        {
            const double size = metadata._size[i];
            return {static_cast<f32>(m[i] * size), static_cast<f32>(m[8 + i] * size),
                    static_cast<f32>(m[4 + i] * size)};
        };
        const auto center = TransformCoord(local_to_world, Vector3f::kZero);
        const auto x = TransformNormal(local_to_world, local_axis(0));
        const auto y = TransformNormal(local_to_world, local_axis(1));
        const auto z = TransformNormal(local_to_world, local_axis(2));
        const auto yz = CrossProduct(y, z);
        const f32 determinant = DotProduct(x, yz);
        const f32 basis_product = std::sqrt(DotProduct(x, x) * DotProduct(y, y) * DotProduct(z, z));
        if (!std::isfinite(basis_product) || basis_product <= 0.0f || !std::isfinite(determinant) ||
            std::abs(determinant) <= basis_product * 1e-6f)
            return false;
        const std::array<Vector3f, 3> normals{yz / determinant, CrossProduct(z, x) / determinant,
            CrossProduct(x, y) / determinant};
        for (size_t i = 0u; i != normals.size(); ++i)
        {
            const auto &n = normals[i];
            const f32 offset = 0.5f - DotProduct(n, center);
            if (!std::isfinite(n.x) || !std::isfinite(n.y) || !std::isfinite(n.z) || !std::isfinite(offset))
                return false;
            world_to_uvw[i] = {n.x, n.y, n.z, offset};
        }
        if (corners)
        {
            for (u32 i = 0u; i != 8u; ++i)
                (*corners)[i] = center + x * ((i & 1u) ? 0.5f : -0.5f) +
                    y * ((i & 2u) ? 0.5f : -0.5f) + z * ((i & 4u) ? 0.5f : -0.5f);
        }
        return true;
    }

    bool ConvertVdbVolumeTexture(const Path &input, const Path &output, String &error, const std::atomic_bool *cancelled)
    {
#if AL_PLATFORM_WINDOWS
        if (cancelled && cancelled->load())
        {
            error = "VDB conversion cancelled";
            return false;
        }
        std::wstring executable(32768u, L'\0');
        const auto len = ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (len == 0 || len >= executable.size())
        {
            error = "could not locate the Editor to find its VDB converter";
            return false;
        }
        executable.resize(len);
        const Path decoder = Path(executable).parent_path() / L"AiluVdbConvert.exe";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(decoder, ec))
        {
            error = "VDB converter not installed beside Editor.exe (AiluVdbConvert.exe); see volume texture import documentation";
            return false;
        }
        // Filenames cannot contain double quotes and none of these arguments ends in a directory separator.
        // Specify the application explicitly; do not consult PATH or use a shell.
        auto command_line = L"\"" + decoder.wstring() + L"\" \"" + input.wstring() + L"\" \"" + output.wstring() + L"\"";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        if (!::CreateProcessW(decoder.c_str(), command_line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                              decoder.parent_path().c_str(), &startup, &process))
        {
            error = "VDB converter failed to start; check its OpenVDB runtime dependencies";
            return false;
        }
        ::CloseHandle(process.hThread);
        const auto timeout = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        DWORD result;
        do
        {
            result = ::WaitForSingleObject(process.hProcess, 100u);
        }
        while (result == WAIT_TIMEOUT && !(cancelled && cancelled->load()) && std::chrono::steady_clock::now() < timeout);
        DWORD status = 1;
        if (result == WAIT_OBJECT_0)
            ::GetExitCodeProcess(process.hProcess, &status);
        else
        {
            ::TerminateProcess(process.hProcess, 1u);
            ::WaitForSingleObject(process.hProcess, INFINITE);
        }
        ::CloseHandle(process.hProcess);
        if (result != WAIT_OBJECT_0 || status != 0)
        {
            error = cancelled && cancelled->load() ? "VDB conversion cancelled" :
                result == WAIT_TIMEOUT ? "VDB converter exceeded its two-minute budget"
                : std::format("VDB converter rejected the volume (code {}); run it directly to inspect input validation", status);
            return false;
        }
        return true;
#else
        error = "direct VDB conversion is not available on this platform; import a converted .ailuvolume";
        return false;
#endif
    }
}
