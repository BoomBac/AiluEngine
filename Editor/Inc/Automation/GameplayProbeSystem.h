#pragma once
#ifndef __GAMEPLAY_PROBE_SYSTEM_H__
#define __GAMEPLAY_PROBE_SYSTEM_H__

#include "Scene/Entity.h"

namespace Ailu
{
    class GameplayRunSession;

    namespace ECS
    {
        // M3 deterministic fixture: moves an entity tagged "GameplayProbe" from
        // HarnessMove/HarnessJump actions and records score/jump events.
        class GameplayProbeSystem final : public System
        {
            DECLARE_SYSTEM(GameplayProbeSystem)
        public:
            void Update(Register &r, f32 delta_time) final;
            ESystemPhase GetPhase() const final { return ESystemPhase::kPrePhysics; }
            Ref<System> Clone() final;

            GameplayRunSession *_session = nullptr;

        private:
            f32 _velocity_y = 0.0f;
            f32 _next_score = 1.0f;
            u32 _score = 0u;
        };
    }// namespace ECS
}// namespace Ailu

#endif// !__GAMEPLAY_PROBE_SYSTEM_H__
