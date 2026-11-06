#pragma once
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <vector>

namespace Ailu::Editor
{
    // Owned by EditorMain; Observe runs only on its serialized main-thread frame boundary.
    class BenchmarkFrameCapture
    {
    public:
        BenchmarkFrameCapture(u32 warmup, u32 samples) : _warmup(warmup), _count(warmup + samples) { _frames.reserve(_count); }
        bool Observe(u64 frame_id, u32 draws, u32 scene_draws, u32 width, u32 height)
        {
            const auto now = std::chrono::steady_clock::now();
            if (_started && _frames.size() < _count)
            {
                _sequence_valid &= frame_id == _previous_frame + 1u;
                _frames.push_back({_previous_frame, std::chrono::duration<double, std::milli>(now - _previous_time).count(),
                                   draws, scene_draws, width, height});
            }
            _started = true;
            _previous_time = now;
            _previous_frame = frame_id;
            return _frames.size() == _count;
        }
        bool Write(const std::filesystem::path &path) const
        {
            if (!_sequence_valid || _frames.size() != _count) return false;
            std::ofstream output(path);
            output << std::setprecision(12) << "frame_id,warmup,cpu_frame_wall_ms,draws,scene_draws,render_width,render_height\n";
            for (size_t index = 0; index < _frames.size(); ++index)
            {
                const auto &frame = _frames[index];
                output << frame._frame_id << ',' << (index < _warmup) << ',' << frame._wall_ms << ',' << frame._draws << ','
                       << frame._scene_draws << ',' << frame._width << ',' << frame._height << '\n';
            }
            return output.good();
        }
    private:
        struct Frame
        {
            u64 _frame_id;
            double _wall_ms;
            u32 _draws, _scene_draws, _width, _height;
        };
        u32 _warmup, _count;
        bool _started = false, _sequence_valid = true;
        u64 _previous_frame = 0u;
        std::chrono::steady_clock::time_point _previous_time;
        std::vector<Frame> _frames;
    };
}
