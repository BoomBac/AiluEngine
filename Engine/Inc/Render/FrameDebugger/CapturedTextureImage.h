#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include "RHI/Types/Format.h"
#include <array>
#include <functional>
#include <mutex>

namespace Ailu::Render::FrameDebugger
{
    struct CapturedTextureSelection
    {
        u64 _view_id = 0u;
        u32 _execution_ordinal = 0u;
        u32 _pass_record_index = ~0u;
        u32 _access_index = ~0u;
        bool _is_output = false;
        u32 _mip_level = 0u;
        u32 _mip_count = 1u;
        u32 _array_slice = 0u;
        u32 _array_slice_count = 1u;
        // Display/drift guards only. Identity is the View/execution/declaration/access tuple above.
        String _expected_pass_name;
        String _expected_resource_name;
    };

    struct CapturedTextureIdentity
    {
        u32 _capture_revision = 0u;
        u64 _frame_index = 0u;
        u64 _view_id = 0u;
        u64 _graph_execution_id = 0u;
        u32 _pass_record_index = ~0u;
        RDG::RGHandle _resource_handle{};
        u32 _access_index = ~0u;
        bool _is_output = false;
        u32 _mip_level = 0u;
        u32 _array_slice = 0u;
        u32 _display_mode = 0u;
        u32 _exposure_index = 2u;
        u32 _color_space_mode = 0u;
    };

    enum class ECapturedTextureStatus : u8
    {
        kPending,
        kReady,
        kUnsupported,
        kDiscarded,
        kUninitialized,
        kBudgetExceeded,
        kNotFound,
        kCancelled,
        kFailed
    };

    enum class ECapturedTexturePlaneAxis : u8 { kX, kY, kZ };

    struct CapturedTexturePixels
    {
        u32 _width = 0u;
        u32 _height = 0u;
        RHI::EPixelFormat _format = RHI::EPixelFormat::kUnknown;
        u32 _source_width = 0u;
        u32 _source_height = 0u;
        // Independently owned RGBA32F. Float/normalized/BC values are linear; sRGB RGB is decoded once, alpha stays unchanged.
        // Integer display maps uint / max and (sint - min) / (max - min); exact picks use the sidecar, never these display values.
        Vector<f32> _rgba;
        // Integer formats only: four exact widened component bits per output pixel, with absent channels 0 and alpha 1.
        // Signed components use the two's-complement bit pattern of their sign-extended i32 value.
        Vector<u32> _integer_rgba;
        u32 _depth = 1u;
        u32 _source_depth = 1u;
        bool _is_volume = false;
        bool _is_plane = false;
        ECapturedTexturePlaneAxis _plane_axis = ECapturedTexturePlaneAxis::kZ;
        u32 _plane_index = 0u;
        // Extracted planes retain the original volume's output XYZ extents and original source XYZ dimensions above.
        std::array<u32, 3> _volume_extent{};
    };

    enum class ECapturedTextureValueKind : u8 { kFloat, kUint, kSint };

    struct CapturedTexturePixelValue
    {
        RHI::EPixelFormat _source_format = RHI::EPixelFormat::kUnknown;
        ECapturedTextureValueKind _kind = ECapturedTextureValueKind::kFloat;
        u32 _component_count = 0u;
        u32 _source_x = 0u;
        u32 _source_y = 0u;
        u32 _source_z = 0u;
        bool _is_resampled = false;
        // Only the array selected by _kind contains values. Float means decoded linear/normalized/BC components, not encoded source bits.
        std::array<f64, 4> _float{};
        std::array<u32, 4> _uint{};
        std::array<i32, 4> _sint{};
    };

    struct CapturedTextureResult
    {
        CapturedTextureIdentity _identity;
        ECapturedTextureStatus _status = ECapturedTextureStatus::kPending;
        String _message;
        Ref<const CapturedTexturePixels> _pixels;
    };

