#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/TransformMath.h"
#include "Objects/JsonArchive.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>
#include <Windows.h>

using namespace Ailu;
using namespace Ailu::UI;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(f32 actual, f32 expected) { return std::abs(actual - expected) < 0.0001f; }
    bool Near(Vector2f actual, Vector2f expected) { return Near(actual.x, expected.x) && Near(actual.y, expected.y); }

    struct Fixture
    {
        Widget _widget;
        Ref<Canvas> _root = MakeRef<Canvas>();
        UIAnimationSystem _animations;

        Fixture()
        {
            _widget.SetSize({500.0f, 400.0f});
            _widget.SetUpdateMode(EWidgetUpdateMode::kOnDemand);
            _widget.AddToWidget(_root);
        }

        UIElement *AddElement()
        {
            auto *element = _root->AddChild<UIElement>();
            element->GetSlotAs<CanvasSlot>().Size({40.0f, 20.0f});
            return element;
        }

        void Update()
        {
            _widget.Update(0.0f);
            _root->ClearPaintDirtyRecursive();
            _widget.ClearPaintInvalidation(0u);
        }
    };

    void CheckInterpolation()
    {
        Fixture fixture;
        auto *element = fixture.AddElement();
        auto &animations = fixture._animations;
        const auto linear = animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(100.0f, -40.0f), 1.0f);
        animations.Tick(0.25f);
        Require(Near(element->GetAnimatedTranslationOffset(), {25.0f, -10.0f}), "linear quarter value");
        animations.Tick(0.0f);
        animations.Tick(-1.0f);
        animations.Tick(std::numeric_limits<f32>::quiet_NaN());
        animations.Tick(std::numeric_limits<f32>::infinity());
        Require(Near(element->GetAnimatedTranslationOffset(), {25.0f, -10.0f}), "invalid dt must not advance");
        animations.Tick(2.0f);
        Require(element->GetAnimatedTranslationOffset() == Vector2f(100.0f, -40.0f), "linear endpoint must be exact");
        Require(!animations.IsPlaying(linear) && animations.ActiveCount() == 0u, "completed instance must retire");

        element->ResetPresentation(EUIAnimProperty::kTranslationOffset);
        animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(80.0f, 40.0f), 1.0f, EUIEase::kOutCubic);
        animations.Tick(0.5f);
        Require(Near(element->GetAnimatedTranslationOffset(), {70.0f, 35.0f}), "out cubic midpoint");
        animations.Tick(0.5f);
        Require(element->GetAnimatedTranslationOffset() == Vector2f(80.0f, 40.0f), "out cubic endpoint must be exact");
        element->ResetPresentation(EUIAnimProperty::kRotationOffset);
        animations.To(element, EUIAnimProperty::kRotationOffset, 180.0f, 1.0f, EUIEase::kInQuad);
        animations.Tick(0.5f);
        Require(Near(element->GetAnimatedRotationOffset(), 45.0f), "in quad midpoint");
        animations.Tick(0.5f);
        element->ResetPresentation(EUIAnimProperty::kRotationOffset);
        animations.To(element, EUIAnimProperty::kRotationOffset, 100.0f, 1.0f, EUIEase::kInOutCubic);
        animations.Tick(0.25f);
        Require(Near(element->GetAnimatedRotationOffset(), 6.25f), "in out cubic first quarter");
        animations.Tick(0.5f);
        Require(Near(element->GetAnimatedRotationOffset(), 93.75f), "in out cubic last quarter");
        animations.Tick(0.25f);

        element->ResetPresentation(EUIAnimProperty::kRotationOffset);
        animations.To(element, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
        for (u32 frame_index = 0u; frame_index < 128u; ++frame_index)
            animations.Tick(1.0f / 128.0f);
        Require(element->GetAnimatedRotationOffset() == 90.0f && animations.ActiveCount() == 0u, "N frame exact endpoint");

        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const f32 infinity = std::numeric_limits<f32>::infinity();
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kRotationOffset, nan, 1.0f)), "reject NaN target");
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(infinity, 0.0f), 1.0f)),
                "reject infinite vector target");
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kRotationOffset, 10.0f, infinity)), "reject infinite duration");
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kRotationOffset, 10.0f, nan)), "reject NaN duration");
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kRotationOffset, Vector2f(10.0f), 1.0f)),
                "reject vector target for scalar property");
        Require(!animations.IsPlaying(animations.To(element, EUIAnimProperty::kTranslationOffset, 10.0f, 1.0f)),
                "reject scalar target for vector property");
        Require(!animations.IsPlaying(animations.To(nullptr, EUIAnimProperty::kRotationOffset, 10.0f, 1.0f)), "reject null target");
        UIElement unmounted;
        Require(!animations.IsPlaying(animations.To(&unmounted, EUIAnimProperty::kRotationOffset, 10.0f, 1.0f)), "reject unmounted target");
        Require(animations.ActiveCount() == 0u && element->GetAnimatedRotationOffset() == 90.0f, "invalid requests cannot mutate presentation");

        u32 callbacks = 0u;
        const auto immediate = animations.To(element, EUIAnimProperty::kRotationOffset, 15.0f, -1.0f, EUIEase::kLinear, [&] { ++callbacks; });
        Require(element->GetAnimatedRotationOffset() == 15.0f && !animations.IsPlaying(immediate) && callbacks == 0u,
                "negative duration writes endpoint and defers callback");
        animations.Tick(0.0f);
        Require(callbacks == 1u, "zero dt must deliver pending immediate callback");
        animations.Tick(1.0f);
        Require(callbacks == 1u, "immediate callback must run once");
        std::cout << "Interpolation, easing, finite input and zero duration PASS\n";
    }

    void CheckReplacementAndHandles()
    {
        Fixture fixture;
        auto *element = fixture.AddElement();
        auto &animations = fixture._animations;
        u32 callbacks = 0u;
        const auto old = animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(100.0f, 0.0f), 1.0f,
                                       EUIEase::kLinear, [&] { ++callbacks; });
        animations.Tick(0.4f);
        const auto replacement = animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(-60.0f, 0.0f), 1.0f);
        Require(Near(element->GetAnimatedTranslationOffset().x, 40.0f), "replacement must hold current presentation");
        Require(!animations.IsPlaying(old) && !animations.Cancel(old), "old generation must not cancel replacement");
        animations.Tick(0.5f);
        Require(Near(element->GetAnimatedTranslationOffset().x, -10.0f), "replacement must interpolate from 40 percent value");
        const auto scale = animations.To(element, EUIAnimProperty::kScaleMultiplier, Vector2f(3.0f, 5.0f), 1.0f);
        const auto rotation = animations.To(element, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
        Require(animations.ActiveCount() == 3u, "distinct properties must run in parallel");
        animations.Tick(0.25f);
        Require(Near(element->GetAnimatedScaleMultiplier(), {1.5f, 2.0f}) && Near(element->GetAnimatedRotationOffset(), 22.5f),
                "parallel property values");
        Require(animations.Cancel(replacement) && !animations.Cancel(replacement), "cancel must be idempotent");
        const Vector2f held = element->GetAnimatedTranslationOffset();
        animations.Tick(0.25f);
        Require(element->GetAnimatedTranslationOffset() == held && callbacks == 0u, "cancel holds current without callback");
        animations.CancelProperty(element, EUIAnimProperty::kScaleMultiplier);
        Require(!animations.IsPlaying(scale) && animations.IsPlaying(rotation), "cancel property must preserve independent property");
        animations.CancelAll(element);
        Require(animations.ActiveCount() == 0u, "cancel all must remove all target properties");

        std::vector<UIAnimationHandle> handles;
        for (u32 element_index = 0u; element_index < 1024u; ++element_index)
            handles.push_back(animations.To(fixture.AddElement(), EUIAnimProperty::kRotationOffset, 45.0f, 1.0f));
        for (const auto handle : handles)
            Require(animations.IsPlaying(handle), "container growth must preserve handle identity");
        animations.CancelWidget(&fixture._widget);
        Require(animations.ActiveCount() == 0u, "cancel widget must retire every owned target");
        Require(!animations.Cancel(handles.front()), "retired handle must remain invalid");
        std::cout << "40 percent replacement, parallel properties, generations and growth PASS\n";
    }

    void CheckCallbacksAndFrameGuard()
    {
        Fixture fixture;
        auto *first = fixture.AddElement();
        auto *second = fixture.AddElement();
        auto &animations = fixture._animations;
        UIAnimationHandle created;
        u32 callbacks = 0u;
        const auto completed = animations.To(first, EUIAnimProperty::kRotationOffset, 100.0f, 1.0f, EUIEase::kLinear, [&]
        {
            Require(animations.ActiveCount() == 0u, "completion callback runs after retirement");
            ++callbacks;
            created = animations.To(second, EUIAnimProperty::kRotationOffset, 80.0f, 1.0f);
            animations.Tick(0.5f);
        });
        Require(animations.Complete(completed) && !animations.Complete(completed) && !animations.IsPlaying(completed),
                "complete must invalidate handle once");
        Require(first->GetAnimatedRotationOffset() == 100.0f && callbacks == 0u, "complete writes endpoint before deferred callback");
        animations.Tick(0.5f);
        Require(callbacks == 1u && animations.IsPlaying(created) && second->GetAnimatedRotationOffset() == 0.0f,
                "callback-created animation cannot advance during dispatch or recursive tick");
        animations.TickFrame(42u, 0.25f);
        animations.TickFrame(42u, 0.25f);
        Require(Near(second->GetAnimatedRotationOffset(), 20.0f), "same frame may only tick once");
        animations.TickFrame(43u, 0.25f);
        Require(Near(second->GetAnimatedRotationOffset(), 40.0f), "next frame may advance");
        animations.Cancel(created);

        UIAnimationHandle pending;
        u32 nested_callbacks = 0u;
        animations.To(first, EUIAnimProperty::kRotationOffset, 1.0f, 0.0f, EUIEase::kLinear, [&]
        {
            ++nested_callbacks;
            Require(animations.Complete(pending), "callback may complete independent live animation");
        });
        pending = animations.To(second, EUIAnimProperty::kRotationOffset, 2.0f, 1.0f, EUIEase::kLinear, [&] { ++nested_callbacks; });
        animations.Tick(0.0f);
        Require(nested_callbacks == 1u, "callback-queued completion is deferred to next dispatch");
        animations.Tick(0.0f);
        Require(nested_callbacks == 2u, "callback complete must dispatch exactly once");
        animations.To(first, EUIAnimProperty::kRotationOffset, 3.0f, 0.0f, EUIEase::kLinear, [&] { ++callbacks; });
        animations.Clear();
        animations.Tick(0.0f);
        Require(callbacks == 1u && animations.ActiveCount() == 0u, "clear suppresses pending callbacks");
        std::cout << "Deferred callbacks, reentrance, complete, clear and frame guard PASS\n";
    }

    class SmokeScrollView final : public ScrollView
    {
    public:
        Vector4f ViewportRect() const { return GetScrollViewportRect(); }
    };

    void CheckPresentation()
    {
        Fixture fixture;
        auto *element = fixture.AddElement();
        element->Translate({100.0f, 40.0f});
        element->Scale({2.0f, 3.0f});
        element->Rotate(15.0f);
        fixture.Update();
        auto &animations = fixture._animations;
        animations.To(element, EUIAnimProperty::kTranslationOffset, Vector2f(10.0f, 20.0f), 1.0f);
        animations.To(element, EUIAnimProperty::kScaleMultiplier, Vector2f(1.5f, 2.0f), 1.0f);
        animations.To(element, EUIAnimProperty::kRotationOffset, 30.0f, 1.0f);
        animations.Tick(1.0f);
        Require(!element->IsLayoutDirty() && !fixture._root->IsLayoutDirty(), "transform tween must not dirty layout");
        Require(!HasInvalidation(fixture._widget.GetLastInvalidationReasons(), EUIInvalidationReason::kLayout),
                "transform tween must not request widget layout");
        fixture.Update();
        auto transform = element->GetTransform();
        Require(Near(transform._position, {110.0f, 60.0f}) && Near(transform._scale, {3.0f, 6.0f}) &&
                        Near(transform._rotation, 45.0f * k2Radius), "base plus presentation composition");
        element->Translate({200.0f, 80.0f});
        fixture.Update();
        Require(Near(element->GetTransform()._position, {210.0f, 100.0f}), "base mutation must retain animated offset");
        element->ResetPresentation(EUIAnimProperty::kTranslationOffset);
        element->ResetPresentation(EUIAnimProperty::kScaleMultiplier);
        element->ResetPresentation(EUIAnimProperty::kRotationOffset);
        fixture.Update();
        transform = element->GetTransform();
        Require(Near(transform._position, {200.0f, 80.0f}) && Near(transform._scale, {2.0f, 3.0f}) &&
                        Near(transform._rotation, 15.0f * k2Radius), "reset restores neutral presentation and preserves base");
        const u64 invalidations = fixture._widget.GetInvalidationCount();
        for (u32 frame_index = 0u; frame_index < 10u; ++frame_index)
            animations.Tick(1.0f / 60.0f);
        Require(fixture._widget.GetInvalidationCount() == invalidations,
                "completed animations must not request further widget invalidations");

        auto *parent = fixture._root->AddChild<Canvas>();
        parent->GetSlotAs<CanvasSlot>().Position({20.0f, 30.0f}).Size({100.0f, 80.0f});
        auto *leaf = parent->AddChild<UIElement>();
        leaf->GetSlotAs<CanvasSlot>().Position({5.0f, 7.0f}).Size({20.0f, 10.0f});
        animations.To(parent, EUIAnimProperty::kTranslationOffset, Vector2f(10.0f, 20.0f), 0.0f);
        animations.To(leaf, EUIAnimProperty::kTranslationOffset, Vector2f(3.0f, 4.0f), 0.0f);
        fixture.Update();
        const auto rect = leaf->GetArrangeRect();
        Require(Near(rect.x, 38.0f) && Near(rect.y, 61.0f), "nested canvas animation composes parent and child transforms");
        Require(parent->HitTest({40.0f, 64.0f}) == leaf && !leaf->IsPointInside({26.0f, 39.0f}),
                "hit test follows animated transform");

        auto *scroll = fixture._root->AddChild<SmokeScrollView>();
        scroll->GetSlotAs<CanvasSlot>().Position({30.0f, 40.0f}).Size({104.0f, 104.0f});
        scroll->SetPadding(Padding(2.0f));
        auto *content = scroll->AddChild<Canvas>();
        auto *large = content->AddChild<UIElement>();
        large->GetSlotAs<CanvasSlot>().Size({200.0f, 200.0f});
        animations.To(scroll, EUIAnimProperty::kTranslationOffset, Vector2f(10.0f, 20.0f), 0.0f);
        fixture.Update();
        const auto viewport = scroll->ViewportRect();
        Require(Near(viewport.x, 42.0f) && Near(viewport.y, 62.0f) && Near(viewport.z, 94.0f) && Near(viewport.w, 94.0f),
                "animated scroll viewport numerical scissor contract");
        Require(scroll->HitTest({50.0f, 70.0f}) == large && scroll->HitTest({139.0f, 150.0f}) == scroll,
                "animated scroll hit test must clip content at scrollbar gutter");
        std::cout << "Presentation composition, neutral reset, layout isolation, nested hit and scroll clip PASS\n";
    }

    class MatrixSmokeElement final : public UIElement
    {
    public:
        Vector2f WindowPoint(Vector2f draw_point) const { return TransformCoord(_matrix, Vector3f(draw_point, 0.0f)).xy; }
    };

    Vector2f ExpectedRowTransform(Vector2f point, Vector2f translation, Vector2f scale, f32 degrees)
    {
        // Independent arithmetic oracle: retain the existing clockwise angle and draw-input slot pivot conventions.
        const f32 cosine = std::cos(degrees * k2Radius);
        const f32 sine = std::sin(degrees * k2Radius);
        return {(point.x * cosine + point.y * sine) * scale.x + translation.x,
                (-point.x * sine + point.y * cosine) * scale.y + translation.y};
    }

    void CheckHierarchicalScaleAndRotation()
    {
        Fixture fixture;
        fixture._widget.SetPosition({90.0f, 70.0f});
        auto *parent = fixture._root->AddChild<Canvas>();
        parent->GetSlotAs<CanvasSlot>().Position({30.0f, 25.0f}).Size({200.0f, 160.0f});
        parent->Translate({11.0f, 150.0f});
        auto *leaf = parent->AddChild<MatrixSmokeElement>();
        leaf->GetSlotAs<CanvasSlot>().Position({0.0f, 0.0f}).Size({40.0f, 30.0f});
        const Vector2f parent_origin{131.0f, 245.0f};
        const Vector2f interior_point{20.0f, 20.0f};
        auto &animations = fixture._animations;
        animations.To(leaf, EUIAnimProperty::kScaleMultiplier, Vector2f(1.5f, 1.25f), 1.0f);
        animations.To(leaf, EUIAnimProperty::kRotationOffset, 30.0f, 1.0f);
        for (u32 step_index = 1u; step_index <= 4u; ++step_index)
        {
            animations.Tick(0.25f);
            fixture.Update();
            const f32 t = step_index * 0.25f;
            const auto rect = leaf->GetArrangeRect();
            Require(Near(Vector2f(rect.x, rect.y), parent_origin),
                    "child scale and rotation must not transform its translated parent or slot-zero origin");
            const auto expected = ExpectedRowTransform(interior_point, parent_origin, {1.0f + 0.5f * t, 1.0f + 0.25f * t}, 30.0f * t);
            Require(Near(leaf->WindowPoint(interior_point), expected), "hierarchical child matrix must match independent point oracle");
            Require(leaf->HitTest(expected) == leaf && fixture._root->HitTest(expected) == leaf,
                    "animated nonzero local point must hit the same leaf through the translated hierarchy");
        }
        const auto animated_origin = leaf->WindowPoint(Vector2f::kZero);
        const auto animated_interior = leaf->WindowPoint(interior_point);
        leaf->ResetPresentation(EUIAnimProperty::kScaleMultiplier);
        leaf->ResetPresentation(EUIAnimProperty::kRotationOffset);
        leaf->Scale({1.5f, 1.25f});
        leaf->Rotate(30.0f);
        fixture.Update();
        Require(Near(leaf->WindowPoint(Vector2f::kZero), animated_origin) && Near(leaf->WindowPoint(interior_point), animated_interior),
                "held animation endpoint must equal existing base scale and rotation path");

        leaf->Translate({12.0f, 9.0f});
        animations.To(leaf, EUIAnimProperty::kTranslationOffset, Vector2f(6.0f, 3.0f), 0.0f);
        animations.To(parent, EUIAnimProperty::kScaleMultiplier, Vector2f(2.0f, 2.0f), 1.0f);
        animations.To(parent, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
        for (u32 step_index = 1u; step_index <= 2u; ++step_index)
        {
            animations.Tick(0.5f);
            fixture.Update();
            const f32 t = step_index * 0.5f;
            const Vector2f local_position{18.0f, 12.0f};
            const auto expected_origin = ExpectedRowTransform(local_position, parent_origin, Vector2f(1.0f + t), 90.0f * t);
            const auto child_point = ExpectedRowTransform(interior_point, local_position, {1.5f, 1.25f}, 30.0f);
            const auto expected_point = ExpectedRowTransform(child_point, parent_origin, Vector2f(1.0f + t), 90.0f * t);
            const auto rect = leaf->GetArrangeRect();
            Require(Near(Vector2f(rect.x, rect.y), expected_origin) && Near(leaf->WindowPoint(interior_point), expected_point),
                    "parent scale and rotation must affect child base plus animated translation before window translation");
            Require(leaf->HitTest(expected_point) == leaf && fixture._root->HitTest(expected_point) == leaf,
                    "parent scale and rotation must preserve matching inverse hit test at a nonzero local point");
        }

        Fixture pivot_fixture;
        auto *pivot_parent = pivot_fixture._root->AddChild<Canvas>();
        pivot_parent->GetSlotAs<CanvasSlot>().Size({200.0f, 200.0f});
        pivot_parent->Translate({100.0f, 100.0f});
        auto *pivot_leaf = pivot_parent->AddChild<MatrixSmokeElement>();
        pivot_leaf->GetSlotAs<CanvasSlot>().Position({10.0f, 20.0f}).Size({40.0f, 30.0f});
        pivot_fixture._animations.To(pivot_leaf, EUIAnimProperty::kRotationOffset, 90.0f, 0.0f);
        pivot_fixture.Update();
        auto pivot_rect = pivot_leaf->GetArrangeRect();
        Require(Near(Vector2f(pivot_rect.x, pivot_rect.y), {120.0f, 90.0f}),
                "nonzero child slot keeps existing draw-input pivot without rotating parent translation");
        const Vector2f expected_pivot_point{125.0f, 85.0f};
        Require(Near(pivot_leaf->WindowPoint({15.0f, 25.0f}), expected_pivot_point) && pivot_leaf->HitTest(expected_pivot_point) == pivot_leaf,
                "rotated nonzero child slot matrix and hit test must agree");
        pivot_leaf->ResetPresentation(EUIAnimProperty::kRotationOffset);
        pivot_leaf->Rotate(90.0f);
        pivot_fixture.Update();
        pivot_rect = pivot_leaf->GetArrangeRect();
        Require(Near(Vector2f(pivot_rect.x, pivot_rect.y), {120.0f, 90.0f}) &&
                        Near(pivot_leaf->WindowPoint({15.0f, 25.0f}), expected_pivot_point), "animated rotation preserves existing base rotation semantics");
        std::cout << "Hierarchical row-vector scale, rotation, translated slot origins and inverse hit tests PASS\n";
    }

    void PrintSamples(const char *name, std::vector<double> samples, const char *unit = "ms")
    {
        std::sort(samples.begin(), samples.end());
        const double mean = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
        const size_t p95_index = static_cast<size_t>(std::ceil(samples.size() * 0.95)) - 1u;
        std::cout << name << " samples=" << samples.size() << " mean_" << unit << '=' << mean << " p95_" << unit << '=' << samples[p95_index] << '\n';
    }

    void CheckCpuBenchmark()
    {
        Fixture fixture;
        std::vector<UIElement *> elements;
        for (u32 element_index = 0u; element_index < 1000u; ++element_index)
            elements.push_back(fixture.AddElement());
        fixture.Update();
        const u64 invalidations = fixture._widget.GetInvalidationCount();
        std::vector<double> static_samples;
        constexpr u32 kSampleCount = 600u;
        for (u32 frame_index = 0u; frame_index < kSampleCount + 60u; ++frame_index)
        {
            const auto start = std::chrono::steady_clock::now();
            fixture._animations.Tick(1.0f / 60.0f);
            const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Require(fixture._animations.Stats()._evaluated_count == 0u, "static 1000 elements must not be evaluated");
            if (frame_index >= 60u)
                static_samples.push_back(elapsed);
        }
        Require(fixture._widget.GetInvalidationCount() == invalidations, "empty tick must not invalidate static 1000 elements");
        PrintSamples("CPU static_1000 empty_tick", std::move(static_samples));
        for (u32 element_index = 0u; element_index < 100u; ++element_index)
            fixture._animations.To(elements[element_index], EUIAnimProperty::kRotationOffset, 90.0f, 100.0f);
        std::vector<double> active_samples;
        for (u32 frame_index = 0u; frame_index < kSampleCount + 60u; ++frame_index)
        {
            const auto start = std::chrono::steady_clock::now();
            fixture._animations.Tick(1.0f / 60.0f);
            const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            Require(fixture._animations.Stats()._evaluated_count == 100u, "active tick must only evaluate 100 instances");
            if (frame_index >= 60u)
                active_samples.push_back(elapsed);
        }
        PrintSamples("CPU active_100 tick_and_invalidation", std::move(active_samples));
        fixture._animations.Clear();
        fixture.Update();
        const u64 idle_invalidations = fixture._widget.GetInvalidationCount();
        fixture._animations.Tick(1.0f / 60.0f);
        Require(fixture._widget.GetInvalidationCount() == idle_invalidations, "idle must not invalidate after benchmark");
    }

    struct ReleaseProbe
    {
        std::function<void()> _on_release;
        ~ReleaseProbe() { if (_on_release) _on_release(); }
    };

    void CheckRuntimeLifecycle()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        u32 callbacks = 0u;
        auto widget = MakeRef<Widget>();
        auto root = MakeRef<Canvas>();
        widget->AddToWidget(root);
        manager->RegisterWidget(widget);
        auto *parent = root->AddChild<Canvas>();
        auto *leaf = parent->AddChild<UIElement>();
        const auto removed = animations.To(leaf, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f, EUIEase::kLinear, [&] { ++callbacks; });
        animations.Tick(0.5f);
        parent->RemoveChild(leaf);
        Require(!animations.IsPlaying(removed) && animations.ActiveCount() == 0u, "RemoveChild automatically cancels at detach");
        manager->Update(0.0f);

        leaf = parent->AddChild<UIElement>();
        animations.To(leaf, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f);
        animations.Tick(0.5f);
        root->RemoveChild(parent);
        Require(animations.ActiveCount() == 0u, "parent detach cancels animated descendants");
        manager->Update(0.0f);
        auto *completed_then_detached = root->AddChild<UIElement>();
        const auto queued = animations.To(completed_then_detached, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f,
                                          EUIEase::kLinear, [&] { ++callbacks; });
        animations.Complete(queued);
        root->RemoveChild(completed_then_detached);
        manager->Update(0.0f);
        animations.Tick(0.0f);
        Require(callbacks == 0u, "detach must suppress queued completion before target destruction");
        auto *hidden = root->AddChild<UIElement>();
        hidden->SetVisible(false);
        hidden->SetInteractiveEnabled(false);
        animations.To(hidden, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f);
        animations.Tick(0.5f);
        Require(Near(hidden->GetAnimatedRotationOffset(), 30.0f), "hidden disabled target still advances logical time");
        manager->UnRegisterWidget(widget.get());
        Require(animations.ActiveCount() == 0u, "unregister widget cancels owned animations");
        animations.Tick(1.0f);
        Require(callbacks == 0u, "detach cancellation suppresses completion callback");

        manager->RegisterWidget(widget);
        auto probe = MakeRef<ReleaseProbe>();
        UIAnimationHandle releasing;
        UIAnimationHandle created_on_release;
        bool released = false;
        bool handle_retired_on_release = false;
        probe->_on_release = [&]
        {
            released = true;
            handle_retired_on_release = !animations.IsPlaying(releasing);
            if (handle_retired_on_release)
                created_on_release = animations.To(hidden, EUIAnimProperty::kTranslationOffset, Vector2f(10.0f, 20.0f), 1.0f);
        };
        releasing = animations.To(hidden, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f, EUIEase::kLinear, [probe] {});
        probe.reset();
        Require(animations.Cancel(releasing) && released && handle_retired_on_release && animations.IsPlaying(created_on_release),
                "callback capture destruction can reenter cancellation and create a new animation");
        animations.Cancel(created_on_release);

        auto doomed_parent = MakeRef<Canvas>();
        auto retained_child = MakeRef<UIElement>();
        doomed_parent->AddChild(retained_child);
        root->AddChild(doomed_parent);
        auto *doomed_parent_ptr = doomed_parent.get();
        doomed_parent.reset();
        animations.To(retained_child.get(), EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
        root->RemoveChild(doomed_parent_ptr);
        manager->Update(0.0f);
        Require(retained_child->GetParent() == nullptr && retained_child->GetOwningWidget() == nullptr,
                "parent destruction must detach an externally retained child");
        Require(animations.ActiveCount() == 0u, "parent destruction cancels externally retained child animation");
        retained_child->Translate({10.0f, 20.0f});
        retained_child->Update(0.0f);
        retained_child.reset();

        for (u32 close_mode = 0u; close_mode < 2u; ++close_mode)
        {
            auto replacement_widget = MakeRef<Widget>();
            auto replacement_root = MakeRef<Canvas>();
            auto *replacement_target = replacement_root->AddChild<UIElement>();
            replacement_widget->AddToWidget(replacement_root);
            manager->RegisterWidget(replacement_widget);
            auto close_probe = MakeRef<ReleaseProbe>();
            close_probe->_on_release = [&]
            {
                if (close_mode == 0u)
                    replacement_widget->Destory();
                else
                    manager->UnRegisterWidget(replacement_widget.get());
            };
            animations.To(replacement_target, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f, EUIEase::kLinear, [close_probe] {});
            close_probe.reset();
            const auto replacement = animations.To(replacement_target, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
            Require(!animations.IsPlaying(replacement) && animations.ActiveCount() == 0u,
                    "replacement cannot resurrect a target closed by old callback capture destruction");
            manager->UnRegisterWidget(replacement_widget.get());
        }

        {
            auto recursive_widget = MakeRef<Widget>();
            auto recursive_root = MakeRef<Canvas>();
            auto *recursive_target = recursive_root->AddChild<UIElement>();
            recursive_widget->AddToWidget(recursive_root);
            manager->RegisterWidget(recursive_widget);
            Weak<Widget> weak_widget = recursive_widget;
            auto *raw_widget = recursive_widget.get();
            auto unregister_probe = MakeRef<ReleaseProbe>();
            unregister_probe->_on_release = [manager, raw_widget] { manager->UnRegisterWidget(raw_widget); };
            animations.To(recursive_target, EUIAnimProperty::kRotationOffset, 60.0f, 1.0f, EUIEase::kLinear, [unregister_probe] {});
            unregister_probe.reset();
            recursive_root.reset();
            recursive_widget.reset();
            Require(!weak_widget.expired(), "manager must own the widget before recursive unregister");
            manager->UnRegisterWidget(raw_widget);
            Require(weak_widget.expired() && animations.ActiveCount() == 0u,
                    "recursive unregister from callback capture destruction must release the manager's last widget owner safely");
        }

        animations.To(hidden, EUIAnimProperty::kRotationOffset, 90.0f, 1.0f);
        widget->Destory();
        Require(animations.ActiveCount() == 0u, "Widget::Destory automatically cancels even externally retained tree");
        manager->UnRegisterWidget(widget.get());
        root.reset();
        widget.reset();
        manager->Update(0.0f);
        std::cout << "Runtime detach, parent removal, unregister, destroy and hidden time PASS\n";
    }

    void CheckRuntimeSerialization()
    {
        auto &animations = UIManager::Get()->Animations();
        Widget widget;
        auto root = MakeRef<Canvas>();
        auto retained_child = MakeRef<UIElement>();
        root->AddChild(retained_child);
        retained_child->GetSlotAs<CanvasSlot>().Position({5.0f, 7.0f}).Size({40.0f, 20.0f});
        widget.AddToWidget(root);
        root->Translate({80.0f, 40.0f});
        root->Scale({2.0f, 3.0f});
        root->Rotate(15.0f);
        retained_child->Translate({30.0f, 20.0f});
        retained_child->Scale({1.5f, 0.5f});
        retained_child->Rotate(10.0f);
        const auto root_handle = animations.To(root.get(), EUIAnimProperty::kTranslationOffset, Vector2f(20.0f, 10.0f), 1.0f);
        const auto child_handle = animations.To(retained_child.get(), EUIAnimProperty::kScaleMultiplier, Vector2f(2.0f, 3.0f), 1.0f);
        animations.Tick(0.5f);
        Require(Near(root->GetAnimatedTranslationOffset(), {10.0f, 5.0f}) &&
                        Near(retained_child->GetAnimatedScaleMultiplier(), {1.5f, 2.0f}), "serialization fixture must contain active nonneutral presentation");
        const String name = "root";
        JsonArchive writer;
        SerializerWrapper<Canvas>::Serialize(root.get(), writer, &name);
        const String serialized = writer.SaveToString();
        Require(serialized.find("_presentation") == String::npos && serialized.find("_translation_offset") == String::npos &&
                        serialized.find("_scale_multiplier") == String::npos, "runtime presentation must be absent from serialized fields");
        JsonArchive reader;
        Require(reader.LoadFromString(serialized), "animated root JSON must parse");
        SerializerWrapper<Canvas>::Deserialize(root.get(), reader, &name);
        widget.PostDeserialize();
        Require(!animations.IsPlaying(root_handle) && !animations.IsPlaying(child_handle) && animations.ActiveCount() == 0u,
                "same object reload must cancel root and old subtree animation handles");
        Require(retained_child->GetParent() == nullptr && retained_child->GetOwningWidget() == nullptr,
                "same object reload must detach externally retained old children");
        Require(root->GetChildren().size() == 1u && root->ChildAt(0u) != retained_child.get(), "reload must create a fresh serialized child");
        auto *restored_child = root->ChildAt(0u);
        Require(root->GetAnimatedTranslationOffset() == Vector2f::kZero && root->GetAnimatedScaleMultiplier() == Vector2f::kOne &&
                        root->GetAnimatedRotationOffset() == 0.0f && restored_child->GetAnimatedTranslationOffset() == Vector2f::kZero &&
                        restored_child->GetAnimatedScaleMultiplier() == Vector2f::kOne && restored_child->GetAnimatedRotationOffset() == 0.0f,
                "reloaded root and children must start with neutral presentation");
        widget.Update(0.0f);
        const auto root_transform = root->GetTransform();
        const auto child_transform = restored_child->GetTransform();
        Require(Near(root_transform._position, {80.0f, 40.0f}) && Near(root_transform._scale, {2.0f, 3.0f}) &&
                        Near(root_transform._rotation, 15.0f * k2Radius), "reload preserves root base transform");
        Require(Near(child_transform._position, {30.0f, 20.0f}) && Near(child_transform._scale, {1.5f, 0.5f}) &&
                        Near(child_transform._rotation, 10.0f * k2Radius), "reload preserves child base transform");
        std::cout << "Runtime serialization omits presentation, cancels animations and preserves base transforms PASS\n";
    }

    class SmokeApplication final : public Application
    {
    public:
        void RenderUI()
        {
            BeginFrame();
            TimeMgr::s_delta_time = 1.0f / 60.0f;
            UpdateResources(1.0f / 60.0f);
            UpdateScenes(1.0f / 60.0f);
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
        }
    };

    struct RenderSamples
    {
        std::vector<double> _frame_wall;
        std::vector<double> _layout;
        std::vector<double> _widget_updates;
        std::vector<double> _cache_hits;
        std::vector<double> _cache_misses;
        std::vector<double> _paint_build;
        std::vector<double> _animation_tick;

        void Add(double elapsed, const UIRenderStats &stats, const UIAnimationStats &animation_stats)
        {
            _frame_wall.push_back(elapsed);
            _layout.push_back(static_cast<double>(stats._ui_layout_count));
            _widget_updates.push_back(static_cast<double>(stats._ui_widget_update_executed_count));
            _cache_hits.push_back(static_cast<double>(stats._ui_cache_hit_count));
            _cache_misses.push_back(static_cast<double>(stats._ui_cache_miss_count));
            _paint_build.push_back(stats._ui_paint_build_time);
            _animation_tick.push_back(animation_stats._tick_time_ms);
        }

        void Print(const String &label)
        {
            PrintSamples((label + " frame_wall_ms").c_str(), std::move(_frame_wall));
            PrintSamples((label + " layout").c_str(), std::move(_layout), "count");
            PrintSamples((label + " widget_update").c_str(), std::move(_widget_updates), "count");
            PrintSamples((label + " cache_hit").c_str(), std::move(_cache_hits), "count");
            PrintSamples((label + " cache_miss").c_str(), std::move(_cache_misses), "count");
            PrintSamples((label + " paint_build_ms").c_str(), std::move(_paint_build));
            PrintSamples((label + " animation_tick_ms").c_str(), std::move(_animation_tick));
        }
    };

    void CheckRuntimeRendering(SmokeApplication &app)
    {
        auto *manager = UIManager::Get();
        auto *renderer = UIRenderer::Get();
        auto &animations = manager->Animations();
        UITheme theme = UITheme::DefaultDark();
        manager->SetTheme(&theme);
        Render::Camera camera(2.0f, 0.1f, 100.0f);
        camera.OutputSize(800u, 400u);
        Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = &camera;
        auto pipeline = MakeScope<Render::RenderPipeline>();
        Render::RenderPipeline::Register(pipeline.get());
        auto scene = MakeRef<SceneManagement::Scene>("UIAnimationSmoke");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        for (auto *feature : pipeline->GetRenderer()->GetFeatures())
            feature->SetActive(false);
        auto widget = MakeRef<Widget>();
        widget->SetSize({800.0f, 400.0f});
        widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
        auto root = MakeRef<Canvas>();
        std::vector<Button *> buttons;
        for (u32 button_index = 0u; button_index < 1000u; ++button_index)
        {
            auto *button = root->AddChild<Button>("B");
            button->GetSlotAs<CanvasSlot>().Position({20.0f * (button_index % 40u), 16.0f * (button_index / 40u)}).Size({20.0f, 16.0f});
            buttons.push_back(button);
        }
        widget->AddToWidget(root);
        manager->RegisterWidget(widget);
        auto cleanup = [&]
        {
            manager->UnRegisterWidget(widget.get());
            manager->SetTheme(nullptr);
            Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
            scene.reset();
            pipeline.reset();
            Render::RenderPipeline::Register(nullptr);
        };
        try
        {
            std::cout << "Runtime benchmark Debug 800x400 fixed_ui_dt=1/60 warmup=12 samples=60 1000 Buttons, 100 active transforms\n";
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            auto sample = [&](const char *label, bool expect_active)
            {
                RenderSamples samples;
                for (u32 frame_index = 0u; frame_index < 60u; ++frame_index)
                {
                    const auto start = std::chrono::steady_clock::now();
                    app.RenderUI();
                    const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                    const auto &stats = renderer->GetFrameStats();
                    Require(stats._ui_layout_count == 0u, "stable static and transform benchmark must never reflow layout");
                    if (expect_active)
                    {
                        Require(animations.Stats()._evaluated_count == 100u && stats._ui_widget_update_executed_count == 1u,
                                "active transforms must evaluate and wake the one on demand widget in the same frame");
                    }
                    else
                    {
                        Require(stats._ui_widget_update_executed_count == 0u && !widget->NeedsUpdate(),
                                "static on demand widget must remain asleep");
                        Require(stats._ui_cache_hit_count == 1u && stats._ui_cache_miss_count == 0u,
                                "static widget must recover and retain its geometry cache hit");
                    }
                    samples.Add(elapsed, stats, animations.Stats());
                }
                samples.Print(label);
            };
            sample("Runtime static_1000", false);
            std::vector<UIAnimationHandle> handles;
            for (u32 button_index = 0u; button_index < 100u; ++button_index)
                handles.push_back(animations.To(buttons[button_index], EUIAnimProperty::kTranslationOffset, Vector2f(5.0f, 3.0f), 100.0f));
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            sample("Runtime active_100", true);
            for (const auto handle : handles)
                Require(animations.Complete(handle), "benchmark animation must remain alive until explicit endpoint completion");
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            Require(animations.ActiveCount() == 0u, "completed benchmark must retire every instance");
            sample("Runtime completed_idle_1000", false);
            std::cout << "Runtime Renderer layout, OnDemand wake, cache recovery benchmark PASS\n";
        }
        catch (...) { cleanup(); throw; }
        cleanup();
    }
}

int wmain(int argc, wchar_t **argv)
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    LogMgr::Init();
    bool cpu_time_initialized = false;
    try
    {
        TimeMgr::Init();
        cpu_time_initialized = true;
        Require(TimeMgr::Get().Initialize() == 0, "CPU test clock initialization failed");
        TimeMgr::Get().Tick(0.0f);
        CheckInterpolation();
        CheckReplacementAndHandles();
        CheckCallbacksAndFrameGuard();
        CheckPresentation();
        CheckHierarchicalScaleAndRotation();
        CheckCpuBenchmark();
        TimeMgr::Get().Finalize();
        TimeMgr::Shutdown();
        cpu_time_initialized = false;
        if (argc == 4 && std::wstring(argv[1]) == L"--runtime")
        {
            Application::SetEngineConfigPath(argv[3]);
            SmokeApplication app;
            ApplicationInitContext init;
            init._project_file_path = argv[2];
            init._enable_audio = false;
            ApplicationDesc desc;
            desc._window_width = desc._gameview_width = 800u;
            desc._window_height = desc._gameview_height = 400u;
            Require(app.Initialize(desc, init) == 0, "runtime initialization failed");
            ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
            try { CheckRuntimeLifecycle(); CheckRuntimeSerialization(); CheckRuntimeRendering(app); }
            catch (...) { app.Finalize(); throw; }
            app.Finalize();
        }
        else if (argc != 1)
        {
            std::cerr << "Usage: UIAnimationSmoke [--runtime project.ailuproject engine_config.ini]\n";
            return 2;
        }
        std::cout << "UIAnimationSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        if (cpu_time_initialized)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
        }
        std::cerr << "UIAnimationSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
