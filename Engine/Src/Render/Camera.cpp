#include <atomic>
#include "Render/Camera.h"
#include "Render/GraphicsContext.h"
#include "Render/Gizmo.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Framework/Common/SystemInfo.h"
#include "pch.h"

namespace Ailu::Render
{
    namespace
    {
        const String kSensorWidthMm = "_sensor_width_mm";
        const String kSensorHeightMm = "_sensor_height_mm";
        const String kFocalLengthMm = "_focal_length_mm";
        const String kApertureFNumber = "_aperture_f_number";
        const String kShutterSeconds = "_shutter_seconds";
        const String kIso = "_iso";
        const String kFocusDistanceM = "_focus_distance_m";
        const String kExposureCompensationEv = "_exposure_compensation_ev";
        const String kLensProjectionMode = "_lens_projection_mode";
        const String kExposureMode = "_exposure_mode";

        constexpr f32 kMinimumSensorSizeMm = 0.1f;
        constexpr f32 kMaximumSensorSizeMm = 1000.0f;
        constexpr f32 kMinimumFocalLengthMm = 0.1f;
        constexpr f32 kMaximumFocalLengthMm = 10000.0f;
        constexpr f32 kMinimumFNumber = 0.1f;
        constexpr f32 kMaximumFNumber = 128.0f;
        constexpr f32 kMinimumShutterSeconds = 1.0e-6f;
        constexpr f32 kMaximumShutterSeconds = 3600.0f;
        constexpr f32 kMinimumIso = 1.0f;
        constexpr f32 kMaximumIso = 1000000.0f;
        constexpr f32 kMinimumFocusDistanceM = 0.001f;
        constexpr f32 kMaximumFocusDistanceM = 1000000.0f;
        constexpr f32 kMinimumFovDegrees = 0.01f;
        constexpr f32 kMaximumFovDegrees = 179.0f;
        constexpr f32 kMinimumExposureCompensationEv = -20.0f;
        constexpr f32 kMaximumExposureCompensationEv = 20.0f;

        f32 ClampFinite(f32 value, f32 fallback, f32 minimum, f32 maximum)
        {
            return std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
        }
    }

    void PhysicalCameraSettings::Serialize(FArchive &archive)
    {
        SerializerWrapper<f32>::Serialize(&_sensor_width_mm, archive, &kSensorWidthMm);
        SerializerWrapper<f32>::Serialize(&_sensor_height_mm, archive, &kSensorHeightMm);
        SerializerWrapper<f32>::Serialize(&_focal_length_mm, archive, &kFocalLengthMm);
        SerializerWrapper<f32>::Serialize(&_aperture_f_number, archive, &kApertureFNumber);
        SerializerWrapper<f32>::Serialize(&_shutter_seconds, archive, &kShutterSeconds);
        SerializerWrapper<f32>::Serialize(&_iso, archive, &kIso);
        SerializerWrapper<f32>::Serialize(&_focus_distance_m, archive, &kFocusDistanceM);
        SerializerWrapper<f32>::Serialize(&_exposure_compensation_ev, archive, &kExposureCompensationEv);
        u8 lens_projection_mode = static_cast<u8>(_lens_projection_mode);
        u8 exposure_mode = static_cast<u8>(_exposure_mode);
        SerializerWrapper<u8>::Serialize(&lens_projection_mode, archive, &kLensProjectionMode);
        SerializerWrapper<u8>::Serialize(&exposure_mode, archive, &kExposureMode);
    }

    void PhysicalCameraSettings::Deserialize(FArchive &archive)
    {
        SerializerWrapper<f32>::Deserialize(&_sensor_width_mm, archive, &kSensorWidthMm);
        SerializerWrapper<f32>::Deserialize(&_sensor_height_mm, archive, &kSensorHeightMm);
        SerializerWrapper<f32>::Deserialize(&_focal_length_mm, archive, &kFocalLengthMm);
        SerializerWrapper<f32>::Deserialize(&_aperture_f_number, archive, &kApertureFNumber);
        SerializerWrapper<f32>::Deserialize(&_shutter_seconds, archive, &kShutterSeconds);
        SerializerWrapper<f32>::Deserialize(&_iso, archive, &kIso);
        SerializerWrapper<f32>::Deserialize(&_focus_distance_m, archive, &kFocusDistanceM);
        SerializerWrapper<f32>::Deserialize(&_exposure_compensation_ev, archive, &kExposureCompensationEv);
        u8 lens_projection_mode = static_cast<u8>(_lens_projection_mode);
        u8 exposure_mode = static_cast<u8>(_exposure_mode);
        SerializerWrapper<u8>::Deserialize(&lens_projection_mode, archive, &kLensProjectionMode);
        SerializerWrapper<u8>::Deserialize(&exposure_mode, archive, &kExposureMode);
        _lens_projection_mode = static_cast<ELensProjectionMode>(lens_projection_mode);
        _exposure_mode = static_cast<EExposureMode>(exposure_mode);
        Sanitize();
    }

    void PhysicalCameraSettings::Sanitize()
    {
        _sensor_width_mm = ClampFinite(_sensor_width_mm, 36.0f, kMinimumSensorSizeMm, kMaximumSensorSizeMm);
        _sensor_height_mm = ClampFinite(_sensor_height_mm, 24.0f, kMinimumSensorSizeMm, kMaximumSensorSizeMm);
        _focal_length_mm = ClampFinite(_focal_length_mm, 50.0f, kMinimumFocalLengthMm, kMaximumFocalLengthMm);
        _aperture_f_number = ClampFinite(_aperture_f_number, 4.0f, kMinimumFNumber, kMaximumFNumber);
        _shutter_seconds = ClampFinite(_shutter_seconds, 1.0f / 60.0f, kMinimumShutterSeconds,
                                       kMaximumShutterSeconds);
        _iso = ClampFinite(_iso, 100.0f, kMinimumIso, kMaximumIso);
        _focus_distance_m = ClampFinite(_focus_distance_m, 10.0f, kMinimumFocusDistanceM,
                                        kMaximumFocusDistanceM);
        _exposure_compensation_ev = ClampFinite(_exposure_compensation_ev, 0.0f, kMinimumExposureCompensationEv,
                                                kMaximumExposureCompensationEv);
        if (static_cast<u8>(_lens_projection_mode) > static_cast<u8>(ELensProjectionMode::kPhysicalFocalLength))
            _lens_projection_mode = ELensProjectionMode::kLegacyFov;
        if (static_cast<u8>(_exposure_mode) > static_cast<u8>(EExposureMode::kAutoISO))
            _exposure_mode = EExposureMode::kLegacyManual;
    }

