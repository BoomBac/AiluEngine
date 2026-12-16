#include "Automation/GameplayProbeSystem.h"

#include "Gameplay/GameplayRunSession.h"
#include "Framework/Common/Application.h"
#include "Input/InputSystem.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <format>

namespace Ailu
{
    namespace ECS
    {
        namespace
        {
            constexpr f32 kMoveSpeed = 6.0f;
            constexpr f32 kGravity = 20.0f;
            constexpr f32 kJumpSpeed = 8.0f;
        }// namespace

        void GameplayProbeSystem::Update(ECS::Register &r, f32 delta_time)
        {
            if (Application::Instance() == nullptr || Application::Get().GetInputSystemPtr() == nullptr ||
                delta_time <= 0.0f)
                return;
            InputSystem &input = Application::Get().GetInputSystem();
            const InputAction *move = input.FindAction("HarnessMove");
            const InputAction *jump = input.FindAction("HarnessJump");
            const f32 axis = move != nullptr ? move->GetValue().AsAxis1D() : 0.0f;
            const bool jump_pressed = jump != nullptr && jump->WasPerformedThisFrame();
            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();

            u32 index = 0u;
            for (auto &tag : r.View<ECS::TagComponent>())
            {
                const ECS::Entity entity = r.GetEntity<ECS::TagComponent>(index++);
                if (tag._tag != "GameplayProbe")
                    continue;
                ECS::TransformComponent *transform = r.GetComponent<ECS::TransformComponent>(entity);
                if (transform == nullptr)
                    continue;

                Vector3f position = transform->GetLocalPosition();
                position.x += axis * kMoveSpeed * delta_time;
                _velocity_y -= kGravity * delta_time;
                if (jump_pressed && position.y <= 0.001f)
                {
                    _velocity_y = kJumpSpeed;
                    if (_session != nullptr)
                    {
                        const Guid *guid = scene != nullptr ? scene->FindEntityGuid(entity) : nullptr;
                        _session->RecordEvent("jump", guid != nullptr ? guid->ToString() : String{}, {},
                                              position);
                    }
                }
                position.y = std::max(0.0f, position.y + _velocity_y * delta_time);
                if (position.y <= 0.0f)
                    _velocity_y = 0.0f;
                transform->SetLocalPosition(position);

                if (position.x >= _next_score)
                {
                    ++_score;
                    _next_score += 1.0f;
                    if (_session != nullptr)
                    {
                        const Guid *guid = scene != nullptr ? scene->FindEntityGuid(entity) : nullptr;
                        _session->RecordEvent("score", guid != nullptr ? guid->ToString() : String{}, {},
                                              position, Vector2f::kZero, std::format("{}", _score));
                    }
                }
            }
        }

        Ref<ECS::System> GameplayProbeSystem::Clone()
        {
            auto copy = MakeRef<GameplayProbeSystem>();
            copy->_session = _session;
            copy->_velocity_y = _velocity_y;
            copy->_next_score = _next_score;
            copy->_score = _score;
            return copy;
        }
    }// namespace ECS
}// namespace Ailu