    // A capture owns its slots; transport callbacks capture weak slots and no live graph/resource/UI pointers.
    // Publication is first-terminal-wins. Poll/release callbacks run outside the slot mutex.
    class AILU_API CapturedTextureImageSlot final
    {
    public:
        explicit CapturedTextureImageSlot(CapturedTextureIdentity identity);
        ~CapturedTextureImageSlot();
        CapturedTextureResult Snapshot() const;
        bool Complete(Ref<const CapturedTexturePixels> pixels);
        bool Fail(ECapturedTextureStatus status, String message);
        bool Cancel();
        // Frontend-only setup: aliases retain an earlier immutable image without owning/cancelling its transport.
        bool AliasFrom(Ref<CapturedTextureImageSlot> source);
        bool IsAlias() const;
        void SetTransport(std::function<void()> poll, std::function<void()> release);

    private:
        mutable std::mutex _mutex;
        CapturedTextureResult _result;
        Ref<CapturedTextureImageSlot> _alias_source;
        bool _is_alias = false;
        std::function<void()> _poll;
        std::function<void()> _release;
    };

    struct CapturedTextureRawImage
    {
        RHI::EPixelFormat _format = RHI::EPixelFormat::kUnknown;
        const u8 *_data = nullptr;
        u64 _data_size = 0u;
        u32 _width = 0u;
        u32 _height = 0u;
        u32 _row_pitch = 0u;
        u32 _depth = 1u;
        u64 _slice_pitch = 0u;
        bool _is_volume = false;
    };

    struct CapturedTextureByteEstimate
    {
        u64 _readback_bytes = 0u;
        u64 _cpu_image_bytes = 0u;
        // Logical RGBA32F upload size, a budget estimate; not physical allocation/aliasing telemetry.
        u64 _gpu_preview_bytes = 0u;
        u32 _output_width = 0u;
        u32 _output_height = 0u;
        u32 _output_depth = 1u;
        // Volume CPU total includes one immutable current plane plus its retained RGBA32F Texture2D upload backing, besides all retained voxels.
        // Per maximum-plane pixel: float 16+16 bytes, integer 32+16 bytes (including the exact integer sidecar).
        u64 _cpu_plane_bytes = 0u;
    };

    class AILU_API CapturedTextureImage final
    {
    public:
        // Complete capture transport contract. Raw CPU conversion below also accepts packed depth/stencil for existing offline callers.
        static bool SupportsFormat(RHI::EPixelFormat format);
        static bool SupportsVolumeFormat(RHI::EPixelFormat format);
        // Zero maximum on either axis leaves that axis unconstrained; zero/zero preserves the complete selected mip.
        static bool CalculateBytes(RHI::EPixelFormat format, u32 width, u32 height, u32 max_width, u32 max_height,
            CapturedTextureByteEstimate &estimate, String &error);
        // XY bounds never resample/drop Z. GPU payload is the largest XYZ plane; no 3D GPU upload is requested.
        static bool CalculateVolumeBytes(RHI::EPixelFormat format, u32 width, u32 height, u32 depth, u32 max_width, u32 max_height,
            CapturedTextureByteEstimate &estimate, String &error);
        // Caller reserves separate budgets first. Raw packed depth/stencil is decoded here but is not advertised by SupportsFormat.
        static bool Convert(const CapturedTextureRawImage &source, u32 max_width, u32 max_height,
            Ref<const CapturedTexturePixels> &pixels, String &error);
        // Coordinates address retained output pixels; source coordinates identify the exact nearest-center sample used by thumbnails.
        static bool PickPixel(const CapturedTexturePixels &pixels, u32 x, u32 y, CapturedTexturePixelValue &value, String &error);
        static bool PickVoxel(const CapturedTexturePixels &pixels, u32 x, u32 y, u32 z, CapturedTexturePixelValue &value, String &error);
        // Axis X is (Y,Z), Y is (X,Z), Z is (X,Y). Index uses retained volume coordinates; picks recover original source XYZ.
        static bool ExtractPlane(const CapturedTexturePixels &volume, ECapturedTexturePlaneAxis axis, u32 index,
            Ref<const CapturedTexturePixels> &plane, String &error);
        static const char *StatusName(ECapturedTextureStatus status);
    };
}
