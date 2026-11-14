#include "Render/Features/SurfelTemporalState.h"
#include <iostream>
#include <limits>

int main()
{
    using Ailu::Render::SurfelTemporalState;
    int failures = 0;
    auto check = [&](bool value, const char *message) { if (!value) { ++failures; std::cerr << message << '\n'; } };
    for (const unsigned hz : {30u, 60u, 120u})
    {
        SurfelTemporalState time;
        time.Advance(0, 10.0f);
        check(time.Tick() == 0u, "first frame must not catch up");
        for (unsigned frame = 1; frame <= hz * 10u; ++frame)
        {
            check(time.Advance(frame, 1.0f / hz), "new frame");
            const auto before = time.Tick();
            check(!time.Advance(frame, 1.0f / hz) && time.Tick() == before, "second camera advanced time");
        }
        check(std::abs(static_cast<double>(time.Tick()) / 4096.0 - 10.0) <= 1.0 / 4096.0, "wall-time integration drift");
        auto previous = time.Tick();
        time.Advance(hz * 10u + 4u, 10.0f);
        check(time.Tick() == previous, "skipped frames must not catch up");
        time.Advance(hz * 10u + 5u, 10.0f);
        check(time.Tick() - previous == 1024u, "large dt clamp");
        previous = time.Tick();
        time.Advance(hz * 10u + 6u, std::numeric_limits<float>::quiet_NaN());
        time.Advance(hz * 10u + 7u, -1.0f);
        time.Advance(hz * 10u + 8u, 0.0f);
        check(time.Tick() == previous, "invalid or paused dt advanced time");
    }
    SurfelTemporalState wrap;
    wrap._frame = 10u;
    wrap._ticks = 4294967296.0 - 100.0;
    const auto before = wrap.Tick();
    wrap.Advance(11u, 0.25f);
    check(wrap.Tick() - before == 1024u, "unsigned elapsed time across wrap");
    std::cout << "SurfelTemporalSmoke failures=" << failures << '\n';
    return failures ? 1 : 0;
}