    f32 Camera::ComputeVerticalFov(f32 sensor_height_mm, f32 focal_length_mm)
    {
        const f32 sensor_height = ClampFinite(sensor_height_mm, 24.0f, kMinimumSensorSizeMm, kMaximumSensorSizeMm);
        const f32 focal_length = ClampFinite(focal_length_mm, 50.0f, kMinimumFocalLengthMm, kMaximumFocalLengthMm);
        const f32 fov_degrees = 2.0f * std::atan(sensor_height / (2.0f * focal_length)) * Math::kRadToDeg;
        return std::clamp(fov_degrees, kMinimumFovDegrees, kMaximumFovDegrees);
    }

    f32 Camera::ComputeFocalLength(f32 sensor_height_mm, f32 vertical_fov_degrees)
    {
        const f32 sensor_height = ClampFinite(sensor_height_mm, 24.0f, kMinimumSensorSizeMm, kMaximumSensorSizeMm);
        const f32 fov_degrees = ClampFinite(vertical_fov_degrees, 60.0f, kMinimumFovDegrees, kMaximumFovDegrees);
        const f32 focal_length = sensor_height / (2.0f * std::tan(fov_degrees * Math::kDegToRad * 0.5f));
        return std::clamp(focal_length, kMinimumFocalLengthMm, kMaximumFocalLengthMm);
    }

    const String &CameraTypeToString(ECameraType type)
    {
        static const String kOrthographic = "kOrthographic";
        static const String kPerspective = "kPerspective";
        switch (type)
        {
            case ECameraType::kOrthographic:
                return kOrthographic;
            case ECameraType::kPerspective:
                return kPerspective;
            default:
                return kPerspective;
        }
    }

    ECameraType CameraTypeFromString(const String &str)
    {
        if (str == "kOrthographic")
            return ECameraType::kOrthographic;
        return ECameraType::kPerspective;
    }

    struct HaltonSequence
    {
        int count;
        int index;
        std::vector<float> arrX;
        std::vector<float> arrY;

        u64 frameCount;
        HaltonSequence() = default;
        HaltonSequence(int count) : count(count), index(0), arrX(count), arrY(count), frameCount(0)
        {
            for (int i = 0; i < count; ++i)
            {
                arrX[i] = get(i, 2);
            }

            for (int i = 0; i < count; ++i)
            {
                arrY[i] = get(i, 3);
            }
        }

        float get(int index, int base_)
        {
            float fraction = 1.0f;
            float result = 0.0f;

            while (index > 0)
            {
                fraction /= base_;
                result += fraction * (index % base_);
                index /= base_;
            }

            return result;
        }

        void Get(float &x, float &y)
        {
            if (++index == count) index = 1;
            x = arrX[index];
            y = arrY[index];
        }
        void Get(f32 &x, f32 &y,u64 seed)
        {
            seed = seed % count;
            x = arrX[seed];
            y = arrY[seed];
        }
    };

    HaltonSequence g_halton_seq(1024);

    Camera *Camera::GetDefaultCamera()
    {
        static Camera cam(16.0F / 9.0F);
        cam.Position(Vector3f::kZero);
        cam.Rotation(Quaternion());
        cam.SetLens(1.57f, 16.f / 9.f, 0.01f, 5000.f);
        Camera::sCurrent = &cam;
        return &cam;
    }

    void Camera::DrawGizmo(const Camera *p_camera, Color c)
    {
        // 绘制立方体的边框
        Gizmo::DrawLine(p_camera->_near_top_left, p_camera->_near_top_right, c);
        Gizmo::DrawLine(p_camera->_near_top_right, p_camera->_near_bottom_right, c);
        Gizmo::DrawLine(p_camera->_near_bottom_right, p_camera->_near_bottom_left, c);
        Gizmo::DrawLine(p_camera->_near_bottom_left, p_camera->_near_top_left, c);

        Gizmo::DrawLine(p_camera->_far_top_left, p_camera->_far_top_right, c);
        Gizmo::DrawLine(p_camera->_far_top_right, p_camera->_far_bottom_right, c);
        Gizmo::DrawLine(p_camera->_far_bottom_right, p_camera->_far_bottom_left, c);
        Gizmo::DrawLine(p_camera->_far_bottom_left, p_camera->_far_top_left, c);

        // 绘制连接立方体的线
        Gizmo::DrawLine(p_camera->_near_top_left, p_camera->_far_top_left, c);
        Gizmo::DrawLine(p_camera->_near_top_right, p_camera->_far_top_right, c);
        Gizmo::DrawLine(p_camera->_near_bottom_right, p_camera->_far_bottom_right, c);
        Gizmo::DrawLine(p_camera->_near_bottom_left, p_camera->_far_bottom_left, c);
        Gizmo::DrawLine(p_camera->_near_bottom_left, p_camera->_far_bottom_left, c);

        auto& vf = p_camera->_vf;
        for (int i = 0; i < 6; i++)
        {
        	auto& p = vf._planes[i];
	    	Vector3f start = p_camera->Position();
        	Gizmo::DrawLine(p._point, p._point + p._normal,Color(1.0f,0.0f,1.0f,1.0f));
        }
    }

