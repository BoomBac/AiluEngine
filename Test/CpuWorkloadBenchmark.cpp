#include "Framework/Common/Log.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Common/TimeMgr.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/TransformSystem.h"
#include "Render/RenderGraph/RenderGraph.h"
#include <Windows.h>
#include <Psapi.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;
namespace
{
    using Clock = std::chrono::steady_clock;
    using Stamp = Clock::time_point;
    constexpr u32 kBatchSize = 256;
    volatile u64 s_regression_sink = 0;
    struct Options
    {
        std::string _case, _output;
        u32 _size = 1000, _seed = 17, _warmup = 120, _samples = 120, _workers = 4;
        u32 _regression_rounds = 0;
        bool _statistics = true;
    };
    struct Row
    {
        double _work_ms = 0, _construct_ms = 0, _build_ms = 0, _compile_ms = 0, _schedule_ms = 0, _wait_ms = 0;
        u64 _checksum = 0, _completed = 0, _dirty = 0, _passes = 0, _edges = 0, _resources = 0, _versions = 0, _usages = 0;
    };
    struct Services
    {
        Services() { LogMgr::Init(); TimeMgr::Init(); TimeMgr::Get().Initialize(); }
        ~Services() { TimeMgr::Shutdown(); LogMgr::Shutdown(); }
    };
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    double Milliseconds(Stamp begin, Stamp end) { return std::chrono::duration<double, std::milli>(end - begin).count(); }
    Stamp Mark(bool enabled) { return enabled ? Clock::now() : Stamp{}; }
    double Elapsed(bool enabled, Stamp begin) { return enabled ? Milliseconds(begin, Clock::now()) : 0; }
    __declspec(noinline) u64 Payload(u64 input, u32 rounds)
    {
        for (u32 i = 0; i < rounds; ++i)
        {
            input ^= input >> 12;
            input ^= input << 25;
            input ^= input >> 27;
            input *= 2685821657736338717ull;
        }
        return input;
    }
    Vector3f Position(u32 index, u32 seed, u32 phase)
    {
        return {float((index + seed) % 17 + phase), float((index * 3 + seed) % 13), float((index * 7 + seed) % 11)};
    }
    class TransformFixture
    {
    public:
        explicit TransformFixture(const Options &options) : _options(options), _hierarchy(options._case == "transform.hierarchy")
        {
            _register.RegisterComponent<ECS::TransformComponent>();
            _register.RegisterComponent<ECS::CHierarchy>();
            ECS::Signature signature;
            signature.set(_register.GetComponentTypeID<ECS::TransformComponent>());
            _system = _register.RegisterSystem<ECS::TransformSystem>(signature);
            _entities.reserve(options._size);
            for (u32 i = 0; i < options._size; ++i)
            {
                const auto entity = _register.Create();
                _entities.push_back(entity);
                _register.AddComponent<ECS::TransformComponent>(entity).SetLocalPosition(Position(i, options._seed, 0));
                _register.AddComponent<ECS::CHierarchy>(entity);
            }
            // This test owns a bare Register, with no Scene hierarchy/revisions to bypass.
            if (_hierarchy)
            {
                Require(options._size % 10 == 0, "hierarchy needs complete ten-entity groups");
                for (u32 i = 0; i < options._size; i += 10)
                {
                    auto *parent = _register.GetComponent<ECS::CHierarchy>(_entities[i]);
                    parent->_first_child = _entities[i + 1];
                    parent->_last_child = _entities[i + 9];
                    parent->_children_num = 9;
                    for (u32 j = 1; j < 10; ++j)
                    {
                        auto *child = _register.GetComponent<ECS::CHierarchy>(_entities[i + j]);
                        child->_parent = _entities[i];
                        child->_prev_sibling = j == 1 ? ECS::kInvalidEntity : _entities[i + j - 1];
                        child->_next_sibling = j == 9 ? ECS::kInvalidEntity : _entities[i + j + 1];
                    }
                }
                _register.TouchHierarchy();
            }
            _system->Update(_register, 0); // Initial order/matrices are setup cost, outside steady update.
            _initial_version = _register.GetComponent<ECS::TransformComponent>(_entities[0])->_world_version;
        }
        void Prepare(u32 iteration)
        {
            _phase = iteration % 2 + 1;
            const u32 stride = _hierarchy ? 10 : 1;
            for (u32 i = 0; i < _options._size; i += stride)
                Require(_register.GetComponent<ECS::TransformComponent>(_entities[i])->SetLocalPosition(Position(i, _options._seed, _phase)),
                        "dirty edit must change input");
        }
        void Work() { _system->Update(_register, 0); }
        void Validate(Row &row, u32 iteration)
        {
            Require(_register.EntityNum() == _options._size, "entity count mismatch");
            for (u32 i = 0; i < _options._size; ++i)
            {
                const auto *transform = _register.GetComponent<ECS::TransformComponent>(_entities[i]);
                const bool child = _hierarchy && i % 10 != 0;
                auto expected = Position(i, _options._seed, child ? 0 : _phase);
                if (child) expected += Position(i - i % 10, _options._seed, _phase);
                // Translation-only oracle: scalar addition/identity, no production matrix multiplication/Combine.
                for (u32 r = 0; r < 4; ++r)
                    for (u32 c = 0; c < 4; ++c)
                    {
                        const float value = r == 3 && c < 3 ? expected[c] : float(r == c);
                        Require(transform->_world_matrix[r][c] == value, "world matrix oracle mismatch");
                    }
                Require(transform->_position == expected, "world position oracle mismatch");
                Require(transform->_world_version == _initial_version + iteration + 1, "descendant did not update exactly once");
                Require(!transform->_world_dirty && !transform->_local_dirty, "dirty flags not consumed");
                row._checksum += u64(expected.x) * 3 + u64(expected.y) * 5 + u64(expected.z) * 7;
            }
            row._completed = _options._size;
            row._dirty = _options._size / (_hierarchy ? 10 : 1);
        }
    private:
        Options _options;
        bool _hierarchy;
        ECS::Register _register;
        ECS::TransformSystem *_system = nullptr;
        Vector<ECS::Entity> _entities;
        u64 _initial_version = 0;
        u32 _phase = 0;
    };
    class JobFixture
    {
    public:
        explicit JobFixture(const Options &options) : _options(options), _output(options._size), _expected(options._size), _visits(options._size)
        {
            _parallel = options._case.find("parallel") != std::string::npos;
            _rounds = options._case.find("medium") != std::string::npos ? 256 : 16;
            if (_parallel) _jobs = std::make_unique<JobSystem>(options._workers);
            _handles.reserve(kBatchSize);
        }
        void Prepare(u32 iteration)
        {
            _iteration = iteration;
            _completed.store(0);
            std::fill(_output.begin(), _output.end(), 0);
            for (u32 i = 0; i < _options._size; ++i)
            {
                _visits[i].store(0);
                // An independent scalar implementation is used by the Python audit as well.
                _expected[i] = Payload(Input(i), _rounds);
            }
        }
        void Work(Row &row)
        {
            if (!_parallel)
            {
                for (u32 i = 0; i < _options._size; ++i) RunTask(i);
                return;
            }
            // The production pool is bounded to4096. Fixed256-task batches preserve all10000 tasks without overflow.
            for (u32 begin = 0; begin < _options._size; begin += kBatchSize)
            {
                _handles.clear();
                const auto schedule_begin = Mark(_options._statistics);
                for (u32 i = begin; i < std::min(begin + kBatchSize, _options._size); ++i)
                    _handles.push_back(_jobs->Dispatch([this, i]() { RunTask(i); }));
                row._schedule_ms += Elapsed(_options._statistics, schedule_begin);
                const auto wait_begin = Mark(_options._statistics);
                for (const auto &handle : _handles)
                {
                    _jobs->Wait(handle);
                    handle.Get();
                }
                _jobs->Wait(); // Also finish pool bookkeeping before buffers/the fixture may be reused/destroyed.
                row._wait_ms += Elapsed(_options._statistics, wait_begin);
            }
        }
        void Validate(Row &row)
        {
            Require(_completed.load() == _options._size, "lost/duplicate job count");
            for (u32 i = 0; i < _options._size; ++i)
            {
                Require(_visits[i].load() == 1 && _output[i] == _expected[i], "job output/visit mismatch");
                row._checksum += _output[i];
            }
            row._completed = _completed.load();
        }
    private:
        u64 Input(u32 index) const { return u64(_options._seed) + 1 + index + u64(_iteration) * _options._size; }
        void RunTask(u32 index)
        {
            _output[index] = Payload(Input(index), _rounds);
            _visits[index].fetch_add(1, std::memory_order_relaxed);
            _completed.fetch_add(1, std::memory_order_relaxed);
        }
        Options _options;
        bool _parallel = false;
        u32 _rounds = 0, _iteration = 0;
        std::unique_ptr<JobSystem> _jobs;
        std::vector<u64> _output, _expected;
        std::vector<std::atomic<u32>> _visits;
        std::atomic<u32> _completed{0};
        std::vector<WaitHandle> _handles;
    };
    void GraphWork(const Options &options, Row &row)
    {
        Vector<RDG::RGHandle> handles(options._size);
        Vector<String> names(options._size);
        for (u32 i = 0; i < options._size; ++i) names[i] = "cpu-buffer-" + std::to_string(i);
        const auto work_begin = Mark(options._statistics);
        const auto construct_begin = Mark(options._statistics);
        RDG::RenderGraph graph;
        row._construct_ms = Elapsed(options._statistics, construct_begin);
        const auto build_begin = Mark(options._statistics);
        BufferDesc buffer;
        buffer._size = 64;
        buffer._element_num = 16;
        buffer._element_size = 4;
        buffer._target = EGPUBufferTarget::kStructured;
        for (u32 i = 0; i < options._size; ++i) handles[i] = graph.CreateResource(buffer, names[i]);
        const u32 fan_in = options._case == "graph.fanin8" ? 8 : 1;
        RDG::PassDesc pass;
        pass._type = RDG::EPassType::kCompute;
        for (u32 i = 0; i < options._size; ++i)
            graph.AddPass(names[i], pass, [&, i](RDG::RenderGraphBuilder &builder)
            {
                for (u32 j = i > fan_in ? i - fan_in : 0; j < i; ++j) builder.Read(handles[j], EResourceUsage::kReadSRV);
                handles[i] = builder.Write(handles[i], EResourceUsage::kWriteUAV);
            }, {}); // Compile-only: never Execute, allocate a physical resource, or submit.
        row._build_ms = Elapsed(options._statistics, build_begin);
        const auto compile_begin = Mark(options._statistics);
        const bool compiled = graph.Compile();
        row._compile_ms = Elapsed(options._statistics, compile_begin);
        row._work_ms = Elapsed(options._statistics, work_begin);
        Require(compiled, "graph compile failed");
        const auto stats = graph.GetCompileStats();
        u32 expected_edges = 0;
        for (u32 i = 0; i < options._size; ++i) expected_edges += std::min(i, fan_in);
        Require(stats._pass_count == options._size && stats._compiled_pass_count == options._size, "compiled pass count mismatch");
        Require(stats._resource_count == options._size && stats._resource_version_count == 2 * options._size, "resource/version mismatch");
        Require(stats._dependency_edge_count == expected_edges && stats._usage_count == options._size + expected_edges, "edge/usage mismatch");
        for (u32 i = 0; i < options._size; ++i)
        {
            Require(handles[i]._version == 1 && graph.GetBuffer(names[i]) == handles[i], "graph output version mismatch");
            Require(graph.Resolve<GPUBuffer>(handles[i]) == nullptr, "compile unexpectedly allocated GPU resource");
        }
        row._passes = stats._compiled_pass_count;
        row._resources = stats._resource_count;
        row._versions = stats._resource_version_count;
        row._edges = stats._dependency_edge_count;
        row._usages = stats._usage_count;
        row._completed = options._size;
        row._checksum = row._passes * 3 + row._resources * 5 + row._versions * 7 + row._edges * 11 + row._usages * 13;
        graph.EndFrame();
    }
    Options Parse(int argc, char **argv)
    {
        Options options;
        for (int i = 1; i < argc; ++i)
        {
            const std::string key = argv[i];
            if (key == "--no-statistics") { options._statistics = false; continue; }
            Require(i + 1 < argc, "missing option value");
            const std::string value = argv[++i];
            if (key == "--case") options._case = value;
            else if (key == "--output") options._output = value;
            else
            {
                const auto number = std::stoul(value);
                Require(number <= std::numeric_limits<u32>::max(), "numeric option out of bounds");
                if (key == "--size") options._size = u32(number);
                else if (key == "--seed") options._seed = u32(number);
                else if (key == "--warmup") options._warmup = u32(number);
                else if (key == "--samples") options._samples = u32(number);
                else if (key == "--workers") options._workers = u32(number);
                else if (key == "--regression-rounds") options._regression_rounds = u32(number);
                else throw std::runtime_error("unknown option");
            }
        }
        const std::vector<std::string> cases = {"transform.flat", "transform.hierarchy", "jobs.serial.short", "jobs.serial.medium",
                                               "jobs.parallel.short", "jobs.parallel.medium", "graph.chain", "graph.fanin8", "empty"};
        Require(std::find(cases.begin(), cases.end(), options._case) != cases.end(), "unknown CPU case");
        Require(!options._output.empty() && options._size > 0 && options._size <= 100000 && options._warmup > 0 && options._samples > 0,
                "invalid output/count");
        Require(options._warmup <= 10000 && options._samples <= 10000 && options._workers >= 1 && options._workers <= 32, "invalid run size");
        Require(options._regression_rounds <= 1000000, "regression injection out of bounds");
        Require(options._regression_rounds == 0 || (options._statistics && !options._case.starts_with("graph.")),
                "regression injection requires a timed non-graph workload");
        return options;
    }
}
int main(int argc, char **argv)
{
    try
    {
        const auto options = Parse(argc, argv);
        const auto output = std::filesystem::absolute(options._output);
        std::filesystem::create_directories(output);
        Require(!std::filesystem::exists(output / "cpu-raw.csv"), "refuse to overwrite raw evidence");
        std::filesystem::current_path(output); // Native log output remains task-local, even on failure.
        Services services;
        DWORD_PTR process_mask = 0, system_mask = 0;
        Require(GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask), "affinity query failed");
        const auto setup_begin = Clock::now();
        std::unique_ptr<TransformFixture> transforms;
        std::unique_ptr<JobFixture> jobs;
        if (options._case.starts_with("transform.")) transforms = std::make_unique<TransformFixture>(options);
        if (options._case.starts_with("jobs.")) jobs = std::make_unique<JobFixture>(options);
        const auto setup_ms = Milliseconds(setup_begin, Clock::now());
        std::vector<Row> rows(options._warmup + options._samples);
        auto stage_begin = Clock::now();
        double warmup_loop_ms = 0;
        for (u32 i = 0; i < rows.size(); ++i)
        {
            if (i == options._warmup)
            {
                warmup_loop_ms = Milliseconds(stage_begin, Clock::now());
                stage_begin = Clock::now();
            }
            auto &row = rows[i];
            if (transforms) transforms->Prepare(i);
            if (jobs) jobs->Prepare(i);
            if (options._case.starts_with("graph."))
            {
                // Graph construct/build/compile have their own exact clocks; oracle/teardown stay outside those scopes.
                GraphWork(options, row);
            }
            else
            {
                const auto work_begin = Mark(options._statistics);
                if (transforms) transforms->Work();
                else if (jobs) jobs->Work(row);
                else { std::atomic_signal_fence(std::memory_order_seq_cst); row._completed = 1; row._checksum = i + options._seed + 1; }
                // Test-only fault injection: add verified non-elidable CPU work inside the measured span.
                if (options._regression_rounds) s_regression_sink = Payload(i + options._seed, options._regression_rounds);
                row._work_ms = Elapsed(options._statistics, work_begin);
            }
            if (transforms) transforms->Validate(row, i);
            if (jobs) jobs->Validate(row);
        }
        const auto sample_loop_ms = Milliseconds(stage_begin, Clock::now());
        DWORD_PTR final_process_mask = 0, final_system_mask = 0;
        Require(GetProcessAffinityMask(GetCurrentProcess(), &final_process_mask, &final_system_mask) &&
                    final_process_mask == process_mask && final_system_mask == system_mask, "affinity changed during workload");
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)), "memory query failed");
        std::ofstream csv(output / "cpu-raw.csv");
        csv << "iteration_id,stage,work_ms,construct_ms,build_ms,compile_ms,schedule_ms,wait_ms,checksum,completed,dirty,"
               "passes,edges,resources,versions,usages\n";
        csv << std::setprecision(12);
        for (u32 i = 0; i < rows.size(); ++i)
        {
            const auto &row = rows[i];
            csv << i << ',' << (i < options._warmup ? "warmup" : "sample") << ',';
            if (options._statistics) csv << row._work_ms;
            const bool graph = options._case.starts_with("graph.");
            const bool parallel = options._case.starts_with("jobs.parallel.");
            for (double value : {row._construct_ms, row._build_ms, row._compile_ms})
            {
                csv << ',';
                if (options._statistics && graph) csv << value;
            }
            for (double value : {row._schedule_ms, row._wait_ms})
            {
                csv << ',';
                if (options._statistics && parallel) csv << value;
            }
            csv << ',' << row._checksum << ',' << row._completed << ',' << row._dirty << ',' << row._passes << ',' << row._edges
                << ',' << row._resources << ',' << row._versions << ',' << row._usages << '\n';
        }
        std::ofstream metadata(output / "cpu-native.json");
        metadata << std::setprecision(12) << "{\"status\":\"PASS\",\"case\":\"" << options._case << "\",\"size\":" << options._size
                 << ",\"seed\":" << options._seed << ",\"workers\":" << (options._case.starts_with("jobs.parallel.") ? options._workers : 0)
                 << ",\"statistics_enabled\":" << (options._statistics ? "true" : "false") << ",\"warmup\":" << options._warmup
                 << ",\"samples\":" << options._samples << ",\"setup_ms\":" << setup_ms << ",\"batch_size\":" << kBatchSize
                 << ",\"warmup_loop_wall_ms\":" << warmup_loop_ms << ",\"sample_loop_wall_ms\":" << sample_loop_ms
                 << ",\"process_affinity_mask\":" << process_mask << ",\"system_affinity_mask\":" << system_mask
                 << ",\"working_set_bytes\":" << memory.WorkingSetSize << ",\"private_commit_bytes\":" << memory.PrivateUsage
                 << ",\"transform_component_bytes\":" << sizeof(ECS::TransformComponent) << ",\"hierarchy_component_bytes\":" << sizeof(ECS::CHierarchy)
                 << ",\"regression_rounds\":" << options._regression_rounds << ",\"regression_checksum\":" << s_regression_sink
                 << ",\"gpu_initialized\":false,\"oracle\":\"all iterations, outside timed scopes\"}";
        Require(csv.good() && metadata.good(), "export failed");
        std::cout << "CPU benchmark PASS: " << options._case << " size=" << options._size << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "CPU benchmark FAIL: " << error.what() << '\n';
        return 1;
    }
}
