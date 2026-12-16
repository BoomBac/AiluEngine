#include "Render/Features/RenderFeature.h"
#include "Framework/Common/Application.h"
#include "UI/DrawerBlock.h"
#include "Render/Font.h"
#include "Render/FontRasterCache.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Window.h"
#include "Framework/Events/KeyEvent.h"
#include "Framework/Events/MouseEvent.h"
#include "Framework/Math/TransformMath.h"
#include "Objects/JsonArchive.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Icon.h"
#include "UI/Menu.h"
#include "UI/Style/UITheme.h"
#include "UI/TextRenderer.h"
#include "UI/FontAtlasCache.h"
#include "UI/UIFramework.h"
#include "UI/UILayer.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>
#include <Windows.h>
#undef DrawText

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
    bool Near(Color actual, Color expected)
    {
        return Near(actual.r, expected.r) && Near(actual.g, expected.g) && Near(actual.b, expected.b) && Near(actual.a, expected.a);
    }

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

    void CheckOpacityPresentation()
    {
        Fixture fixture;
        auto *element = fixture.AddElement();
        fixture.Update();
        auto &animations = fixture._animations;
        Require(element->GetOpacity() == 1.0f && element->GetAnimatedOpacityMultiplier() == 1.0f, "opacity defaults are neutral");
        element->SetOpacity(-0.25f);
        Require(element->GetOpacity() == 0.0f, "finite negative base opacity clamps to zero");
        element->SetOpacity(1.25f);
        Require(element->GetOpacity() == 1.0f, "base opacity above one clamps to one");
        animations.To(element, EUIAnimProperty::kOpacityMultiplier, -0.5f, 0.0f);
        Require(element->GetAnimatedOpacityMultiplier() == 0.0f, "finite negative opacity multiplier endpoint clamps to zero");
        element->ResetPresentation(EUIAnimProperty::kOpacityMultiplier);
        element->SetOpacity(0.5f);
        Require(Near(element->GetOpacity(), 0.5f) && !element->IsLayoutDirty() && !element->IsTransformDirty(), "base opacity only invalidates paint");
        const auto first = animations.To(element, EUIAnimProperty::kOpacityMultiplier, 0.0f, 1.0f);
        animations.Tick(0.4f);
        Require(Near(element->GetAnimatedOpacityMultiplier(), 0.6f) && Near(element->GetOpacity(), 0.5f), "opacity Tween is a multiplier preserving base opacity");
        const auto second = animations.To(element, EUIAnimProperty::kOpacityMultiplier, 1.0f, 1.0f);
        Require(!animations.IsPlaying(first) && animations.IsPlaying(second) && Near(element->GetAnimatedOpacityMultiplier(), 0.6f),
                "opacity interruption preserves current presentation");
        animations.Tick(0.5f);
        Require(Near(element->GetAnimatedOpacityMultiplier(), 0.8f) && element->IsPaintDirty() &&
                        !element->IsLayoutDirty() && !element->IsTransformDirty(), "opacity interpolation never dirties transform or layout");
        animations.Tick(0.5f);
        Require(element->GetAnimatedOpacityMultiplier() == 1.0f && animations.ActiveCount() == 0u, "opacity exact endpoint retires instance");
        animations.To(element, EUIAnimProperty::kOpacityMultiplier, 0.0f, 0.0f);
        Require(element->HitTest({20.0f, 10.0f}) == element && element->IsInteractiveEnabled() && element->IsVisible(),
                "opacity zero does not change hit testing, input, or visibility");
        element->ResetPresentation(EUIAnimProperty::kOpacityMultiplier);
        Require(element->GetAnimatedOpacityMultiplier() == 1.0f && Near(element->GetOpacity(), 0.5f), "opacity reset preserves base value");
        fixture.Update();
        const auto invalidations = fixture._widget.GetInvalidationCount();
        animations.Tick(0.25f);
        Require(fixture._widget.GetInvalidationCount() == invalidations, "completed opacity produces no subsequent dirty");
        std::cout << "Opacity defaults, multiplier, interruption, paint-only dirty, zero-alpha interaction and completion PASS\n";
    }

    UIControlVisual MakeAnimationVisual(f32 value)
    {
        UIControlVisual visual;
        visual._background._tint = Color(value, 0.2f, 0.4f, 0.8f);
        visual._content_color = Color(0.1f, value, 0.3f, 0.9f);
        visual._border_color = Color(0.3f, 0.4f, value, 0.7f);
        visual._opacity = 1.0f;
        return visual;
    }

    UITransitionStyle MakeAnimationTransition(f32 duration)
    {
        UITransitionStyle transition;
        transition._duration = duration;
        transition._ease = static_cast<u32>(EUIEase::kLinear);
        transition._property_mask = (1u << static_cast<u32>(EUIAnimProperty::kBackgroundTint)) |
                                    (1u << static_cast<u32>(EUIAnimProperty::kContentColor)) |
                                    (1u << static_cast<u32>(EUIAnimProperty::kBorderColor)) |
                                    (1u << static_cast<u32>(EUIAnimProperty::kVisualOpacity));
        return transition;
    }

    class StyleCountingButton final : public Button
    {
    public:
        explicit StyleCountingButton(const String &text) : Button(text) {}
        u32 _resolve_count = 0u;
    protected:
        void ResolveStyle(const UIStyleContext &context) override
        {
            ++_resolve_count;
            Button::ResolveStyle(context);
        }
    };

    void CheckRuntimeVisualTransitions()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        UITheme theme = UITheme::DefaultDark();
        auto &style = theme._button_style;
        style._normal = MakeAnimationVisual(0.1f);
        style._hovered = MakeAnimationVisual(0.9f);
        style._hovered._opacity = 0.6f;
        style._pressed = MakeAnimationVisual(0.3f);
        style._focused = MakeAnimationVisual(0.7f);
        style._disabled = MakeAnimationVisual(0.2f);
        style._transition = MakeAnimationTransition(1.0f);
        manager->SetTheme(&theme);
        auto widget = MakeRef<Widget>();
        widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
        widget->SetSize({300.0f, 200.0f});
        auto root = MakeRef<Canvas>();
        auto *button = root->AddChild<StyleCountingButton>("Transition");
        button->GetSlotAs<CanvasSlot>().Size({120.0f, 30.0f});
        widget->AddToWidget(root);
        manager->RegisterWidget(widget);
        auto cleanup = [&] { manager->UnRegisterWidget(widget.get()); manager->SetTheme(nullptr); };
        try
        {
            button->EnsureStyleResolved();
            widget->Update(0.0f);
            root->ClearPaintDirtyRecursive();
            widget->ClearPaintInvalidation(0u);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.1f), "initial Button target must snap without entry transition");
            const u32 initial_resolves = button->_resolve_count;
            button->SetHovered(true);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.1f), "hover transition begins at current presented value");
            animations.Tick(0.25f);
            auto visual = *button->GetPresentedVisual();
            Require(Near(visual._background._tint.r, 0.3f) && Near(visual._content_color.g, 0.3f) && Near(visual._border_color.b, 0.3f) &&
                            Near(visual._opacity, 0.9f), "linear colors and visual opacity interpolate in runtime linear space");
            Require(!button->IsLayoutDirty() && !button->IsTransformDirty() && button->IsPaintDirty(), "visual animation is paint-only dirty");
            Require(button->_resolve_count == initial_resolves, "visual sampling and animation Tick do not resolve style every frame");
            button->SetPressed(true);
            Require(button->GetVisualState() == EUIVisualState::kPressed && Near(button->GetPresentedVisual()->_background._tint.r, 0.3f),
                    "pressed logical state changes immediately without a visual discontinuity");
            animations.Tick(0.2f);
            button->SetPressed(false);
            const Color reversal = button->GetPresentedVisual()->_background._tint;
            button->SetHovered(false);
            Require(Near(button->GetPresentedVisual()->_background._tint, reversal), "rapid hover/pressed reversals preserve current color");
            animations.Tick(1.0f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.1f), "reversal converges to newest normal target");

            button->SetFocused(true);
            Require(button->GetVisualState() == EUIVisualState::kFocused, "focused state remains reachable");
            button->SetHovered(true);
            Require(button->GetVisualState() == EUIVisualState::kHovered, "hover takes priority over focus");
            button->SetPressed(true);
            button->SetInteractiveEnabled(false);
            Require(!button->IsInteractiveEnabled() && button->GetVisualState() == EUIVisualState::kDisabled,
                    "disabled input state and highest visual priority take effect before transition completion");
            animations.Tick(1.0f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.2f), "disabled transition target");
            button->SetPressed(false);
            button->SetHovered(false);
            button->SetInteractiveEnabled(true);
            animations.Tick(1.0f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.7f), "re-enabled focused target");
            button->SetFocused(false);
            animations.Tick(1.0f);
            button->SetHovered(true);
            animations.Tick(0.25f);
            const Color before_revision = button->GetPresentedVisual()->_background._tint;
            style._hovered = MakeAnimationVisual(0.5f);
            theme.BumpRevision();
            button->EnsureStyleResolved();
            Require(Near(button->GetPresentedVisual()->_background._tint, before_revision), "Theme revision retargets without a snap");
            animations.Tick(0.5f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.4f), "Theme revision converges from current value to newest target");
            animations.Tick(0.5f);

            const auto explicit_handle = animations.To(button, EUIAnimProperty::kBackgroundTint, Color(1.0f, 0.2f, 0.4f, 0.8f), 1.0f);
            animations.Tick(0.25f);
            const Color explicit_current = button->GetPresentedVisual()->_background._tint;
            button->SetHovered(false);
            style._normal = MakeAnimationVisual(0.4f);
            theme.BumpRevision();
            button->EnsureStyleResolved();
            Require(Near(button->GetPresentedVisual()->_background._tint, explicit_current), "Theme update cannot overwrite an explicit color Tween");
            animations.Tick(0.75f);
            Require(!animations.IsPlaying(explicit_handle) && Near(button->GetPresentedVisual()->_background._tint.r, 1.0f),
                    "explicit endpoint is presented before returning to latest Theme state");
            animations.Tick(0.5f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.7f), "explicit completion returns smoothly to the latest Theme target");
            animations.Tick(0.5f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.4f), "explicit completion must not return to stale hovered target");
            const auto canceled_color = animations.To(button, EUIAnimProperty::kBackgroundTint, Colors::kWhite, 1.0f);
            animations.Tick(0.25f);
            Require(animations.Cancel(canceled_color), "explicit color cancellation succeeds");
            button->SetHovered(true);
            animations.Tick(1.0f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.5f), "canceled explicit color never blocks the next Theme state");
            button->SetHovered(false);
            animations.Tick(1.0f);

            const auto replaced = animations.To(button, EUIAnimProperty::kContentColor, Color(0.9f, 0.9f, 0.9f, 0.5f), 1.0f);
            animations.Tick(0.4f);
            const Color replacement_from = button->GetPresentedVisual()->_content_color;
            Require(Near(replacement_from.a, 0.74f), "Color Tween interpolates alpha together with linear RGB");
            const auto replacement = animations.To(button, EUIAnimProperty::kContentColor, Color(0.2f, 0.2f, 0.2f, 0.9f), 1.0f);
            Require(!animations.IsPlaying(replaced) && animations.IsPlaying(replacement) &&
                            Near(button->GetPresentedVisual()->_content_color, replacement_from), "explicit Color replacement samples current value");
            animations.Tick(0.5f);
            Require(Near(button->GetPresentedVisual()->_content_color.r, (replacement_from.r + 0.2f) * 0.5f) &&
                            Near(button->GetPresentedVisual()->_content_color.a, 0.82f), "Color replacement midpoint includes source alpha");
            animations.Complete(replacement);
            animations.Tick(1.0f);
            const f32 nan = std::numeric_limits<f32>::quiet_NaN();
            Require(!animations.IsPlaying(animations.To(button, EUIAnimProperty::kContentColor, Color(nan, 0.0f, 0.0f, 1.0f), 1.0f)),
                    "nonfinite Color targets are rejected");
            Require(!animations.IsPlaying(animations.To(button, EUIAnimProperty::kTranslationOffset, Colors::kWhite, 1.0f)),
                    "Color targets are rejected for transform properties");
            auto *unsupported_element = root->AddChild<UIElement>();
            auto *unsupported_text = root->AddChild<Text>("No color transition integration");
            Require(!animations.IsPlaying(animations.To(unsupported_element, EUIAnimProperty::kBackgroundTint, Colors::kRed, 1.0f)) &&
                            !animations.IsPlaying(animations.To(unsupported_text, EUIAnimProperty::kContentColor, Colors::kRed, 1.0f)),
                    "M2 RGB Tween rejects controls without presented-color rendering support");

            // Old/no-transition styles must still switch immediately and clear stale transitions.
            style._transition = MakeAnimationTransition(0.0f);
            theme.BumpRevision();
            button->EnsureStyleResolved();
            button->SetHovered(true);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.5f), "zero duration style preserves immediate state switching");
            Require(animations.ActiveCount() == 0u, "zero duration style clears all stale transition instances");
            widget->Update(0.0f);
            root->ClearPaintDirtyRecursive();
            widget->ClearPaintInvalidation(0u);
            const u64 invalidations = widget->GetInvalidationCount();
            for (u32 frame_index = 0u; frame_index < 10u; ++frame_index)
                animations.Tick(1.0f / 60.0f);
            Require(widget->GetInvalidationCount() == invalidations, "completed visual animations must stop invalidating");

            auto invalid_transition_snaps = [&](f32 duration, u32 ease)
            {
                style._transition = MakeAnimationTransition(0.0f);
                theme.BumpRevision();
                button->EnsureStyleResolved();
                button->SetHovered(false);
                style._transition = MakeAnimationTransition(duration);
                style._transition._ease = ease;
                theme.BumpRevision();
                button->EnsureStyleResolved();
                button->SetHovered(true);
                Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.5f) && animations.ActiveCount() == 0u,
                        "invalid transition settings snap safely without orphan animation instances");
            };
            invalid_transition_snaps(-1.0f, static_cast<u32>(EUIEase::kLinear));
            invalid_transition_snaps(std::numeric_limits<f32>::quiet_NaN(), static_cast<u32>(EUIEase::kLinear));
            invalid_transition_snaps(std::numeric_limits<f32>::infinity(), static_cast<u32>(EUIEase::kLinear));
            invalid_transition_snaps(1.0f, ~0u);

            auto reset_brush_case = [&](const UIBrush &from, const UIBrush &to)
            {
                button->SetHovered(false);
                style._transition = MakeAnimationTransition(0.0f);
                style._normal._background = from;
                style._hovered._background = to;
                theme.BumpRevision();
                button->EnsureStyleResolved();
                style._transition = MakeAnimationTransition(1.0f);
                theme.BumpRevision();
                button->EnsureStyleResolved();
                button->SetHovered(true);
            };
            UIBrush from;
            from._type = EUIBrushType::kTexture;
            from._texture_guid = "m2-texture-a";
            from._tint = Colors::kBlack;
            UIBrush to = from;
            to._tint = Colors::kWhite;
            reset_brush_case(from, to);
            animations.Tick(0.5f);
            Require(Near(button->GetPresentedVisual()->_background._tint.r, 0.5f) &&
                            button->GetPresentedVisual()->_background._texture_guid == to._texture_guid, "compatible texture brush interpolates only tint");
            to._texture_guid = "m2-texture-b";
            reset_brush_case(from, to);
            Require(button->GetPresentedVisual()->_background._texture_guid == to._texture_guid &&
                            Near(button->GetPresentedVisual()->_background._tint, to._tint), "different texture identity switches immediately");
            to = from;
            to._tint = Colors::kWhite;
            to._uv_rect = Vector4f(0.25f, 0.25f, 0.5f, 0.5f);
            reset_brush_case(from, to);
            Require(button->GetPresentedVisual()->_background._uv_rect == to._uv_rect &&
                            Near(button->GetPresentedVisual()->_background._tint, to._tint), "incompatible UV switches brush discretely");
            from._type = to._type = EUIBrushType::kNineSlice;
            to._uv_rect = from._uv_rect;
            to._slice_margin = Padding(4.0f);
            reset_brush_case(from, to);
            Require(Near(button->GetPresentedVisual()->_background._tint, to._tint), "incompatible nine-slice margins switch discretely");
            from._type = EUIBrushType::kColor;
            to._type = EUIBrushType::kBackdropBlur;
            reset_brush_case(from, to);
            Require(button->GetPresentedVisual()->_background._type == EUIBrushType::kBackdropBlur &&
                            Near(button->GetPresentedVisual()->_background._tint, to._tint), "different brush type never interpolates resource identity");
            animations.CancelAll(button);
            auto retained_button = MakeRef<Button>("Lifetime");
            root->AddChild(retained_button);
            retained_button->EnsureStyleResolved();
            u32 callbacks = 0u;
            const auto detached_color = animations.To(retained_button.get(), EUIAnimProperty::kContentColor, Colors::kRed, 1.0f,
                                                       EUIEase::kLinear, [&] { ++callbacks; });
            const auto detached_opacity = animations.To(retained_button.get(), EUIAnimProperty::kOpacityMultiplier, 0.0f, 1.0f);
            root->RemoveChild(retained_button.get());
            Require(!animations.IsPlaying(detached_color) && !animations.IsPlaying(detached_opacity), "detach cancels color and opacity channels even if retained");
            animations.Tick(2.0f);
            Require(callbacks == 0u, "detached color animation never sends completion callback");
            style._hovered = MakeAnimationVisual(0.25f);
            theme.BumpRevision();
            retained_button->SetHovered(true);
            root->AddChild(retained_button);
            retained_button->EnsureStyleResolved();
            Require(Near(retained_button->GetPresentedVisual()->_background._tint.r, 0.25f) &&
                            Near(retained_button->GetPresentedVisual()->_content_color.g, 0.25f) && animations.ActiveCount() == 0u,
                    "remount snaps to latest resolved Theme state without a stale explicit channel or orphan transition");
            std::cout << "Runtime color interpolation/replacement, state priority, revision, explicit/latest target and brush compatibility PASS\n";
        }
        catch (...) { cleanup(); throw; }
        cleanup();
    }

    void CheckRuntimePointerRelease()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        UITheme *previous_theme = manager->GetTheme();
        for (u32 theme_index = 0u; theme_index < 2u; ++theme_index)
        {
            UITheme theme = theme_index == 0u ? UITheme::DefaultLight() : UITheme::DefaultDark();
            theme._button_style._normal = MakeAnimationVisual(0.1f);
            theme._button_style._hovered = MakeAnimationVisual(0.9f);
            theme._button_style._pressed = MakeAnimationVisual(0.3f);
            theme._button_style._focused = MakeAnimationVisual(0.7f);
            for (u32 case_index = 0u; case_index < 4u; ++case_index)
            {
                theme._button_style._transition = MakeAnimationTransition(case_index < 2u ? 0.0f : 0.12f);
                manager->SetTheme(&theme);
                auto widget = MakeRef<Widget>();
                widget->SetSize({400.0f, 160.0f});
                widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
                auto root = MakeRef<Canvas>();
                Ref<Button> button = case_index % 2u == 0u ? MakeRef<Button>("Pointer") : MakeRef<IconButton>(EUIIcon::Plus, "Pointer");
                root->AddChild(button);
                button->GetSlotAs<CanvasSlot>().Position({20.0f, 20.0f}).Size({120.0f, 36.0f});
                auto *other = root->AddChild<Button>("Other");
                other->GetSlotAs<CanvasSlot>().Position({220.0f, 20.0f}).Size({120.0f, 36.0f});
                widget->AddToWidget(root);
                manager->RegisterWidget(widget);
                auto cleanup = [&] { manager->UnRegisterWidget(widget.get()); manager->SetTheme(previous_theme); };
                try
                {
                    widget->Update(0.0f);
                    u32 activations = 0u;
                    u32 outside_moves = 0u;
                    button->OnMouseClick() += [&](UIEvent &) { ++activations; };
                    button->OnMouseDoubleClick() += [&](UIEvent &) { ++activations; };
                    button->OnMouseMove() += [&](UIEvent &event) { if (event._mouse_position.x > 140.0f) ++outside_moves; };
                    auto send = [&](UIEvent::EType type, Vector2f position)
                    {
                        UIEvent event;
                        event._type = type;
                        event._key_code = EKey::kLBUTTON;
                        event._mouse_position = position;
                        widget->OnEvent(event); // Exercise production HitTest/Enter/Exit/capture/Up/Click routing, not state setters.
                    };
                    const Vector2f inside{60.0f, 36.0f};
                    const Vector2f blank{175.0f, 36.0f};
                    send(UIEvent::EType::kMouseMove, inside);
                    send(UIEvent::EType::kMouseDown, inside);
                    animations.Tick(0.04f);
                    Require(button->IsHovered() && button->IsPressed() && manager->_capture_target == button.get(), "pointer down captures button");
                    send(UIEvent::EType::kMouseMove, blank);
                    const bool hover_after_exit = button->IsHovered();
                    send(UIEvent::EType::kMouseUp, blank);
                    animations.Tick(0.2f);
                    std::cout << "Pointer release theme=" << theme_index << " case=" << case_index << " hover_after_exit=" << hover_after_exit
                              << " hover_after_up=" << button->IsHovered() << " pressed_after_up=" << button->IsPressed() << '\n';
                    Require(!button->IsHovered() && !button->IsPressed(), "captured move outside then release must clear Hovered and Pressed");
                    Require(outside_moves == 1u && activations == 0u && manager->_capture_target == nullptr,
                            "outside move retains drag delivery; outside release cancels click and releases capture");
                    Require(button->GetVisualState() == EUIVisualState::kFocused && Near(button->GetPresentedVisual()->_background._tint.r, 0.7f),
                            "outside release returns to retained focus style instead of stale hover or pressed color");
                    for (u32 repeat = 0u; repeat < 5u; ++repeat)
                    {
                        send(UIEvent::EType::kMouseMove, inside);
                        send(UIEvent::EType::kMouseDown, inside);
                        send(UIEvent::EType::kMouseMove, {240.0f, 36.0f});
                        Require(!button->IsHovered() && button->IsPressed() && other->IsHovered() && !other->IsPressed(),
                                "capture preserves pressed owner while hover moves to the hit sibling");
                        send(UIEvent::EType::kMouseUp, {240.0f, 36.0f});
                        Require(!button->IsPressed() && activations == repeat && manager->_capture_target == nullptr,
                                "release over another button never activates the original button");
                        send(UIEvent::EType::kMouseMove, inside);
                        send(UIEvent::EType::kMouseDown, inside);
                        send(UIEvent::EType::kMouseMove, blank);
                        send(UIEvent::EType::kMouseMove, inside);
                        send(UIEvent::EType::kMouseUp, inside);
                        Require(button->IsHovered() && !button->IsPressed() && activations == repeat + 1u,
                                "drag out and back in then release activates once and preserves hover");
                        send(UIEvent::EType::kMouseMove, blank);
                    }
                    send(UIEvent::EType::kMouseMove, inside);
                    send(UIEvent::EType::kMouseDown, inside);
                    send(UIEvent::EType::kMouseMove, {450.0f, 200.0f});
                    send(UIEvent::EType::kMouseUp, {450.0f, 200.0f});
                    Require(!button->IsHovered() && !button->IsPressed() && activations == 5u && manager->_capture_target == nullptr,
                            "release without any hit target clears capture and never clicks");
                    auto *slider = root->AddChild<Slider>();
                    slider->GetSlotAs<CanvasSlot>().Position({20.0f, 100.0f}).Size({120.0f, 24.0f});
                    widget->Update(0.0f);
                    send(UIEvent::EType::kMouseMove, {60.0f, 112.0f});
                    send(UIEvent::EType::kMouseDown, {60.0f, 112.0f});
                    send(UIEvent::EType::kMouseMove, {175.0f, 112.0f});
                    Require(slider->IsPressed() && !slider->IsHovered() && Near(slider->GetValue(), 1.0f),
                            "Slider keeps captured dragging outside its bounds without becoming hovered");
                    send(UIEvent::EType::kMouseMove, {0.0f, 112.0f});
                    Require(Near(slider->GetValue(), 0.0f), "captured Slider still clamps at the opposite endpoint");
                    send(UIEvent::EType::kMouseUp, {0.0f, 112.0f});
                    Require(!slider->IsPressed() && !slider->IsHovered() && manager->_capture_target == nullptr,
                            "Slider releases capture and interaction state outside its bounds");
                    animations.Tick(0.2f);
                }
                catch (...) { cleanup(); throw; }
                cleanup();
            }
        }
        std::cout << "Widget pointer routing Light/Dark Button/IconButton instant/transition, cancel/reenter/sibling/outside-root PASS\n";
    }

    void RemoveM2ThemeFields(rapidjson::Value &node)
    {
        if (node.IsObject())
        {
            for (auto member = node.MemberBegin(); member != node.MemberEnd();)
            {
                const String key(member->name.GetString(), member->name.GetStringLength());
                if (key == "_transition" || key == "_opacity")
                    member = node.EraseMember(member);
                else
                {
                    RemoveM2ThemeFields(member->value);
                    ++member;
                }
            }
        }
        else if (node.IsArray())
            for (auto &item : node.GetArray())
                RemoveM2ThemeFields(item);
    }

    Color ThemeColorStorageOracle(Color original, const rapidjson::Value &stored, u32 theme_index)
    {
        Require(stored.IsArray() && stored.Size() == 4u, "Theme color JSON must contain four sRGB components");
        // JsonArchive.cpp Save/SaveToString explicitly limits its writer to four decimal places.
        // Decode the actual stored numbers with an independent double-precision transfer function;
        // do not apply the animation's linear-space tolerance across this lossy sRGB codec.
        constexpr f64 kStorageStep = 0.0001;
        constexpr f64 kFloatRounding = 8.0 * std::numeric_limits<f32>::epsilon();
        Color expected;
        const auto previous_precision = std::cout.precision(9);
        std::cout << "Theme color codec theme=" << theme_index;
        for (u32 component = 0u; component < 4u; ++component)
        {
            Require(stored[component].IsNumber(), "Theme color storage component must be numeric");
            const f64 source = original[component];
            const f64 encoded = stored[component].GetDouble();
            const f64 srgb = component == 3u ? source : source <= 0.0031308 ? source * 12.92 :
                                                                            1.055 * std::pow(source, 1.0 / 2.4) - 0.055;
            Require(std::abs(encoded - srgb) <= kStorageStep + kFloatRounding, "sRGB storage error exceeds four-decimal codec precision");
            const f64 linear = component == 3u ? encoded : encoded <= 0.04045 ? encoded / 12.92 :
                                                                                std::pow((encoded + 0.055) / 1.055, 2.4);
            expected[component] = static_cast<f32>(linear);
            std::cout << " c" << component << "(original=" << source << ",stored=" << encoded << ",decoded=" << linear << ')';
        }
        std::cout << '\n';
        std::cout.precision(previous_precision);
        return expected;
    }

    void RequireStoredThemeColor(Color actual, Color expected, u32 theme_index)
    {
        constexpr f32 kFloatRounding = 8.0f * std::numeric_limits<f32>::epsilon();
        const auto previous_precision = std::cout.precision(9);
        std::cout << "Theme restored color theme=" << theme_index << " rgba=" << actual.r << ',' << actual.g << ',' << actual.b << ',' << actual.a << '\n';
        std::cout.precision(previous_precision);
        for (u32 component = 0u; component < 4u; ++component)
        {
            if (std::abs(actual[component] - expected[component]) > kFloatRounding)
                std::cerr << "Theme color decode mismatch theme=" << theme_index << " component=" << component <<
                             " actual=" << actual[component] << " independent_expected=" << expected[component] << '\n';
            Require(std::abs(actual[component] - expected[component]) <= kFloatRounding,
                    "Theme Color decode must match independent inverse transfer of stored sRGB values");
        }
    }

    void CheckThemeAnimationSerialization()
    {
        const String name = "theme";
        for (u32 theme_index = 0u; theme_index < 2u; ++theme_index)
        {
            UITheme theme = theme_index == 0u ? UITheme::DefaultDark() : UITheme::DefaultLight();
            theme._button_style._transition = MakeAnimationTransition(0.135f);
            theme._button_style._hovered._opacity = 0.65f;
            const Color original = theme._button_style._hovered._content_color;
            JsonArchive writer;
            SerializerWrapper<UITheme>::Serialize(&theme, writer, &name);
            const String serialized = writer.SaveToString();
            rapidjson::Document stored_theme;
            stored_theme.Parse(serialized.data(), serialized.size());
            Require(!stored_theme.HasParseError() && stored_theme.HasMember("theme"), "serialized Theme JSON must expose root object");
            const auto &stored_color = stored_theme["theme"]["_button_style"]["_hovered"]["_content_color"];
            const Color expected_color = ThemeColorStorageOracle(original, stored_color, theme_index);
            JsonArchive reader;
            Require(reader.LoadFromString(serialized), "M2 Theme JSON must parse");
            UITheme restored;
            SerializerWrapper<UITheme>::Deserialize(&restored, reader, &name);
            const auto &transition = restored._button_style._transition;
            Require(Near(transition._duration, 0.135f) && transition._ease == static_cast<u32>(EUIEase::kLinear) &&
                            transition._property_mask == theme._button_style._transition._property_mask &&
                            Near(restored._button_style._hovered._opacity, 0.65f), "Theme transition fields and opacity roundtrip through generated serialization");
            RequireStoredThemeColor(restored._button_style._hovered._content_color, expected_color, theme_index);

            rapidjson::Document old_theme;
            old_theme.Parse(serialized.data(), serialized.size());
            Require(!old_theme.HasParseError(), "old Theme fixture must parse");
            RemoveM2ThemeFields(old_theme);
            rapidjson::StringBuffer old_json;
            rapidjson::Writer<rapidjson::StringBuffer> old_writer(old_json);
            Require(old_theme.Accept(old_writer), "old Theme fixture must serialize");
            const String old_serialized(old_json.GetString(), old_json.GetSize());
            Require(old_serialized.find("\"_transition\"") == String::npos && old_serialized.find("\"_opacity\"") == String::npos,
                    "old Theme fixture excludes all newly introduced M2 fields");
            JsonArchive old_reader;
            Require(old_reader.LoadFromString(old_serialized), "old Theme compatibility JSON must parse");
            UITheme old_restored;
            SerializerWrapper<UITheme>::Deserialize(&old_restored, old_reader, &name);
            Require(old_restored._button_style._transition._duration == 0.0f && old_restored._button_style._transition._property_mask == 0u &&
                            old_restored._button_style._normal._opacity == 1.0f && old_restored._button_style._hovered._opacity == 1.0f,
                    "old Light/Dark Theme defaults to disabled transitions and opacity one");
            RequireStoredThemeColor(old_restored._button_style._hovered._content_color, expected_color, theme_index);
        }
        UIControlVisual visual;
        UIControlVisualOverride local;
        local.SetOpacity(0.35f);
        local.ApplyTo(visual);
        Require(Near(visual._opacity, 0.35f), "visual local opacity override reaches resolved visual");
        std::cout << "Light/Dark Theme transition/opacity roundtrip, old Theme defaults and linear color storage PASS\n";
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
        root->SetOpacity(0.6f);
        retained_child->Translate({30.0f, 20.0f});
        retained_child->Scale({1.5f, 0.5f});
        retained_child->Rotate(10.0f);
        retained_child->SetOpacity(0.4f);
        const auto root_handle = animations.To(root.get(), EUIAnimProperty::kTranslationOffset, Vector2f(20.0f, 10.0f), 1.0f);
        const auto child_handle = animations.To(retained_child.get(), EUIAnimProperty::kScaleMultiplier, Vector2f(2.0f, 3.0f), 1.0f);
        const auto opacity_handle = animations.To(root.get(), EUIAnimProperty::kOpacityMultiplier, 0.0f, 1.0f);
        animations.Tick(0.5f);
        Require(Near(root->GetAnimatedTranslationOffset(), {10.0f, 5.0f}) &&
                        Near(retained_child->GetAnimatedScaleMultiplier(), {1.5f, 2.0f}) && Near(root->GetAnimatedOpacityMultiplier(), 0.5f),
                "serialization fixture must contain active nonneutral presentation");
        const String name = "root";
        JsonArchive writer;
        SerializerWrapper<Canvas>::Serialize(root.get(), writer, &name);
        const String serialized = writer.SaveToString();
        Require(serialized.find("_presentation") == String::npos && serialized.find("_translation_offset") == String::npos &&
                        serialized.find("_scale_multiplier") == String::npos && serialized.find("_opacity_multiplier") == String::npos,
                "runtime presentation must be absent from serialized fields");
        JsonArchive reader;
        Require(reader.LoadFromString(serialized), "animated root JSON must parse");
        SerializerWrapper<Canvas>::Deserialize(root.get(), reader, &name);
        widget.PostDeserialize();
        Require(!animations.IsPlaying(root_handle) && !animations.IsPlaying(child_handle) && !animations.IsPlaying(opacity_handle) &&
                        animations.ActiveCount() == 0u,
                "same object reload must cancel root and old subtree animation handles");
        Require(retained_child->GetParent() == nullptr && retained_child->GetOwningWidget() == nullptr,
                "same object reload must detach externally retained old children");
        Require(root->GetChildren().size() == 1u && root->ChildAt(0u) != retained_child.get(), "reload must create a fresh serialized child");
        auto *restored_child = root->ChildAt(0u);
        Require(Near(root->GetOpacity(), 0.6f) && Near(restored_child->GetOpacity(), 0.4f) &&
                        root->GetAnimatedOpacityMultiplier() == 1.0f && restored_child->GetAnimatedOpacityMultiplier() == 1.0f,
                "reload preserves base opacity and resets runtime multiplier");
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

    void CheckRuntimePopupLifecycle()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        const size_t initial_widgets = manager->_widgets.size();
        Require(manager->GetPopupWidget() == nullptr && animations.ActiveCount() == 0u, "Popup fixture starts without live popups or animations");
        UIPopupTransition transition;
        transition._enter_duration = 0.2f;
        transition._exit_duration = 0.1f;
        transition._ease = EUIEase::kLinear;
        auto content = []
        {
            auto root = MakeRef<Border>();
            root->GetSlot()->Size({160.0f, 80.0f});
            return root;
        };
        auto show = [&](Ref<UIElement> root, std::function<void()> closed, u64 group = 0u, bool modal = false)
        {
            manager->ShowPopupAt(20.0f, 20.0f, root, std::move(closed), nullptr, modal, false, group, transition);
            auto *widget = manager->GetPopupWidget();
            Require(widget != nullptr, "Show creates a registered popup");
            widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
            return widget;
        };
        auto drain = [&]
        {
            animations.Tick(1.0f);
            manager->Update(0.0f);
            Require(manager->GetPopupWidget() == nullptr && animations.ActiveCount() == 0u && manager->_widgets.size() == initial_widgets,
                    "closed popup returns stack, widget ownership and animations to baseline");
        };
        u32 callbacks = 0u;
        std::vector<u32> order;
        try
        {
            auto legacy_root = content();
            auto *legacy_button = legacy_root->AddChild<Button>("Legacy focus");
            u32 legacy_focus_lost = 0u;
            legacy_button->_on_focus_lost += [&] { ++legacy_focus_lost; };
            manager->ShowPopupAt(20.0f, 20.0f, legacy_root, [&] { ++callbacks; });
            manager->SetFocus(legacy_button);
            manager->HidePopup();
            Require(callbacks == 1u && manager->GetPopupWidget() == nullptr, "legacy Popup close and callback remain synchronous");
            Require(legacy_focus_lost == 0u && !legacy_button->IsFocused() && manager->GetFocusedElement() == nullptr,
                    "legacy close clears focus state without adding a previously absent FocusLost callback");
            manager->Update(0.0f);

            auto root = content();
            auto *button = root->AddChild<Button>("Close guard");
            auto *popup = show(root, [&] { ++callbacks; });
            Weak<Widget> weak_popup;
            for (const auto &widget : manager->_widgets)
                if (widget.get() == popup) weak_popup = widget;
            auto *presentation = popup->Root();
            Require(Near(presentation->GetAnimatedOpacityMultiplier(), 0.0f) &&
                            Near(presentation->GetAnimatedTranslationOffset(), {0.0f, transition._enter_offset}),
                    "enter starting opacity and offset are present before the first render");
            animations.Tick(0.1f);
            Require(Near(presentation->GetAnimatedOpacityMultiplier(), 0.5f) &&
                            Near(presentation->GetAnimatedTranslationOffset(), {0.0f, transition._enter_offset * 0.5f}),
                    "enter midpoint follows independent linear opacity and offset oracle");
            popup->Update(0.0f);
            manager->SetFocus(button);
            manager->_capture_target = button;
            manager->_hover_target = button;
            button->SetHovered(true);
            button->SetPressed(true);
            u32 clicks = 0u;
            button->OnMouseClick() += [&](UIEvent &) { ++clicks; };
            manager->HidePopup();
            manager->HidePopup();
            manager->HidePopup();
            Require(manager->GetPopupWidget() == popup && !popup->_is_receive_event && callbacks == 1u &&
                            manager->_capture_target == nullptr && manager->_focus_target == nullptr && manager->_hover_target == nullptr,
                    "Closing remains drawable, gates input, releases interaction state and defers exactly one callback");
            Require(!button->IsHovered() && !button->IsPressed() && !button->IsFocused(),
                    "Closing clears actual retained element Hovered, Pressed and Focused flags, not just Manager pointers");
            Require(Near(presentation->GetAnimatedOpacityMultiplier(), 0.5f) &&
                            Near(presentation->GetAnimatedTranslationOffset().y, transition._enter_offset * 0.5f),
                    "close at enter midpoint replaces from current presentation without jumping");
            UIEvent released;
            released._type = UIEvent::EType::kMouseUp;
            released._key_code = EKey::kLBUTTON;
            released._mouse_position = {30.0f, 30.0f};
            popup->OnEvent(released);
            Require(clicks == 0u && !released._is_handled, "Closing Widget refuses direct event dispatch as well as layer hit testing");
            animations.Tick(0.05f);
            Require(Near(presentation->GetAnimatedOpacityMultiplier(), 0.25f) &&
                            Near(presentation->GetAnimatedTranslationOffset().y, (transition._enter_offset * 0.5f + transition._exit_offset) * 0.5f),
                    "exit midpoint continues from interrupted enter values");
            animations.Tick(0.1f);
            Require(callbacks == 2u && manager->GetPopupWidget() == nullptr, "repeated Hide finalizes and calls back exactly once");
            manager->Update(0.0f);
            Require(weak_popup.expired() && root->GetOwningWidget() == nullptr, "deferred destroy releases widget and detaches externally retained content");
            drain();

            const u64 group = manager->CreatePopupGroup();
            show(content(), [&] { order.push_back(1u); }, group);
            show(content(), [&] { order.push_back(2u); }, group);
            auto *child_popup = manager->GetPopupWidget();
            Require(manager->IsPointInsidePopupGroup(group, {25.0f, 25.0f}), "popup group retains parent/child hit region");
            manager->HidePopupGroup(group);
            manager->HidePopupGroup(group);
            Require(order.empty() && !child_popup->_is_receive_event, "group close requests are idempotent and defer animated callbacks");
            drain();
            Require(order == std::vector<u32>({2u, 1u}), "equal-duration group exits preserve topmost-first callback order");

            order.clear();
            auto *parent_popup = show(content(), [&] { order.push_back(1u); }, group);
            show(content(), [&] { order.push_back(2u); }, group);
            manager->HidePopup();
            auto *closing_child = manager->GetPopupWidget();
            manager->HidePopup();
            manager->HidePopup();
            Require(manager->GetPopupWidget() == closing_child && !closing_child->_is_receive_event && parent_popup->_is_receive_event,
                    "repeated Hide on the same Closing submenu cannot close the still-interactive parent below it");
            animations.Tick(1.0f);
            manager->Update(0.0f);
            Require(manager->GetPopupWidget() == parent_popup && order == std::vector<u32>({2u}) &&
                            manager->IsPointInsidePopupGroup(group, {25.0f, 25.0f}),
                    "closing the top submenu preserves its parent and group hit region");
            manager->HidePopupGroup(group);
            drain();
            Require(order == std::vector<u32>({2u, 1u}), "remaining parent closes once after its submenu");

            for (u32 cancellation_mode = 0u; cancellation_mode < 6u; ++cancellation_mode)
            {
                auto *cancelled = show(content(), nullptr);
                if (cancellation_mode % 2u != 0u) manager->HidePopup();
                if (cancellation_mode / 2u == 0u) animations.CancelWidget(cancelled);
                else if (cancellation_mode / 2u == 1u) animations.CancelAll(cancelled->Root());
                else cancelled->AddToWidget(MakeRef<Canvas>()); // Replacing the owning root detaches and cancels the old presentation target.
                manager->Update(0.0f);
                Require(manager->GetPopupWidget() == nullptr && animations.ActiveCount() == 0u,
                        "CancelWidget, CancelAll and root replacement during opening/closing finalize without orphan entries");
                drain();
            }

            show(content(), [&] { ++callbacks; }, 0u, true);
            Require(manager->GetModalPopupWidget() == manager->GetPopupWidget() && animations.ActiveCount() == 0u,
                    "Modal retains legacy blocking and ignores opt-in animation");
            manager->HidePopup();
            Require(callbacks == 3u && manager->GetModalPopupWidget() == nullptr, "Modal close remains synchronous");
            drain();

            for (u32 close_mode = 0u; close_mode < 3u; ++close_mode)
            {
                auto retained = content();
                auto *closing = show(retained, [&] { ++callbacks; });
                if (close_mode == 0u) manager->UnRegisterWidget(closing);
                else if (close_mode == 1u) closing->Destory();
                else manager->ClosePopups(&Application::Get().GetWindow());
                Require(callbacks == 4u + close_mode && animations.ActiveCount() == 0u && manager->GetPopupWidget() == nullptr,
                        "unregister, Widget destruction and host-window close synchronously finalize without future frames");
                drain();
            }

            show(content(), [&]
            {
                ++callbacks;
                manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++callbacks; });
                manager->HidePopup();
            });
            manager->HidePopup();
            drain();
            Require(callbacks == 8u, "final close callback may reenter Show and Hide without stale entry or double callback");

            show(content(), [&]
            {
                ++callbacks;
                manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++callbacks; });
            });
            manager->ClosePopups(&Application::Get().GetWindow());
            Require(callbacks == 9u, "forced host close rejects callback reopen rather than orphaning a popup");
            drain();

            // Exercise the actual menu ESC delegate, which is independent of popup transition configuration.
            MenuEntry entry;
            entry._label = "ESC regression";
            Menu::ShowAt(Vector2f(20.0f, 20.0f), Vector<MenuEntry>{entry});
            auto *menu = manager->GetPopupWidget();
            Require(menu != nullptr && manager->GetFocusedElement() != nullptr, "Menu requests keyboard focus");
            menu->Update(0.0f);
            KeyPressedEvent escape(EKey::kESCAPE, 0);
            escape._window = &Application::Get().GetWindow();
            UILayer layer;
            layer.OnEvent(escape);
            Require(escape.Handled() && manager->GetPopupWidget() == nullptr, "real UILayer/Menu ESC route synchronously closes the default menu group");
            drain();
            std::cout << "Popup legacy/enter/interrupted-exit/Hide x3/group/modal/input/reentry/forced-close/Menu ESC lifecycle PASS\n";
        }
        catch (...) { manager->ClosePopups(); manager->Update(0.0f); throw; }
    }

    void CheckRuntimePopupRoutes()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        auto *main_window = &Application::Get().GetWindow();
        const size_t initial_widgets = manager->_widgets.size();
        Scope<Window> host;
        u32 outside_callbacks = 0u;
        u32 main_callbacks = 0u;
        u32 host_callbacks = 0u;
        u32 group_callbacks = 0u;
        u64 group = 0u;
        Widget *reopened = nullptr;
        auto content = []
        {
            auto root = MakeRef<Border>();
            root->GetSlot()->Size({160.0f, 80.0f});
            root->AddChild<Button>("Route target");
            return root;
        };
        try
        {
            host = WindowFactory::Create("UI Popup routing hidden host", 800u, 400u, kWindow_Hidden);
            Require(host != nullptr, "hidden native host creation succeeds");
            // Keep the native cursor outside this test-owned client area without moving the user's pointer.
            host->SetPosition(-30000, -30000);
            Require(Render::RenderTexture::WindowBackBuffer(host.get()) == nullptr, "routing-only host must not create a GPU swapchain");
            UILayer layer;
            Require(!InputRouteState::Get().IsMouseCaptured(), "outside route fixture starts without unrelated input-layer capture");
            for (u32 animated = 0u; animated < 2u; ++animated)
            {
                UIPopupTransition transition;
                if (animated != 0u) transition._enter_duration = transition._exit_duration = 0.1f;
                auto root = content();
                auto *target = root->ChildAt(0u);
                manager->ShowPopupAt(20.0f, 20.0f, root, [&] { ++outside_callbacks; }, host.get(), false, false, 0u, transition);
                auto *popup = manager->GetPopupWidget();
                animations.Tick(1.0f);
                popup->Update(0.0f);
                const auto target_rect = target->GetArrangeRect();
                const Vector2f inside{target_rect.x + target_rect.z * 0.5f, target_rect.y + target_rect.w * 0.5f};
                for (const auto type : {UIEvent::EType::kMouseMove, UIEvent::EType::kMouseDown})
                {
                    UIEvent event;
                    event._type = type;
                    event._key_code = EKey::kLBUTTON;
                    event._mouse_position = inside;
                    popup->OnEvent(event);
                }
                Require(target->IsHovered() && target->IsPressed() && manager->_capture_target == target,
                        "production Widget hit/capture routing establishes actual hovered and pressed flags");
                const auto outside_position = Input::GetMousePosAccurate(host.get());
                Require(!popup->IsHover(outside_position), "actual platform mouse position is outside the hidden popup");
                MouseButtonReleasedEvent release(EKey::kLBUTTON);
                release._window = host.get();
                layer.OnEvent(release); // Real external-click close branch, including its stale capture snapshot handling.
                Require(manager->_capture_target == nullptr && manager->_focus_target == nullptr && manager->_hover_target == nullptr &&
                                !target->IsHovered() && !target->IsPressed() && !target->IsFocused(),
                        "UILayer external release closes popup and clears actual retained input state");
                if (animated != 0u)
                    Require(manager->GetPopupWidget() == popup && !popup->_is_receive_event && outside_callbacks == 1u,
                            "external release begins opt-in exit while preserving its drawable widget");
                else Require(manager->GetPopupWidget() == nullptr && outside_callbacks == 1u,
                             "default external release retains synchronous close/callback behavior");
                animations.Tick(1.0f);
                manager->Update(0.0f);
                Require(manager->GetPopupWidget() == nullptr && outside_callbacks == animated + 1u,
                        "default and animated external-click paths each invoke callback once");
            }

            manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++main_callbacks; }, main_window);
            auto *main_popup = manager->GetPopupWidget();
            manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++host_callbacks; }, host.get());
            manager->ClosePopups(host.get());
            Require(host_callbacks == 1u && main_callbacks == 0u && manager->GetPopupWidget() == main_popup &&
                            main_popup->_is_receive_event && main_popup->Parent() == main_window,
                    "forced close selects only its host and preserves the other window's interactive popup");
            host.reset();
            Require(manager->GetPopupWidget() == main_popup && main_callbacks == 0u,
                    "destroying the closed hidden native host leaves the main-window popup intact");
            manager->ClosePopups(main_window);
            Require(main_callbacks == 1u && manager->GetPopupWidget() == nullptr, "remaining main-window popup closes once");

            group = manager->CreatePopupGroup();
            manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++group_callbacks; }, nullptr, false, false, group);
            manager->ShowPopupAt(20.0f, 20.0f, content(), [&]
            {
                ++group_callbacks;
                manager->ShowPopupAt(20.0f, 20.0f, content(), [&] { ++group_callbacks; }, nullptr, false, false, group);
                reopened = manager->GetPopupWidget();
            }, nullptr, false, false, group);
            manager->HidePopupGroup(group);
            Require(group_callbacks == 2u && reopened != nullptr && manager->GetPopupWidget() == reopened && reopened->_is_receive_event,
                    "group close snapshots original identities and preserves a same-group popup reopened by a synchronous callback");
            manager->HidePopupGroup(group);
            Require(group_callbacks == 3u && manager->GetPopupWidget() == nullptr, "reopened group member closes once on the next explicit request");
            manager->Update(0.0f);
            Require(animations.ActiveCount() == 0u && manager->_widgets.size() == initial_widgets,
                    "external routes, native host teardown and callback reopen leave no widgets or animations");
            std::cout << "UILayer default/animated outside release, selective cross-window close and group callback reopen snapshot PASS\n";
        }
        catch (...) { manager->ClosePopups(); manager->Update(0.0f); host.reset(); throw; }
    }

    void CheckRuntimePopupReentrancy()
    {
        auto *manager = UIManager::Get();
        auto &animations = manager->Animations();
        const size_t initial_widgets = manager->_widgets.size();
        u32 focus_lost = 0u;
        u32 callbacks = 0u;
        u32 releases = 0u;
        u32 clicks = 0u;
        auto preview = MakeRef<Widget>();
        auto cleanup = [&]
        {
            manager->ClosePopups();
            manager->Update(0.0f);
            manager->UnRegisterWidget(preview.get());
        };
        try
        {
            auto preview_root = MakeRef<Canvas>();
            auto *preview_button = preview_root->AddChild<Button>("Designer forwarding");
            preview_button->GetSlotAs<CanvasSlot>().Position({20.0f, 20.0f}).Size({160.0f, 40.0f});
            preview_button->OnMouseClick() += [&](UIEvent &) { ++clicks; };
            preview->SetSize({240.0f, 100.0f});
            preview->AddToWidget(preview_root);
            preview->_is_receive_event = false;
            manager->RegisterWidget(preview);
            preview->Update(0.0f);
            for (const auto type : {UIEvent::EType::kMouseMove, UIEvent::EType::kMouseDown, UIEvent::EType::kMouseUp})
            {
                UIEvent event;
                event._type = type;
                event._key_code = EKey::kLBUTTON;
                event._mouse_position = {60.0f, 36.0f};
                preview->OnEvent(event);
            }
            Require(clicks == 1u, "normal Widget with global routing disabled still accepts explicit designer-style OnEvent forwarding");
            manager->UnRegisterWidget(preview.get());

            for (u32 mutation = 0u; mutation < 3u; ++mutation)
            {
                focus_lost = callbacks = 0u;
                auto root = MakeRef<Border>();
                root->GetSlot()->Size({160.0f, 80.0f});
                auto *target = root->AddChild<Button>("Focus lost mutation");
                auto *content_ptr = root.get();
                UIPopupTransition transition;
                transition._exit_duration = 0.1f;
                manager->ShowPopupAt(20.0f, 20.0f, root, [&] { ++callbacks; }, nullptr, false, false, 0u, transition);
                auto *popup = manager->GetPopupWidget();
                target->_on_focus_lost += [&, popup, content_ptr, mutation]
                {
                    ++focus_lost;
                    if (mutation == 0u) popup->Destory();
                    else if (mutation == 1u) popup->Root()->RemoveChild(content_ptr);
                    else popup->AddToWidget(MakeRef<Canvas>());
                };
                manager->SetFocus(target);
                root.reset(); // Only the popup owns this tree when FocusLost mutates or destroys it.
                manager->HidePopup();
                animations.Tick(1.0f);
                manager->Update(0.0f);
                Require(focus_lost == 1u && callbacks == 1u && manager->GetPopupWidget() == nullptr && animations.ActiveCount() == 0u,
                        "FocusLost may destroy Widget, detach content or replace its root during Closing without double callback or orphan animation");
            }

            for (u32 mutation = 0u; mutation < 2u; ++mutation)
            {
                callbacks = releases = 0u;
                const u64 first_group = manager->CreatePopupGroup();
                auto first = MakeRef<Border>();
                first->GetSlot()->Size({160.0f, 80.0f});
                auto probe = MakeRef<ReleaseProbe>();
                probe->_on_release = [&, mutation]
                {
                    ++releases;
                    if (mutation == 0u) manager->HidePopup();
                    else manager->ClosePopups();
                };
                first->OnMouseClick() += [probe](UIEvent &) {};
                manager->ShowPopupAt(20.0f, 20.0f, first, [&] { ++callbacks; }, nullptr, false, false, first_group);
                Weak<Widget> first_widget;
                for (const auto &widget : manager->_widgets)
                    if (widget.get() == manager->GetPopupWidget()) first_widget = widget;
                auto second = MakeRef<Border>();
                second->GetSlot()->Size({160.0f, 80.0f});
                manager->ShowPopupAt(200.0f, 20.0f, second, [&] { ++callbacks; });
                Weak<Widget> second_widget;
                for (const auto &widget : manager->_widgets)
                    if (widget.get() == manager->GetPopupWidget()) second_widget = widget;
                first.reset();
                second.reset();
                probe.reset();
                manager->HidePopupGroup(first_group);
                Require(callbacks == 1u && releases == 0u && !first_widget.expired(),
                        "first popup is pending destruction and its delegate capture stays owned until Manager Update");
                manager->Update(0.0f); // Root/delegate destruction reenters Hide or force-close and changes the pending queue.
                Require(releases == 1u && callbacks == 2u && manager->GetPopupWidget() == nullptr && first_widget.expired(),
                        "pending root capture destruction may reenter popup close and finalize both widgets exactly once");
                manager->Update(0.0f);
                Require(second_widget.expired() && animations.ActiveCount() == 0u && manager->_widgets.size() == initial_widgets,
                        "reentrant deferred destroy queues fully drain without residual ownership or handles");
            }
            cleanup();
            std::cout << "Designer manual forwarding, FocusLost tree mutations and pending delegate-release close reentry PASS\n";
        }
        catch (...) { cleanup(); throw; }
    }

    struct RenderSamples
    {
        std::vector<double> _frame_wall;
        std::vector<double> _layout;
        std::vector<double> _widget_updates;
        std::vector<double> _cache_hits;
        std::vector<double> _cache_misses;
        std::vector<double> _paint_build;
        std::vector<double> _animation_tick;
        std::vector<double> _animation_active;
        std::vector<double> _animation_evaluated;
        std::vector<double> _animation_samples;
        std::vector<double> _animation_wakes;
        std::vector<double> _texture_hits;
        std::vector<double> _texture_misses;

        void Add(double elapsed, const UIRenderStats &stats, const UIAnimationStats &animation_stats)
        {
            _frame_wall.push_back(elapsed);
            _layout.push_back(static_cast<double>(stats._ui_layout_count));
            _widget_updates.push_back(static_cast<double>(stats._ui_widget_update_executed_count));
            _cache_hits.push_back(static_cast<double>(stats._ui_cache_hit_count));
            _cache_misses.push_back(static_cast<double>(stats._ui_cache_miss_count));
            _paint_build.push_back(stats._ui_paint_build_time);
            _animation_tick.push_back(animation_stats._tick_time_ms);
            _animation_active.push_back(static_cast<double>(animation_stats._active_count));
            _animation_evaluated.push_back(static_cast<double>(animation_stats._evaluated_count));
            _animation_samples.push_back(static_cast<double>(stats._ui_animation_sample_count));
            _animation_wakes.push_back(static_cast<double>(stats._ui_animation_widget_wake_count));
            Require(stats._ui_animation_sample_count == 1u && stats._ui_animation_evaluated_count == animation_stats._evaluated_count,
                    "renderer samples the animation clock once per UI frame and exposes matching evaluation stats");
            _texture_hits.push_back(static_cast<double>(stats._ui_texture_cache_hit_count));
            _texture_misses.push_back(static_cast<double>(stats._ui_texture_cache_miss_count));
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
            PrintSamples((label + " animation_active").c_str(), std::move(_animation_active), "count");
            PrintSamples((label + " animation_evaluated").c_str(), std::move(_animation_evaluated), "count");
            PrintSamples((label + " animation_samples").c_str(), std::move(_animation_samples), "count");
            PrintSamples((label + " animation_widget_wakes").c_str(), std::move(_animation_wakes), "count");
            PrintSamples((label + " texture_cache_hit").c_str(), std::move(_texture_hits), "count");
            PrintSamples((label + " texture_cache_miss").c_str(), std::move(_texture_misses), "count");
        }
    };

    class AlphaDrawElement final : public UIElement
    {
    public:
        std::vector<u64> _path_vertices;
    private:
        void RenderImpl(UIRenderer &renderer) override
        {
            renderer.PushScissor({10.0f, 10.0f, 140.0f, 110.0f});
            _path_vertices.clear();
            auto draw = [&](auto operation)
            {
                const u64 before = renderer.GetFrameStats()._ui_generated_vertex_count;
                operation();
                _path_vertices.push_back(renderer.GetFrameStats()._ui_generated_vertex_count - before);
            };
            UIBrush brush;
            brush._tint = Colors::kWhite;
            draw([&] { renderer.DrawQuad({20.0f, 20.0f, 20.0f, 20.0f}, brush); });
            draw([&] { renderer.DrawBorder({45.0f, 20.0f, 20.0f, 20.0f}, Matrix4x4f::Identity(), Vector4f(2.0f), Vector4f(2.0f)); });
            draw([&] { renderer.DrawLine({20.0f, 45.0f}, {65.0f, 45.0f}, 2.0f); });
            ImageDrawOptions options;
            draw([&] { renderer.DrawImage(Render::Texture::s_p_default_white, {20.0f, 50.0f, 20.0f, 20.0f}, options); });
            draw([&] { renderer.DrawText("Alpha", {20.0f, 75.0f}, 14.0f); });
            renderer.PopScissor();
        }
    };

    void CheckRuntimeOpacityRendering(SmokeApplication &app)
    {
        auto *manager = UIManager::Get();
        auto *renderer = UIRenderer::Get();
        auto widget = MakeRef<Widget>();
        widget->SetSize({300.0f, 200.0f});
        widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
        auto root = MakeRef<Canvas>();
        root->SetOpacity(0.5f);
        auto *draw_element = root->AddChild<AlphaDrawElement>();
        draw_element->SetOpacity(0.5f);
        draw_element->GetSlotAs<CanvasSlot>().Size({150.0f, 120.0f});
        widget->AddToWidget(root);
        manager->RegisterWidget(widget);
        auto cleanup = [&] { manager->UnRegisterWidget(widget.get()); };
        try
        {
            auto verify_alpha = [&](f32 alpha)
            {
                u64 vertices = 0u;
                bool clipped = false;
                for (const auto *block : renderer->GetPreparedWidgetBlocks(widget.get()))
                {
                    for (u32 vertex_index = 0u; vertex_index < block->CurrentVertNum(); ++vertex_index)
                    {
                        Require(Near(block->_color_buf[vertex_index].a, alpha), "draw vertices contain parent*child alpha exactly once");
                        ++vertices;
                    }
                    for (const auto &node : block->_nodes)
                        clipped |= node._is_custom_scissor;
                }
                Require(vertices > 0u && clipped, "alpha fixture generates actual clipped geometry");
                Require(draw_element->_path_vertices.size() == 5u &&
                                std::all_of(draw_element->_path_vertices.begin(), draw_element->_path_vertices.end(), [](u64 count) { return count > 0u; }),
                        "Quad, Border, Line, Image and Text each generate real vertices");
                return vertices;
            };
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            const u64 initial_vertices = verify_alpha(0.25f);
            for (u32 frame_index = 0u; frame_index < 6u; ++frame_index)
            {
                app.RenderUI();
                Require(verify_alpha(0.25f) == initial_vertices && renderer->GetFrameStats()._ui_cache_hit_count >= 1u,
                        "cached geometry replays without multiplying alpha again");
            }
            draw_element->SetOpacity(0.8f);
            app.RenderUI();
            verify_alpha(0.4f);
            Require(renderer->GetFrameStats()._ui_layout_count == 0u, "opacity repaint does not run layout");
            draw_element->SetOpacity(0.0f);
            app.RenderUI();
            verify_alpha(0.0f);
            draw_element->SetOpacity(0.5f);
            app.RenderUI();
            verify_alpha(0.25f);

            // A Button's visual opacity must affect both its own draw and inherited Text/Icon draws once.
            root->RemoveChild(draw_element);
            auto *button = root->AddChild<Button>("Shared");
            button->GetSlotAs<CanvasSlot>().Size({160.0f, 40.0f});
            button->SetTexture(Render::Texture::s_p_default_white);
            button->SetOpacity(0.5f);
            auto visual = MakeAnimationVisual(0.6f);
            visual._opacity = 0.5f;
            visual._border_width = Vector4f(1.0f);
            button->GetStyleOverride().SetNormal(visual);
            button->InvalidateStyle();
            const Color icon_color(0.8f, 0.7f, 0.6f, 0.55f);
            for (const auto &child : button->GetChildren())
                if (auto *image = dynamic_cast<Image *>(child.get()))
                {
                    image->GetStyleOverride().SetContentColor(icon_color);
                    image->InvalidateStyle(EStyleInvalidation::kPaintOnly);
                }
            app.RenderUI();
            bool found_background = false;
            bool found_content = false;
            bool found_border = false;
            bool found_icon = false;
            for (const auto *block : renderer->GetPreparedWidgetBlocks(widget.get()))
                for (u32 vertex_index = 0u; vertex_index < block->CurrentVertNum(); ++vertex_index)
                {
                    const auto color = block->_color_buf[vertex_index];
                    if (Near(color.r, visual._background._tint.r) && Near(color.g, visual._background._tint.g))
                    {
                        found_background = true;
                        Require(Near(color.a, visual._background._tint.a * 0.125f), "Button background uses parent*element*visual opacity");
                    }
                    if (Near(color.r, visual._content_color.r) && Near(color.g, visual._content_color.g))
                    {
                        found_content = true;
                        Require(Near(color.a, visual._content_color.a * 0.125f), "Button Text/Icon inherit visual opacity once");
                    }
                    if (Near(color.r, visual._border_color.r) && Near(color.g, visual._border_color.g))
                    {
                        found_border = true;
                        Require(Near(color.a, visual._border_color.a * 0.125f), "Button border inherits visual opacity once");
                    }
                    if (Near(color.r, icon_color.r) && Near(color.g, icon_color.g))
                    {
                        found_icon = true;
                        Require(Near(color.a, icon_color.a * 0.125f), "Button Image icon inherits parent visual opacity once");
                    }
                }
            Require(found_background && found_content && found_border && found_icon,
                    "Button fixture must contain background, Text, Image icon and border vertices");
            for (const auto &child : button->GetChildren())
                if (const auto *text = dynamic_cast<const Text *>(child.get()))
                    Require(Near(text->_color.a, visual._content_color.a), "render scope never bakes opacity permanently into child Text color");
            manager->Update(0.0f);
            std::cout << "Actual Renderer vertex alpha: nested .5*.5, Quad/Border/Line/Image/Text, clipped/cache replay and Button Text/Icon scope PASS\n";
        }
        catch (...) { cleanup(); throw; }
        cleanup();
    }

    void CheckRuntimeCacheModes(SmokeApplication &app)
    {
        auto *manager = UIManager::Get();
        auto *renderer = UIRenderer::Get();
        auto &animations = manager->Animations();
        constexpr EWidgetTextureCacheMode kModes[] = {EWidgetTextureCacheMode::kGeometry, EWidgetTextureCacheMode::kOpaqueTexture,
                                                     EWidgetTextureCacheMode::kTexture};
        constexpr const char *kLabels[] = {"geometry", "opaque_texture", "texture"};
        for (size_t mode_index = 0u; mode_index < std::size(kModes); ++mode_index)
        {
            auto widget = MakeRef<Widget>();
            // The existing opaque cache explicitly supports the toolbar at the backbuffer origin only.
            widget->Name(mode_index == 1u ? "EditorToolbar" : "UIAnimationCacheSmoke");
            widget->SetSize({300.0f, 100.0f});
            widget->SetPosition(Vector2f::kZero);
            widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
            widget->SetTextureCacheMode(kModes[mode_index]);
            auto root = MakeRef<Canvas>();
            // Opaque cache owners must retain a fully opaque surface while child controls fade.
            const Color surface_color(0.031f, 0.047f, 0.059f, 1.0f);
            auto *surface = root->AddChild<Border>();
            surface->GetSlotAs<CanvasSlot>().Size({300.0f, 100.0f});
            UIBrush surface_brush;
            surface_brush._tint = surface_color;
            surface->GetStyleOverride().SetBackground(surface_brush);
            surface->GetStyleOverride().SetBorderWidth(0.0f);
            surface->GetStyleOverride().SetCornerRadius(0.0f);
            auto *target = root->AddChild<Button>("Cache refresh");
            target->GetSlotAs<CanvasSlot>().Position({20.0f, 20.0f}).Size({180.0f, 36.0f});
            widget->AddToWidget(root);
            manager->RegisterWidget(widget);
            auto cleanup = [&] { manager->UnRegisterWidget(widget.get()); };
            try
            {
                for (u32 frame_index = 0u; frame_index < 12u; ++frame_index) app.RenderUI();
                if (mode_index != 0u)
                {
                    u32 ready_frames = 0u;
                    while (renderer->GetWidgetTextureCacheStatus(widget.get()) == EWidgetTextureCacheStatus::kGeometry && ready_frames++ < 240u)
                        app.RenderUI();
                    Require(renderer->GetWidgetTextureCacheStatus(widget.get()) != EWidgetTextureCacheStatus::kGeometry,
                            "requested representative texture cache must actually become supported; geometry fallback is not texture coverage");
                }
                auto sample = [&](const char *phase, bool active)
                {
                    RenderSamples samples;
                    f32 previous_alpha = -1.0f;
                    for (u32 frame_index = 0u; frame_index < 60u; ++frame_index)
                    {
                        const auto start = std::chrono::steady_clock::now();
                        app.RenderUI();
                        const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                        const auto &stats = renderer->GetFrameStats();
                        Require(stats._ui_layout_count == 0u && stats._ui_widget_update_executed_count == 0u,
                                "cache opacity playback and idle never run layout or Widget Update");
                        Require(stats._ui_cache_miss_count == (active ? 1u : 0u) && stats._ui_cache_hit_count == (active ? 0u : 1u),
                                "all cache modes repaint active opacity and recover geometry cache hits at idle");
                        const auto status = renderer->GetWidgetTextureCacheStatus(widget.get());
                        if (mode_index == 0u) Require(status == EWidgetTextureCacheStatus::kGeometry, "geometry mode stays on geometry path");
                        else Require(status == (active ? EWidgetTextureCacheStatus::kRepaint : EWidgetTextureCacheStatus::kHit) &&
                                             stats._ui_texture_cache_miss_count == (active ? 1u : 0u) &&
                                             stats._ui_texture_cache_hit_count == (active ? 0u : 1u),
                                     "texture modes invalidate pixels during playback and retain actual RT cache hits afterward");
                        if (active)
                        {
                            f32 alpha = -1.0f;
                            for (const auto *block : renderer->GetPreparedWidgetBlocks(widget.get()))
                                for (u32 vertex_index = 0u; vertex_index < block->CurrentVertNum(); ++vertex_index)
                                {
                                    const auto color = block->_color_buf[vertex_index];
                                    if (!Near(color.r, surface_color.r) || !Near(color.g, surface_color.g) || !Near(color.b, surface_color.b))
                                        alpha = std::max(alpha, color.a);
                                }
                            Require(alpha >= 0.0f && (previous_alpha < 0.0f || alpha < previous_alpha),
                                    "opacity playback changes actual source geometry every sampled frame rather than showing stale cached content");
                            previous_alpha = alpha;
                        }
                        else Require(animations.ActiveCount() == 0u && stats._ui_paint_build_time == 0.0f,
                                     "idle cache fixture has no live animation or paint build");
                        samples.Add(elapsed, stats, animations.Stats());
                    }
                    samples.Print(String("Runtime cache_") + kLabels[mode_index] + "_" + phase);
                };
                sample("idle", false);
                const auto handle = animations.To(target, EUIAnimProperty::kOpacityMultiplier, 0.2f, 100.0f);
                sample("active_opacity", true);
                Require(animations.Complete(handle), "cache opacity benchmark completes its live instance");
                for (u32 frame_index = 0u; frame_index < 12u; ++frame_index) app.RenderUI();
                sample("completed_idle", false);
                if (mode_index == 1u)
                {
                    animations.To(root.get(), EUIAnimProperty::kOpacityMultiplier, 0.5f, 0.0f);
                    for (u32 frame_index = 0u; frame_index < 6u; ++frame_index)
                    {
                        app.RenderUI();
                        Require(renderer->GetWidgetTextureCacheStatus(widget.get()) == EWidgetTextureCacheStatus::kGeometry,
                                "faded root cannot use an opaque composite; geometry fallback preserves its alpha even after tween completion");
                    }
                    root->ResetPresentation(EUIAnimProperty::kOpacityMultiplier);
                    for (u32 frame_index = 0u; frame_index < 12u; ++frame_index) app.RenderUI();
                    Require(renderer->GetWidgetTextureCacheStatus(widget.get()) == EWidgetTextureCacheStatus::kHit,
                            "restoring an opaque root rebuilds then recovers its real texture cache");
                }
            }
            catch (...) { cleanup(); throw; }
            cleanup();
        }
        std::cout << "Geometry/OpaqueTexture/Texture actual cache playback, vertex refresh and OnDemand recovery PASS\n";
    }

    void CheckRuntimePopupRendering(SmokeApplication &app)
    {
        auto *manager = UIManager::Get();
        auto *renderer = UIRenderer::Get();
        auto &animations = manager->Animations();
        const size_t initial_widgets = manager->_widgets.size();
        UIPopupTransition transition;
        transition._enter_duration = 0.15f;
        transition._exit_duration = 0.1f;
        u32 callbacks = 0u;
        RenderSamples active_samples;
        RenderSamples completed_samples;
        constexpr EWidgetTextureCacheMode kModes[] = {EWidgetTextureCacheMode::kGeometry, EWidgetTextureCacheMode::kOpaqueTexture,
                                                     EWidgetTextureCacheMode::kTexture};
        try
        {
            for (u32 iteration = 0u; iteration < 10u; ++iteration)
            {
                auto root = MakeRef<Border>();
                root->GetSlot()->Size({180.0f, 80.0f});
                root->AddChild<Button>("Animated Popup");
                manager->ShowPopupAt(30.0f, 30.0f, root, [&] { ++callbacks; }, nullptr, false, false, 0u, transition);
                auto *popup = manager->GetPopupWidget();
                popup->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
                popup->SetTextureCacheMode(kModes[iteration % std::size(kModes)]);
                Weak<Widget> weak_popup;
                for (const auto &widget : manager->_widgets) if (widget.get() == popup) weak_popup = widget;
                for (u32 frame_index = 0u; frame_index < 30u; ++frame_index)
                {
                    const auto start = std::chrono::steady_clock::now();
                    app.RenderUI();
                    Require(renderer->GetWidgetTextureCacheStatus(popup) == EWidgetTextureCacheStatus::kGeometry,
                            "Popup texture-cache requests use the documented geometry fallback");
                    active_samples.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                                       renderer->GetFrameStats(), animations.Stats());
                }
                Require(animations.ActiveCount() == 0u && !popup->NeedsUpdate() && renderer->GetFrameStats()._ui_cache_hit_count == 1u,
                        "opened Popup settles to OnDemand sleep and geometry cache hits in all requested modes");
                manager->HidePopup();
                manager->HidePopup();
                manager->HidePopup();
                for (u32 frame_index = 0u; frame_index < 20u; ++frame_index) app.RenderUI();
                manager->Update(0.0f);
                Require(callbacks == iteration + 1u && weak_popup.expired() && manager->GetPopupWidget() == nullptr &&
                                animations.ActiveCount() == 0u && manager->_widgets.size() == initial_widgets,
                        "each rendered Popup exits once, releases widget/pending ownership and leaves no live handles");
                for (u32 frame_index = 0u; frame_index < 6u; ++frame_index)
                {
                    const auto start = std::chrono::steady_clock::now();
                    app.RenderUI();
                    const auto &stats = renderer->GetFrameStats();
                    Require(stats._ui_layout_count == 0u && stats._ui_widget_update_executed_count == 0u && stats._ui_paint_build_time == 0.0f,
                            "completed Popup leaves no continuing layout, Widget Update or paint build");
                    completed_samples.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(),
                                          stats, animations.Stats());
                }
            }
            active_samples.Print("Runtime popup_10_enter_and_open");
            completed_samples.Print("Runtime popup_10_completed_idle");
            std::cout << "10 rendered Popup Enter/Exit, three requested cache modes, callback once and complete ownership recovery PASS\n";
        }
        catch (...) { manager->ClosePopups(); manager->Update(0.0f); throw; }
    }

    class ScaleTextDrawElement final : public UIElement
    {
    public:
        Render::TextLayoutResult _layout;
        Render::Font *_font = nullptr;
        Matrix4x4f _draw_matrix = Matrix4x4f::Identity();
        Vector2f _draw_position{13.37f, 21.63f};
        void RenderImpl(UIRenderer &renderer) override
        {
            renderer.DrawTextLayout(_layout, _draw_position, _draw_matrix, 12.0f, Colors::kWhite, Vector2f::kOne, _font);
        }
    };

    void CheckRuntimeTextScaleRendering(SmokeApplication &app)
    {
        auto *manager = UIManager::Get();
        Render::Font font{};
        font._raster_face = manager->RasterFonts().LoadFace(std::filesystem::path(__FILE__).parent_path().parent_path() /
            "Editor/Res/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf");
        auto widget = MakeRef<Widget>();
        widget->SetSize({400.0f, 180.0f});
        widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
        auto root = MakeRef<Canvas>();
        auto *draw = root->AddChild<ScaleTextDrawElement>();
        draw->GetSlotAs<CanvasSlot>().Size({400.0f, 180.0f});
        draw->_font = &font;
        widget->AddToWidget(root);
        manager->RegisterWidget(widget);
        struct WidgetGuard
        {
            Widget *_widget;
            ~WidgetGuard() { UIManager::Get()->UnRegisterWidget(_widget); }
        } guard{widget.get()};
        const Vector2f position = draw->_draw_position;
        for (f32 ratio : {1.0f, 1.25f, 1.5f, 2.0f})
        {
            const auto layout = TextRenderer::BuildLayout("Scale AVATAR 0123", Vector2f::kZero, 12.0f, &font, Vector2f::kOne, ratio);
            Require(layout._raster_size && layout._glyphs.size() > 10u, "scale regression must use real hinted raster glyphs");
            draw->_layout = layout;
            draw->InvalidatePaint();
            for (u32 frame = 0u; frame < 12u; ++frame)
            {
                manager->Update(0.0f); // Match the normal UI update point that publishes immutable atlas pages.
                app.RenderUI();
            }
            const auto rasterized = layout._raster_size->RasterizedGlyphCount();
            auto verify = [&](const Matrix4x4f &matrix, bool expect_snap)
            {
                draw->_draw_matrix = matrix;
                draw->InvalidatePaint();
                app.RenderUI();
                std::vector<Vector3f> vertices;
                for (const auto *block : UIRenderer::Get()->GetPreparedWidgetBlocks(widget.get()))
                    vertices.insert(vertices.end(), block->_pos_buf.begin(), block->_pos_buf.begin() + block->CurrentVertNum());
                Require(vertices.size() == layout._glyphs.size() * 4u, "every raster glyph must have a published atlas and real draw vertices");
                Require(UIRenderer::Get()->GetFrameStats()._ui_text_layout_count == 0u, "scale-only repaint must not rebuild text layout");
                for (size_t glyph_index = 0u; glyph_index < layout._glyphs.size(); ++glyph_index)
                {
                    const auto &glyph = layout._glyphs[glyph_index];
                    const Vector2f origin = glyph._pos + position;
                    Vector3f corners[4] = {{origin, 1.0f}, {origin.x + glyph._size.x, origin.y, 1.0f},
                        {origin.x, origin.y + glyph._size.y, 1.0f}, {origin.x + glyph._size.x, origin.y + glyph._size.y, 1.0f}};
                    for (auto &corner : corners) TransformCoord(corner, matrix);
                    const Vector2f snap_delta = expect_snap ? Vector2f(std::round(corners[0].x * ratio) / ratio - corners[0].x,
                        std::round(corners[0].y * ratio) / ratio - corners[0].y) : Vector2f::kZero;
                    for (u32 corner = 0u; corner < 4u; ++corner)
                        Require(Near(vertices[glyph_index * 4u + corner].xy, corners[corner].xy + snap_delta),
                            "scaled raster text must follow the continuous affine transform without per-glyph pixel jumps");
                }
            };
            auto matrix = Matrix4x4f::Identity();
            matrix[3][0] = 8.25f;
            matrix[3][1] = 4.75f;
            verify(matrix, true); // Preserve the existing static, unit-scale hinted text alignment.
            for (u32 sample = 0u; sample < 60u; ++sample)
            {
                const f32 scale = 0.81f + 0.009f * sample;
                matrix[0][0] = matrix[1][1] = scale;
                verify(matrix, false);
                matrix[1][1] = 1.17f;
                verify(matrix, false);
            }
            matrix[0][0] = -1.1f;
            verify(matrix, false);
            Require(layout._raster_size->RasterizedGlyphCount() == rasterized, "scale-only drawing reuses the same layout and raster atlas");
        }
        std::cout << "Raster text scale continuity: 60 uniform/nonuniform samples, four DPI ratios, reflection, static snap and atlas reuse PASS\n";
    }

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
            widget->_visibility = EVisibility::kHide;
            CheckRuntimeTextScaleRendering(app);
            widget->_visibility = EVisibility::kVisible;
            std::cout << "Runtime benchmark Debug 800x400 fixed_ui_dt=1/60 warmup=12 samples=60 1000 Buttons, 100 transforms then 100 colors\n";
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            auto sample = [&](const char *label, bool expect_active, bool expect_update = true)
            {
                RenderSamples samples;
                for (u32 frame_index = 0u; frame_index < 60u; ++frame_index)
                {
                    const auto start = std::chrono::steady_clock::now();
                    app.RenderUI();
                    const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                    const auto &stats = renderer->GetFrameStats();
                    Require(stats._ui_layout_count == 0u, "stable static, transform and color benchmarks must never reflow layout");
                    if (expect_active)
                    {
                        Require(animations.Stats()._evaluated_count == 100u && stats._ui_widget_update_executed_count == (expect_update ? 1u : 0u),
                                "active animations evaluate only 100 instances; paint-only colors skip Widget Update");
                        Require(stats._ui_animation_widget_wake_count == (expect_update ? 1u : 0u),
                                "100 transform tweens wake their sleeping widget once; paint-only animations do not wake Widget Update");
                        Require(stats._ui_cache_miss_count == 1u && stats._ui_paint_build_time > 0.0f,
                                "active animations rebuild real geometry in the same frame");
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
            theme._button_style._transition = MakeAnimationTransition(100.0f);
            theme._button_style._transition._property_mask = 1u << static_cast<u32>(EUIAnimProperty::kBackgroundTint);
            theme.BumpRevision();
            for (auto *button : buttons)
                button->EnsureStyleResolved();
            for (u32 button_index = 0u; button_index < 100u; ++button_index)
                buttons[button_index]->SetHovered(true);
            Require(animations.ActiveCount() == 100u, "100 hovered Buttons create 100 color Theme transitions");
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            sample("Runtime active_100_color_transitions", true, false);
            animations.Tick(100.0f);
            Require(animations.ActiveCount() == 0u, "color benchmark transitions finish naturally at endpoint");
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index)
                app.RenderUI();
            sample("Runtime completed_color_idle_1000", false);
            handles.clear();
            for (u32 button_index = 0u; button_index < 100u; ++button_index)
                handles.push_back(animations.To(buttons[button_index], EUIAnimProperty::kOpacityMultiplier, 0.2f, 100.0f));
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index) app.RenderUI();
            sample("Runtime active_100_opacity", true, false);
            for (const auto handle : handles) Require(animations.Complete(handle), "opacity benchmark instance remains alive until completion");
            for (u32 frame_index = 0u; frame_index < 12u; ++frame_index) app.RenderUI();
            Require(animations.ActiveCount() == 0u, "opacity benchmark retires all 100 instances");
            sample("Runtime completed_opacity_idle_1000", false);
            std::cout << "Runtime Renderer layout, OnDemand wake, cache recovery benchmark PASS\n";
            manager->UnRegisterWidget(widget.get());
            CheckRuntimeOpacityRendering(app);
            CheckRuntimeCacheModes(app);
            CheckRuntimePopupRendering(app);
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
        CheckOpacityPresentation();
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
            bool app_finalized = false;
            u32 shutdown_callbacks = 0u;
            Weak<Widget> shutdown_popup;
            try
            {
                CheckRuntimeLifecycle();
                CheckRuntimeSerialization();
                CheckRuntimePointerRelease();
                CheckThemeAnimationSerialization();
                CheckRuntimeVisualTransitions();
                CheckRuntimePopupLifecycle();
                CheckRuntimePopupRoutes();
                CheckRuntimePopupReentrancy();
                CheckRuntimeRendering(app);
                auto root = MakeRef<Border>();
                root->GetSlot()->Size({160.0f, 80.0f});
                root->AddChild<Button>("Shutdown while closing");
                UIPopupTransition transition;
                transition._enter_duration = 0.2f;
                transition._exit_duration = 0.1f;
                auto *manager = UIManager::Get();
                manager->ShowPopupAt(20.0f, 20.0f, root, [&] { ++shutdown_callbacks; }, nullptr, false, false, 0u, transition);
                auto *popup = manager->GetPopupWidget();
                for (const auto &widget : manager->_widgets) if (widget.get() == popup) shutdown_popup = widget;
                root.reset();
                manager->HidePopup();
                Require(popup != nullptr && manager->GetPopupWidget() == popup && !popup->_is_receive_event &&
                                manager->Animations().ActiveCount() == 2u && shutdown_callbacks == 0u && !shutdown_popup.expired(),
                        "shutdown oracle starts with a retained Closing popup and unfinished exit handles");
                app_finalized = true; // Mark before calling so an exception or failed postcondition cannot finalize twice.
                app.Finalize();
                Require(shutdown_callbacks == 1u && shutdown_popup.expired() && UIManager::Get() == nullptr,
                        "actual application shutdown finalizes the Closing popup once, releases its widget and clears the Manager singleton");
                std::cout << "Application shutdown with unfinished Popup Exit: callback once, Weak released and UIManager null PASS\n";
            }
            catch (...)
            {
                if (!app_finalized) { app_finalized = true; app.Finalize(); }
                throw;
            }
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