    static Vector3f calculateCenter(Vector3f p1, Vector3f p2, Vector3f p3, Vector3f p4)
    {
        return (p1 + p2 + p3 + p4) * 0.25f;
    }
    Matrix4x4f Camera::GetDefaultOrthogonalViewProj(f32 w, f32 h, f32 near, f32 far)
    {
        Matrix4x4f view, proj;
        f32 aspect = w / h;
        f32 half_width = w * 0.5f, half_height = h * 0.5f;
        BuildViewMatrixLookToLH(view, Vector3f(0.f, 0.f, -50.f), Vector3f::kForward, Vector3f::kUp);
        BuildOrthographicMatrix(proj, -half_width, half_width, half_height, -half_height, 1.f, 200.f);
        return view * proj;
    }

    AABB Camera::GetBoundingAABB(const Camera &eye_cam, f32 start, f32 end)
    {
        end = end <= 0.0f ? 1.0f : end;
        f32 end_len = end / eye_cam.Far(), start_len = start / eye_cam.Far();
        //end_len = std::min<f32>(end_len, 1.0);
        start_len = std::clamp(start_len, 0.0f, end_len);
        Vector3f vf_dir[4];
        vf_dir[0] = eye_cam._far_bottom_left - eye_cam._position;
        vf_dir[1] = eye_cam._far_bottom_right - eye_cam._position;
        vf_dir[2] = eye_cam._far_top_left - eye_cam._position;
        vf_dir[3] = eye_cam._far_top_right - eye_cam._position;
        Vector<Vector3f> p(8);
        p[0] = eye_cam._position + (vf_dir[0]) * end_len;
        p[1] = eye_cam._position + (vf_dir[1]) * end_len;
        p[2] = eye_cam._position + (vf_dir[2]) * end_len;
        p[3] = eye_cam._position + (vf_dir[3]) * end_len;
        f32 box_width = end - start;
        p[4] = p[0] - eye_cam._forward * box_width;
        p[5] = p[1] - eye_cam._forward * box_width;
        p[6] = p[2] - eye_cam._forward * box_width;
        p[7] = p[3] - eye_cam._forward * box_width;//根据阴影距离平行于摄像机屏幕裁切出一个立方体，摄像机局部轴对齐包围盒
        auto vmax = AABB::MaxAABB(), vmin = AABB::MinAABB();
        for (int i = 0; i < 8; i++)
        {
            vmax = Max(vmax, p[i]);
            vmin = Min(vmin, p[i]);
        }
        return AABB(vmin, vmax);
    }

    Camera *Camera::sCurrent = nullptr;
    Camera *Camera::sMain = nullptr;
    Camera *Camera::sScene = nullptr;
    Camera *Camera::sSelected = nullptr;

    u64 Camera::NextRuntimeId()
    {
        static std::atomic<u64> s_next{1u};
        return s_next.fetch_add(1u, std::memory_order_relaxed);
    }

    Camera::Camera() : Camera(16.0F / 9.0F)
    {
    }

    Camera::Camera(float aspect, float near_clip, float far_clip, ECameraType camera_type) : _aspect(aspect), _near_clip(near_clip), _far_clip(far_clip), _camera_type(camera_type), _fov_h(60.0f),
                                                                                                          _forward(Vector3f::kForward), _right(Vector3f::kRight), _up(Vector3f::kUp)
    {
        MarkDirty();
        RecalculateMatrix();
    }

    Camera::Camera(const Camera &source) : Object(source.Name())
    {
        CopyCameraState(source);
    }

    Camera &Camera::operator=(const Camera &source)
    {
        if (this != &source)
        {
            CopyCameraState(source);
            _runtime_identity = source._runtime_identity;
        }
        return *this;
    }

    void Camera::CopyCameraState(const Camera &source)
    {
        Name(source.Name());
        _sr_status_reason = source._sr_status_reason;
        _camera_type = source._camera_type;
        _aspect = source._aspect;
        _near_clip = source._near_clip;
        _far_clip = source._far_clip;
        _position = source._position;
        _rotation = source._rotation;
        _forward = source._forward;
        _right = source._right;
        _up = source._up;
        _fov_h = source._fov_h;
        _physical_camera_settings = source._physical_camera_settings;
        _size = source._size;
        _layer_mask = source._layer_mask;
        _is_scene_camera = source._is_scene_camera;
        _is_render_sky_box = source._is_render_sky_box;
        _postprocess_enabled = source._postprocess_enabled;
        _is_gen_voxel = source._is_gen_voxel;
        _is_enable = source._is_enable;
        _anti_aliasing = source._anti_aliasing;
        _jitter_scale = source._jitter_scale;
        _local_forward = source._local_forward;
        _local_up = source._local_up;
        _projection_offset = source._projection_offset;
        _reverse_projection_x = source._reverse_projection_x;
        _lock_aspect = source._lock_aspect;
        _render_scale = source._render_scale;
        _last_texture_mip_bias = source._last_texture_mip_bias;
        _has_texture_mip_bias = source._has_texture_mip_bias;
        _auto_texture_mip_bias = source._auto_texture_mip_bias;
        _super_resolution_mode = source._super_resolution_mode;
        _super_resolution_quality = source._super_resolution_quality;
        _resolved_temporal_mode = source._resolved_temporal_mode;
        _resolved_render_size = source._resolved_render_size;
        _dlss_available = source._dlss_available;
        _fsr_available = source._fsr_available;
        _upsampling_filter = source._upsampling_filter;
        _is_custom_vp = source._is_custom_vp;
        _has_previous_vp_update_frame = source._has_previous_vp_update_frame;
        _temporal_history_reset_pending = source._temporal_history_reset_pending;
        _temporal_history_reset_revision = source._temporal_history_reset_revision;
        _vf = source._vf;
        _is_dirty = source._is_dirty;
        _view_matrix = source._view_matrix;
        _proj_matrix = source._proj_matrix;
        _proj_matrix_no_jitter = source._proj_matrix_no_jitter;
        _no_jitter_view_proj_matrix = source._no_jitter_view_proj_matrix;
        _jittered_view_proj_matrix = source._jittered_view_proj_matrix;
        _prev_view_proj_matrix = source._prev_view_proj_matrix;
        _last_rendered_view_proj_matrix = source._last_rendered_view_proj_matrix;
        _zbuffer_params = source._zbuffer_params;
        _proj_params = source._proj_params;
        _near_top_left = source._near_top_left;
        _near_top_right = source._near_top_right;
        _near_bottom_left = source._near_bottom_left;
        _near_bottom_right = source._near_bottom_right;
        _far_top_left = source._far_top_left;
        _far_top_right = source._far_top_right;
        _far_bottom_left = source._far_bottom_left;
        _far_bottom_right = source._far_bottom_right;
        _render_far_top_left = source._render_far_top_left;
        _render_far_top_right = source._render_far_top_right;
        _render_far_bottom_left = source._render_far_bottom_left;
        _render_far_bottom_right = source._render_far_bottom_right;
        _jitter = source._jitter;
        _pixel_width = source._pixel_width;
        _prev_vp_matrix_update_frame = source._prev_vp_matrix_update_frame;
        _temporal_debug_frames_remaining = source._temporal_debug_frames_remaining;
        _pixel_height = source._pixel_height;
        _renderer = source._renderer;
        _target_texture = source._target_texture;
    }

    void Camera::RecalculateMatrix(bool force)
    {
        if (!force && !_is_dirty)
            return;
        _is_custom_vp = false;
        _forward = Normalize(_rotation * _local_forward);
        _up = Normalize(_rotation * _local_up);
        _right = CrossProduct(_up, _forward);
        RebuildCameraMatrices();
    }

    void Camera::PhysicalSettings(const PhysicalCameraSettings &settings)
    {
        const EExposureMode previous_exposure_mode = _physical_camera_settings._exposure_mode;
        _physical_camera_settings = settings;
        _physical_camera_settings.Sanitize();
        if (previous_exposure_mode != _physical_camera_settings._exposure_mode)
            MarkTemporalHistoryReset();
        if (_camera_type == ECameraType::kPerspective &&
            _physical_camera_settings._lens_projection_mode == ELensProjectionMode::kPhysicalFocalLength)
        {
            const f32 fov_degrees = ComputeVerticalFov(_physical_camera_settings._sensor_height_mm,
                                                       _physical_camera_settings._focal_length_mm);
            if (_fov_h != fov_degrees)
            {
                _fov_h = fov_degrees;
                MarkDirty();
                MarkTemporalHistoryReset();
            }
        }
    }

    void Camera::LensProjectionMode(ELensProjectionMode value)
    {
        PhysicalCameraSettings settings = _physical_camera_settings;
        settings._lens_projection_mode = value;
        PhysicalSettings(settings);
    }

    void Camera::ExposureMode(EExposureMode value)
    {
        PhysicalCameraSettings settings = _physical_camera_settings;
        settings._exposure_mode = value;
        PhysicalSettings(settings);
    }

    void Camera::SetFocalLengthMm(f32 value)
    {
        PhysicalCameraSettings settings = _physical_camera_settings;
        settings._focal_length_mm = value;
        PhysicalSettings(settings);
    }

    f32 Camera::ComputeEv100() const
    {
        PhysicalCameraSettings settings = _physical_camera_settings;
        settings.Sanitize();
        return std::log2((settings._aperture_f_number * settings._aperture_f_number / settings._shutter_seconds) *
                         (100.0f / settings._iso));
    }

    f32 Camera::ComputeExposureMultiplier() const
    {
        if (_physical_camera_settings._exposure_mode == EExposureMode::kLegacyManual)
            return 1.0f;
        constexpr f32 kGrayPointCalibration = 1.44f;
        return kGrayPointCalibration * std::exp2(-ComputeEv100() +
                                                  _physical_camera_settings._exposure_compensation_ev);
    }

    void Camera::SetVerticalFov(f32 value)
    {
        const f32 fov_degrees = ClampFinite(value, 60.0f, kMinimumFovDegrees, kMaximumFovDegrees);
        if (_physical_camera_settings._lens_projection_mode == ELensProjectionMode::kPhysicalFocalLength)
        {
            PhysicalCameraSettings settings = _physical_camera_settings;
            settings._focal_length_mm = ComputeFocalLength(settings._sensor_height_mm, fov_degrees);
            PhysicalSettings(settings);
            return;
        }
        if (_fov_h == fov_degrees)
            return;
        _fov_h = fov_degrees;
        MarkDirty();
        MarkTemporalHistoryReset();
    }

    f32 Camera::GetAutoTextureMipBias() const
    {
        if (!_auto_texture_mip_bias || !IsTemporalUpscalingActive()) return 0.0f;
        const auto render_size = RenderSize();
        const auto output_size = OutputSize();
        if (output_size.x == 0u || render_size.x == 0u) return 0.0f;
        const f32 ratio = static_cast<f32>(render_size.x) / static_cast<f32>(output_size.x);
        return std::log2(ratio) + (IsFsrSRActive() ? -1.0f : 0.0f);
    }

    void Camera::PrepareRenderFrame(u64 frame_index, f32 manual_texture_mip_bias)
    {
        const f32 mip_bias = std::clamp(manual_texture_mip_bias + GetAutoTextureMipBias(), -16.0f, 15.99f);
        if (_has_texture_mip_bias && _last_texture_mip_bias != mip_bias) MarkTemporalHistoryReset();
        _last_texture_mip_bias = mip_bias;
        _has_texture_mip_bias = true;
        if (!_has_previous_vp_update_frame || frame_index != _prev_vp_matrix_update_frame)
        {
            _prev_view_proj_matrix = !_has_previous_vp_update_frame || _temporal_history_reset_pending
                                        ? _no_jitter_view_proj_matrix : _last_rendered_view_proj_matrix;
            _last_rendered_view_proj_matrix = _no_jitter_view_proj_matrix;
            _prev_vp_matrix_update_frame = frame_index;
            _has_previous_vp_update_frame = true;
            _temporal_history_reset_pending = false;
        }
        RefreshRenderMatrices();
    }

    void Camera::RebuildCameraMatrices()
    {
        if (_camera_type == ECameraType::kPerspective)
            BuildPerspectiveFovLHMatrix(_proj_matrix_no_jitter, _fov_h * k2Radius, _aspect, _near_clip, _far_clip);
        else
        {
            float left = -_size * 0.5f;
            float right = _size * 0.5f;
            float top = (_size * 0.5f) / _aspect;
            float bottom = -(_size * 0.5f) / _aspect;
            BuildOrthographicMatrix(_proj_matrix_no_jitter, left, right, top, bottom,_near_clip, _far_clip);
        }
        if (_reverse_projection_x) _proj_matrix_no_jitter[0][0] = -_proj_matrix_no_jitter[0][0];
        const u32 offset_row = _camera_type == ECameraType::kPerspective ? 2u : 3u;
        _proj_matrix_no_jitter[offset_row][0] += _projection_offset.x;
        _proj_matrix_no_jitter[offset_row][1] += _projection_offset.y;
        BuildViewMatrixLookToLH(_view_matrix, _position, _forward, _up);
        _no_jitter_view_proj_matrix = _view_matrix * _proj_matrix_no_jitter;
        RefreshRenderMatrices();
        CalculateCullingFrustum();
    }

    void Camera::RefreshRenderMatrices()
    {
        if (_is_custom_vp)
            return;
        _proj_matrix = _proj_matrix_no_jitter;
        _jitter = Vector4f::kZero;
        if ((_anti_aliasing == EAntiAliasing::kTAA && ResolvedTemporalMode() == EResolvedTemporalMode::kTAA) ||
            IsTemporalUpscalingActive())
        {
            // Matrix refreshes outside production keep the last explicitly prepared jitter sequence.
            ProcessJitter(_prev_vp_matrix_update_frame);
        }
        _jittered_view_proj_matrix = _view_matrix * _proj_matrix;
        CalculateRenderRayCorners();
    }

    void Camera::SetLens(float fovy, float aspect, float nz, float fz)
    {
        const bool projection_range_changed = _aspect != aspect || _near_clip != nz || _far_clip != fz;
        SetVerticalFov(fovy);
        _aspect = aspect;
        _near_clip = nz;
        _far_clip = fz;
        if (projection_range_changed)
        {
            MarkDirty();
            MarkTemporalHistoryReset();
        }
    }

    Vector3f Camera::ScreenToWorld(const Vector2f &screen_pos, f32 depth) const
    {
        Vector2f vp_size((f32) _pixel_width, (f32) _pixel_height);
        // NDC 坐标 [-1,1]
        float ndc_x = 2.0f * screen_pos.x / vp_size.x - 1.0f;
        float ndc_y = 1.0f - 2.0f * screen_pos.y / vp_size.y;
        Matrix4x4f inv_view = MatrixInverse(_view_matrix);

        if (_camera_type == ECameraType::kOrthographic && (_reverse_projection_x || _projection_offset != Vector2f::kZero))
        {
            if (depth == 0.0f) return Normalize(_forward);
            const auto inv_proj = MatrixInverse(_proj_matrix_no_jitter);
            Vector4f local = TransformVector(inv_proj, Vector4f(ndc_x, ndc_y, kZNear, 1.0f));
            local /= local.w;
            local.z = depth;
            return TransformCoord(inv_view, local.xyz);
        }
        if (_camera_type == ECameraType::kOrthographic)
        {
            //--------------------------------------------
            // 正交相机
            //--------------------------------------------
            // 计算视口范围（由相机参数定义）
            f32 ortho_width = _size;
            f32 ortho_height = _size / _aspect;
            float left = -ortho_width * 0.5f;
            float right = ortho_width * 0.5f;
            float bottom = -ortho_height * 0.5f;
            float top = ortho_height * 0.5f;

            // 映射到相机局部空间
            float x = left + (right - left) * (ndc_x * 0.5f + 0.5f);
            float y = bottom + (top - bottom) * (ndc_y * 0.5f + 0.5f);
            float z = -depth;

            // 相机空间 → 世界空间
            Vector3f local_point(x, y, z);
            Vector3f world_point = TransformCoord(inv_view, local_point);

            if (depth == 0.0f)
            {
                // depth=0 → 返回朝向世界的射线方向（即相机 -Z 方向）
                Vector3f dir = TransformNormal(inv_view, Vector3f(0, 0, -1));
                return Normalize(dir);
            }
            else
            {
                return world_point;
            }
        }
        else
        {
            //--------------------------------------------
            // 透视相机
            //--------------------------------------------
            Matrix4x4f inv_proj = MatrixInverse(_proj_matrix_no_jitter);

            // 在投影空间中从 NDC 转到相机空间
            Vector4f clip_pos(ndc_x, ndc_y, 1.0f, 1.0f);
            Vector4f cam_pos = TransformVector(inv_proj, clip_pos);
            cam_pos /= cam_pos.w;

            // 相机空间方向
            Vector3f ray_dir(cam_pos.x, cam_pos.y, cam_pos.z);
            ray_dir = Normalize(ray_dir);

            // 转换到世界空间
            ray_dir = TransformNormal(inv_view, ray_dir);
            ray_dir = Normalize(ray_dir);
            if (depth == 0.0f)
            {
                return ray_dir;// 单位长度方向
            }
            else
            {
                // 从相机位置出发，沿着 ray_dir 方向前进 depth
                Vector3f cam_world_pos = TransformCoord(inv_view,Vector3f(0, 0, 0));
                return cam_world_pos + ray_dir * (_near_clip + Lerp(_near_clip, _far_clip, depth));
            }
        }
    }

    Vector2f Camera::WorldToScreen(const Vector3f &world_pos) const
    {
        // 屏幕像素大小
        Vector2f vp_size((f32) _pixel_width, (f32) _pixel_height);

        // 世界空间 → 视图空间
        Vector4f view_pos = TransformVector(_view_matrix, Vector4f(world_pos, 1.0f));

        // -----------------------------------------------------
        // 正交相机
        // -----------------------------------------------------
        if (_camera_type == ECameraType::kOrthographic && (_reverse_projection_x || _projection_offset != Vector2f::kZero))
        {
            Vector4f clip_pos = TransformVector(_proj_matrix_no_jitter, view_pos);
            clip_pos /= clip_pos.w;
            return Vector2f((clip_pos.x * 0.5f + 0.5f) * vp_size.x, (0.5f - clip_pos.y * 0.5f) * vp_size.y);
        }
        if (_camera_type == ECameraType::kOrthographic)
        {
            // 构造正交投影参数
            f32 ortho_width = _size;
            f32 ortho_height = _size / _aspect;
            float left = -ortho_width * 0.5f;
            float right = ortho_width * 0.5f;
            float bottom = -ortho_height * 0.5f;
            float top = ortho_height * 0.5f;

            // 相机空间 → NDC
            float ndc_x = (view_pos.x - left) / (right - left) * 2.0f - 1.0f;
            float ndc_y = (view_pos.y - bottom) / (top - bottom) * 2.0f - 1.0f;
            float ndc_z = -view_pos.z;// 深度符号方向保持一致

            // NDC → 屏幕坐标
            float screen_x = (ndc_x * 0.5f + 0.5f) * vp_size.x;
            float screen_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * vp_size.y;

            return Vector2f(screen_x, screen_y);
        }
        // -----------------------------------------------------
        // 透视相机
        // -----------------------------------------------------
        else
        {
            // 相机空间 → 裁剪空间
            Vector4f clip_pos = TransformVector(_proj_matrix_no_jitter, view_pos);

            // 透视除法 → NDC
            if (clip_pos.w != 0.0f)
                clip_pos /= clip_pos.w;

            float ndc_x = clip_pos.x;
            float ndc_y = clip_pos.y;
            float ndc_z = clip_pos.z;// 可用于 depth 输出

            // NDC → 屏幕像素坐标
            float screen_x = (ndc_x * 0.5f + 0.5f) * vp_size.x;
            float screen_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * vp_size.y;

            return Vector2f(screen_x, screen_y);
        }
    }


    void Camera::LookTo(const Vector3f &direction, const Vector3f &up)
    {
        _is_custom_vp = false;
        _forward = direction;
        _right = CrossProduct(up, _forward);
        _up = CrossProduct(_forward, _right);
        _forward = Normalize(_forward);
        _right = Normalize(_right);
        _up = Normalize(_up);
        RebuildCameraMatrices();
    }

    bool Camera::IsInFrustum(const Vector3f &pos)
    {
        return true;
    }

    void Camera::SetRenderer(Renderer *r)
    {
        _renderer = r;
        //_target_texture = g_pRenderTexturePool->Get(r->GetRenderingData()._camera_color_target_handle);
    }


    bool Camera::IsInFrustum(const AABB &bounds) const
    {
        return ViewFrustum::Conatin(_vf, bounds);
    }

    void Camera::SetViewAndProj(const Matrix4x4f &view, const Matrix4x4f &proj)
    {
        _is_custom_vp = true;
        _view_matrix = view;
        _proj_matrix_no_jitter = proj;
        _proj_matrix = proj;
        _jitter = Vector4f::kZero;
        _no_jitter_view_proj_matrix = view * proj;
        _jittered_view_proj_matrix = _no_jitter_view_proj_matrix;
        CalculateCullingFrustum();
        CalculateRenderRayCorners();
    }
    void Camera::CalculateCullingFrustum()
    {
        Matrix4x4f ivp = MatrixInverse(_no_jitter_view_proj_matrix);
        Vector4f temp = TransformVector(ivp,Vector4f(-1.0,-1.0,kZNear,1.0));
        _near_bottom_left = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(1.0, -1.0, kZNear, 1.0));
        _near_bottom_right = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(-1.0, 1.0, kZNear, 1.0));
        _near_top_left = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(1.0, 1.0, kZNear, 1.0));
        _near_top_right = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(-1.0, -1.0, kZFar, 1.0));
        _far_bottom_left = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(1.0, -1.0, kZFar, 1.0));
        _far_bottom_right = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(-1.0, 1.0, kZFar, 1.0));
        _far_top_left = temp.xyz / temp.w;
        temp = TransformVector(ivp, Vector4f(1.0, 1.0, kZFar, 1.0));
        _far_top_right = temp.xyz / temp.w;

        // 计算各个平面的中心位置
        Vector3f nearPlaneCenter = calculateCenter(_near_top_left, _near_top_right, _near_bottom_left, _near_bottom_right);
        Vector3f farPlaneCenter = calculateCenter(_far_top_left, _far_top_right, _far_bottom_left, _far_bottom_right);
        Vector3f leftPlaneCenter = calculateCenter(_near_top_left, _far_top_left, _near_bottom_left, _far_bottom_left);
        Vector3f rightPlaneCenter = calculateCenter(_near_top_right, _far_top_right, _near_bottom_right, _far_bottom_right);
        Vector3f topPlaneCenter = calculateCenter(_near_top_left, _far_top_left, _near_top_right, _far_top_right);
        Vector3f bottomPlaneCenter = calculateCenter(_near_bottom_left, _far_bottom_left, _near_bottom_right, _far_bottom_right);
        _vf._planes[0]._normal = CrossProduct(_near_top_left - _near_bottom_left, _near_bottom_right - _near_bottom_left);
        _vf._planes[1]._normal = -_vf._planes[0]._normal;
        _vf._planes[2]._normal = CrossProduct(_far_top_left - _near_top_left, _near_top_right - _near_top_left);             //top
        _vf._planes[3]._normal = -CrossProduct(_far_bottom_left - _near_bottom_left, _near_bottom_right - _near_bottom_left);//bottom
        _vf._planes[4]._normal = CrossProduct(_far_bottom_left - _near_bottom_left, _near_top_left - _near_bottom_left);     //left
        _vf._planes[5]._normal = -CrossProduct(_far_bottom_right - _near_bottom_right, _near_top_right - _near_bottom_right);//right
        _vf._planes[0]._point = nearPlaneCenter;
        _vf._planes[1]._point = farPlaneCenter;
        _vf._planes[2]._point = topPlaneCenter;
        _vf._planes[3]._point = bottomPlaneCenter;
        _vf._planes[4]._point = leftPlaneCenter;
        _vf._planes[5]._point = rightPlaneCenter;
        for (int i = 0; i < 6; ++i)
        {
            // Projection reflections reverse corner winding; keep all planes pointing away from the interior.
            const Vector3f interior = (nearPlaneCenter + farPlaneCenter) * 0.5f;
            if (DotProduct(_vf._planes[i]._normal, interior - _vf._planes[i]._point) > 0.0f)
                _vf._planes[i]._normal = -_vf._planes[i]._normal;
            _vf._planes[i]._normal = Normalize(_vf._planes[i]._normal);
            _vf._planes[i]._distance = -DotProduct(_vf._planes[i]._normal, _vf._planes[i]._point);
        }
        // _vf._planes[0]._distance = -DotProduct(_vf._planes[0]._normal, _near_top_left);
        // _vf._planes[1]._distance = -DotProduct(_vf._planes[1]._normal, _far_top_left);
        // _vf._planes[2]._distance = -DotProduct(_vf._planes[2]._normal, _far_top_left);
        // _vf._planes[3]._distance = -DotProduct(_vf._planes[3]._normal, _near_bottom_left);
        // _vf._planes[4]._distance = -DotProduct(_vf._planes[4]._normal, _far_bottom_left);
        // _vf._planes[5]._distance = -DotProduct(_vf._planes[5]._normal, _far_bottom_right);
    }

    void Camera::CalculateRenderRayCorners()
    {
        Matrix4x4f inverse_view_proj = MatrixInverse(_jittered_view_proj_matrix);
        Vector4f corner = TransformVector(inverse_view_proj, Vector4f(-1.0f, 1.0f, kZFar, 1.0f));
        _render_far_top_left = corner.xyz / corner.w;
        corner = TransformVector(inverse_view_proj, Vector4f(1.0f, 1.0f, kZFar, 1.0f));
        _render_far_top_right = corner.xyz / corner.w;
        corner = TransformVector(inverse_view_proj, Vector4f(-1.0f, -1.0f, kZFar, 1.0f));
        _render_far_bottom_left = corner.xyz / corner.w;
        corner = TransformVector(inverse_view_proj, Vector4f(1.0f, -1.0f, kZFar, 1.0f));
        _render_far_bottom_right = corner.xyz / corner.w;
    }
    Ref<Camera> Camera::CreateRenderSnapshot(u64 runtime_id) const
    {
        auto snapshot = MakeRef<Camera>(*this);
        // Authoring copies receive a new identity; a render snapshot represents the same logical view.
        snapshot->_runtime_identity._value = runtime_id != 0u ? runtime_id : RuntimeId();
        snapshot->_temporal_debug_frames_remaining = ConsumeTemporalDebugFrame() ? 1u : 0u;
        return snapshot;
    }

    Ref<Camera> Camera::CreateCubemapRenderSnapshot(ECubemapFace face) const
    {
        static const Vector3f kDirections[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        static const Vector3f kUps[] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
        const u32 face_index = static_cast<u32>(face) - 1u;
        AL_ASSERT(face_index < 6u);
        auto snapshot = CreateRenderSnapshot();
        snapshot->_runtime_identity._value = MakeRenderViewId(0u, RuntimeId(), ERenderPurpose::kCamera, face_index + 1u);
        snapshot->Name(std::format("CubemapFace{}", face_index));
        snapshot->_is_scene_camera = false;
        snapshot->_postprocess_enabled = false;
        snapshot->_anti_aliasing = EAntiAliasing::kNone;
        snapshot->SuperResolutionMode(ESuperResolutionMode::kOff);
        snapshot->RenderScale(1.0f);
        snapshot->Type(ECameraType::kPerspective);
        snapshot->ProjectionOffset(Vector2f::kZero);
        snapshot->ReverseProjectionX(false);
        snapshot->SetLens(90.0f, 1.0f, Near(), Far());
        snapshot->LookTo(kDirections[face_index], kUps[face_index]);
        return snapshot;
    }

    void Camera::CalculateZBUfferAndProjParams(const Camera &cam, Vector4f &zb, Vector4f &proj_params)
    {
        f32 f = cam.Far(), n = cam.Near();
        u32 pixel_width = cam.OutputSize().x, pixel_height = cam.OutputSize().y;
        proj_params = Vector4f(1.0f,n,f,1.f / f);
        if (SystemInfo::kReverseZ)
        zb = Vector4f(-1.f + f/n,1.f,(-1.f + f/n) / f,1 / f);
        else
        {
            zb = Vector4f(1.f - f/n,f/n,0.f,0.f);
            zb.zw = {zb.x / f,zb.y / f};
        }
    }
    Archive &operator<<(Archive &ar, const Camera &c)
    {
        ar.IncreaseIndent();
        ar << ar.GetIndent() << "_type:" << CameraTypeToString(c._camera_type) << std::endl;
        ar << ar.GetIndent() << "_aspect:" << c.Aspect() << std::endl;
        ar << ar.GetIndent() << "_far:" << c.Far() << std::endl;
        ar << ar.GetIndent() << "_near:" << c.Near() << std::endl;
        ar << ar.GetIndent() << "_fovh:" << c.FovH() << std::endl;
        ar << ar.GetIndent() << "_size:" << c.Size() << std::endl;
        const PhysicalCameraSettings &settings = c.PhysicalSettings();
        ar << ar.GetIndent() << "_physical_camera_version:1" << std::endl;
        ar << ar.GetIndent() << "_physical_camera_settings:" << settings._sensor_width_mm << ','
           << settings._sensor_height_mm << ',' << settings._focal_length_mm << ',' << settings._aperture_f_number
           << ',' << settings._shutter_seconds << ',' << settings._iso << ',' << settings._focus_distance_m << ','
           << settings._exposure_compensation_ev << ',' << static_cast<u32>(settings._lens_projection_mode) << ','
           << static_cast<u32>(settings._exposure_mode) << std::endl;
        ar.DecreaseIndent();
        return ar;
    }
    Archive &operator>>(Archive &ar, Camera &c)
    {
        String buf;
        ar >> buf;
        AL_ASSERT(su::BeginWith(buf, "_type"));
        c._camera_type = CameraTypeFromString(su::Split(buf, ":")[1]);
        ar >> buf;
        c._aspect = std::stof(su::Split(buf, ":")[1]);
        ar >> buf;
        c._far_clip = std::stof(su::Split(buf, ":")[1]);
        ar >> buf;
        c._near_clip = std::stof(su::Split(buf, ":")[1]);
        ar >> buf;
        c._fov_h = std::stof(su::Split(buf, ":")[1]);
        ar >> buf;
        c._size = std::stof(su::Split(buf, ":")[1]);
        std::istream &stream = ar.GetIStream();
        const std::streampos optional_section_position = stream.tellg();
        if (stream >> buf && su::BeginWith(buf, "_physical_camera_version"))
        {
            const u32 version = static_cast<u32>(std::stoul(su::Split(buf, ":")[1]));
            if (version == 1u && stream >> buf && su::BeginWith(buf, "_physical_camera_settings"))
            {
                const Vector<String> values = su::Split(su::Split(buf, ":")[1], ",");
                if (values.size() == 10u)
                {
                    PhysicalCameraSettings settings;
                    settings._sensor_width_mm = std::stof(values[0]);
                    settings._sensor_height_mm = std::stof(values[1]);
                    settings._focal_length_mm = std::stof(values[2]);
                    settings._aperture_f_number = std::stof(values[3]);
                    settings._shutter_seconds = std::stof(values[4]);
                    settings._iso = std::stof(values[5]);
                    settings._focus_distance_m = std::stof(values[6]);
                    settings._exposure_compensation_ev = std::stof(values[7]);
                    settings._lens_projection_mode = static_cast<ELensProjectionMode>(std::stoul(values[8]));
                    settings._exposure_mode = static_cast<EExposureMode>(std::stoul(values[9]));
                    c.PhysicalSettings(settings);
                }
            }
            else if (version != 1u && optional_section_position != std::streampos(-1))
            {
                stream.clear();
                stream.seekg(optional_section_position);
            }
        }
        else if (optional_section_position != std::streampos(-1))
        {
            stream.clear();
            stream.seekg(optional_section_position);
        }
        return ar;
    }
    void Camera::SetPixelSize(u16 w, u16 h)
    {
        _pixel_width = w;
        _pixel_height = h;
        f32 new_aspect = (f32) w / (f32) h;
        if (!_lock_aspect && new_aspect != _aspect)
        {
            _aspect = new_aspect;
            MarkDirty();
            RecalculateMatrix();
        }
    }
    void Camera::GetCornerInWorld(Vector3f &lt, Vector3f &lb, Vector3f &rt, Vector3f &rb) const
    {
        // lt = Normalize(_far_top_left - _near_top_left);
        // lb = Normalize(_far_bottom_left - _near_bottom_left);
        // rt = Normalize(_far_top_right - _near_top_right);
        // rb = Normalize(_far_bottom_right - _near_bottom_right);
        lt = _render_far_top_left;
        lb = _render_far_bottom_left;
        rt = _render_far_top_right;
        rb = _render_far_bottom_right;
    }
    void Camera::ProcessJitter(u64 frame_index)
    {
        f32 offset_x, offset_y;
        g_halton_seq.Get(offset_x, offset_y, frame_index);
        if (_camera_type == ECameraType::kOrthographic)
        {
            const Vector2D<u32> render_size = RenderSize();
            _jitter.x = (offset_x * 2.0f - 1.0f) / static_cast<f32>(render_size.x) * _jitter_scale;
            _jitter.y = (offset_y * 2.0f - 1.0f) / static_cast<f32>(render_size.y) * _jitter_scale;
            _proj_matrix[3][0] += _jitter.x;
            _proj_matrix[3][1] += _jitter.y;
        }
        else
        {
            const Vector2D<u32> render_size = RenderSize();
            _jitter.x = (offset_x * 2 - 1) / static_cast<f32>(render_size.x) * _jitter_scale;
            _jitter.y = (offset_y * 2 - 1) / static_cast<f32>(render_size.y) * _jitter_scale;
            _proj_matrix[2][0] += _jitter.x;
            _proj_matrix[2][1] += _jitter.y;
        }
        _jitter.z = _jitter.x * 0.5f;
        _jitter.w = -_jitter.y * 0.5f;
    }
}// namespace Ailu
