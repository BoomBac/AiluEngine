//
// Created by 22292 on 2024/10/29.
//

#include "Framework/Common/Log.h"
#include <chrono>
#include <algorithm>
#include "Inc/UI/Widget.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Events/MouseEvent.h"
#include "Objects/Type.h"
#include "Render/CommandBuffer.h"
#include "Render/Texture.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "Framework/Common/Profiler.h"

namespace Ailu
{
    using namespace Render;
    namespace UI
    {
        Widget::Widget()
        {
            _name = "Widget";
            //_color = RenderTexture::Create(1920, 1080, _name, ERenderTargetFormat::kDefault);
            //_depth = RenderTexture::Create(1920, 1080, _name, ERenderTargetFormat::kDepth);
            _size = Vector2f(1920, 1080);
            _scale = Vector2f(1.0f, 1.0f);
            _position = Vector2f::kZero;
            _color = nullptr;
            _depth = nullptr;
            _root = nullptr;
            BindOutput(RenderTexture::s_backbuffer, nullptr);
            ResetClickState();
            _parent = nullptr;
            if (Application *application = Application::Instance(); application != nullptr)
                _parent = application->GetWindowPtr();
        }
        Widget::~Widget()
        {
            if (_root)
                _root->SetOwningWidgetRecursive(nullptr);
        }
        void Widget::Destory()
        {
            auto *manager = UIManager::Get();
            const auto retained_widget = manager ? manager->OnWidgetDestroying(this) : Ref<Widget>{};
            if (_root)
            {
                _root->SetOwningWidgetRecursive(nullptr);
                _root.reset();
            }
            _prev_hover_path.clear();
            ResetClickState();
            if (UIManager::Get()->_pre_hover_widget == this)
            {
                UIManager::Get()->_pre_hover_widget = nullptr;
            }
        }
        void Widget::Serialize(FArchive &ar)
        {
            SerializeObject::Serialize(ar);
            if (_root)
            {
                if (auto sar = dynamic_cast<FStructedArchive *>(&ar); sar != nullptr)
                {
                    sar->BeginObject("_root");
                    _root->Serialize(ar);
                    sar->EndObject();
                }
            }
        }
        void Widget::Deserialize(FArchive &ar)
        {
            if (_root)
                _root->SetOwningWidgetRecursive(nullptr);
            SerializeObject::Deserialize(ar);
            if (auto sar = dynamic_cast<FStructedArchive *>(&ar); sar != nullptr)
            {
                const Type *root_type = nullptr;
                sar->BeginObject("_root");
                {
                    String type_name;
                    sar->BeginObject("_type_name");
                    *sar >> type_name;
                    sar->EndObject();
                    root_type = Type::Find(type_name);
                }
                if (root_type != nullptr)
                    _root.reset(root_type->CreateInstance<UIElement>());
                if (_root != nullptr)
                    _root->Deserialize(ar);
                sar->EndObject();
            }
        }
        void Widget::PostDeserialize()
        {
            if (_root)
            {
                _root->SetOwningWidgetRecursive(this);
                _root->PostDeserialize();
            }
            InvalidatePaint(EUIInvalidationReason::kHierarchy | EUIInvalidationReason::kLayout | EUIInvalidationReason::kPaint,
                            _root.get());
        }
        void Widget::BindOutput(RenderTexture *color, RenderTexture *depth)
        {
            if (_is_external_output && _external_color == color && _external_depth == depth)
                return;
            _external_color = color;
            _external_depth = depth;
            _is_external_output = true;
            InvalidatePaint(EUIInvalidationReason::kPaint);
        }

        void Widget::AddToWidget(Ref<UIElement> root)
        {
            if (_root)
            {
                LOG_WARNING("Widget::AddToWidget: Root() already exists,replace to ()", _root->Name(), root->Name());
                _root->SetOwningWidgetRecursive(nullptr);
            }
            _root = root;
            if (_root != nullptr)
            {
                _root->SetOwningWidgetRecursive(this);
                _root->Translate(_position);
                _root->Arrange(0.0f, 0.0f, _size.x, _size.y);
            }
            InvalidatePaint(EUIInvalidationReason::kHierarchy | EUIInvalidationReason::kLayout | EUIInvalidationReason::kPaint,
                            _root.get());
        }

        void Widget::PreUpdate(f32 dt)
        {
            EnsureContentScale();
            if (_root)
                _root->PreUpdate(dt);
        }

        void Widget::Update(f32 dt)
        {
            if (_root)
            {
                //_root->Arrange(p.x + _position.x, p.y + _position.y,s.x,s.y);
                _root->Update(dt);
                if (!_root->IsLayoutDirty() && !_root->IsTransformDirty())
                {
                    if (_completed_layout._revision == 0u || _completed_layout_input_revision != _layout_input_revision)
                    {
                        ++_completed_layout._revision;
                        _completed_layout._has_frame_index = Application::Instance() != nullptr;
                        _completed_layout._frame_index = Application::Instance() != nullptr ? Application::Get().GetFrameCount() : 0u;
                    }
                    _has_layout_update_frame = Application::Instance() != nullptr;
                    _last_layout_update_frame = Application::Instance() != nullptr ? Application::Get().GetFrameCount() : 0u;
                    _completed_layout_input_revision = _layout_input_revision;
                }
            }
        }
        WidgetLayoutStamp Widget::CompletedLayout() const
        {
            WidgetLayoutStamp stamp = _completed_layout;
            stamp._ready = _root != nullptr && stamp._revision != 0u && _completed_layout_input_revision == _layout_input_revision &&
                !_root->IsLayoutDirty() && !_root->IsTransformDirty();
            return stamp;
        }
        bool Widget::HasCurrentFrameLayout() const
        {
            return _has_layout_update_frame && Application::Instance() != nullptr &&
                _last_layout_update_frame == Application::Get().GetFrameCount() && CompletedLayout()._ready;
        }
        void Widget::PostUpdate(f32 dt)
        {
            if (_root)
                _root->PostUpdate(dt);
        }
        void Ailu::UI::Widget::Render(UIRenderer &r)
        {
            if (!_is_external_output && (_size.x > _color->Width() || _size.y > _color->Height()))
            {
                _color.reset();
                _depth.reset();
                _color = RenderTexture::Create((u16) _size.x, (u16) _size.y, _name, ERenderTargetFormat::kDefault);
                _depth = RenderTexture::Create((u16) _size.x, (u16) _size.y, _name, ERenderTargetFormat::kDepth);
            }
            if (_root)
                _root->Render(r);
        }
        void Widget::SetUpdateMode(EWidgetUpdateMode mode)
        {
            if (_update_mode == mode)
                return;
            _update_mode = mode;
            RequestUpdate();
        }
        void Widget::SetTextureCacheMode(EWidgetTextureCacheMode mode)
        {
            if (_texture_cache_mode == mode)
                return;
            _texture_cache_mode = mode;
            _texture_cache_dirty = true;
            RequestUpdate();
        }
        void Widget::SetTextureCacheStaticImage(Ref<Render::Texture2D> texture)
        {
            if (texture == nullptr)
                SetTextureCacheStaticImages({});
            else if (_texture_cache_static_images.size() != 1u || _texture_cache_static_images.front() != texture)
                SetTextureCacheStaticImages({std::move(texture)});
        }
        void Widget::SetTextureCacheStaticImages(const Vector<Ref<Render::Texture2D>> &textures)
        {
            if (_texture_cache_static_images == textures)
                return;
            _texture_cache_static_images = textures;
            _texture_cache_dirty = true;
        }
        void Widget::SetTextureCacheImageRevision(u64 revision)
        {
            if (_has_texture_cache_image_revision && _texture_cache_image_revision == revision)
                return;
            _has_texture_cache_image_revision = true;
            _texture_cache_image_revision = revision;
            _texture_cache_dirty = true;
        }
        void Widget::InvalidatePaint(EUIInvalidationReason reason, UIElement *source)
        {
            //PROFILE_BLOCK_CPU("Widget::InvalidatePaint")
            if (HasInvalidation(reason, EUIInvalidationReason::kLayout) ||
                HasInvalidation(reason, EUIInvalidationReason::kTransform) ||
                HasInvalidation(reason, EUIInvalidationReason::kHierarchy) ||
                HasInvalidation(reason, EUIInvalidationReason::kVisibility) || HasInvalidation(reason, EUIInvalidationReason::kClip))
            {
                ++_layout_input_revision;
                RequestUpdate();
            }
            _texture_cache_dirty = true;
            _paint_cache_dirty_reasons |= reason;
            _last_invalidation_source = source;
            _last_invalidation_reasons = reason;
            ++_invalidation_count;
            for (auto &is_valid: _is_paint_cache_frame_valid)
                is_valid = false;
        }
        bool Widget::IsPaintCacheDirty(u16 frame_index) const
        {
            return frame_index >= _is_paint_cache_frame_valid.size() || !_is_paint_cache_frame_valid[frame_index];
        }
        void Widget::ClearPaintInvalidation(u16 frame_index)
        {
            if (frame_index < _is_paint_cache_frame_valid.size())
                _is_paint_cache_frame_valid[frame_index] = true;
            bool is_all_frame_valid = true;
            for (const auto is_valid: _is_paint_cache_frame_valid)
                is_all_frame_valid = is_all_frame_valid && is_valid;
            if (is_all_frame_valid)
                _paint_cache_dirty_reasons = EUIInvalidationReason::kNone;
            if (_root != nullptr)
                _root->ClearPaintDirtyRecursive();
        }

        Vector2f Widget::GetSize() const
        {
            return _size;
        }
        f32 Widget::ContentScale() const
        {
            if (_is_game_ui)
                return std::max(0.25f, _viewport_scale.x);
            return _parent != nullptr ? _parent->GetContentScale() : 1.0f;
        }
        void Widget::EnsureContentScale()
        {
            const f32 scale = ContentScale();
            if (NearbyEqual(scale, _applied_content_scale))
                return;
            _applied_content_scale = scale;
            // Layout units stay logical; text layout/caret caches must rebuild at the new physical em size.
            InvalidatePaint(EUIInvalidationReason::kLayout | EUIInvalidationReason::kPaint, _root.get());
            if (_root)
                _root->InvalidateLayout();
        }
        void Widget::SetSize(Vector2f size)
        {
            if (NearbyEqual(size, _size))
                return;
            _size = size;
            if (_root)
                _root->Arrange(0.0f, 0.0f, _size.x, _size.y);
            InvalidatePaint(EUIInvalidationReason::kLayout | EUIInvalidationReason::kPaint, _root.get());
        }
        void Widget::SetPosition(Vector2f position)
        {
            if (NearbyEqual(position, _position))
                return;
            _position = position;
            if (_root)
                _root->Translate(position);
            InvalidatePaint(EUIInvalidationReason::kTransform | EUIInvalidationReason::kPaint, _root.get());
        }
        void Widget::SetViewportTransform(Vector2f scale, Vector2f offset)
        {
            scale.x = std::max(0.0001f, scale.x);
            scale.y = std::max(0.0001f, scale.y);
            if (NearbyEqual(scale, _viewport_scale) && NearbyEqual(offset, _viewport_offset))
                return;
            _viewport_scale = scale;
            _viewport_offset = offset;
            EnsureContentScale();
            InvalidatePaint(EUIInvalidationReason::kTransform | EUIInvalidationReason::kPaint, _root.get());
        }
        bool Widget::HasViewportTransform() const
        {
            return !NearbyEqual(_viewport_scale, Vector2f::kOne) || !NearbyEqual(_viewport_offset, Vector2f::kZero);
        }
        void Widget::SetInputViewport(Vector4f rect, Vector2f output_size)
        {
            if (_input_viewport_rect == rect && _input_output_size == output_size)
            {
                return;
            }
            _input_viewport_rect = rect;
            _input_output_size = output_size;
            InvalidatePaint(EUIInvalidationReason::kTransform | EUIInvalidationReason::kPaint, _root.get());
        }
        Vector2f Widget::WindowToLocalPosition(Vector2f window_pos) const
        {
            Vector2f output_pos = window_pos;
            if (_input_viewport_rect.z > 0.0f && _input_viewport_rect.w > 0.0f)
            {
                output_pos -= _input_viewport_rect.xy;
                if (_input_output_size.x > 0.0f && _input_output_size.y > 0.0f)
                {
                    output_pos.x *= _input_output_size.x / _input_viewport_rect.z;
                    output_pos.y *= _input_output_size.y / _input_viewport_rect.w;
                }
            }
            Vector2f local_pos = output_pos;
            if (_viewport_scale.x > 0.0f)
                local_pos.x = (output_pos.x - _viewport_offset.x) / _viewport_scale.x;
            if (_viewport_scale.y > 0.0f)
                local_pos.y = (output_pos.y - _viewport_offset.y) / _viewport_scale.y;
            return local_pos;
        }
        Vector2f Widget::LocalToWindowPosition(Vector2f local_pos) const
        {
            Vector2f output_pos{
                local_pos.x * _viewport_scale.x + _viewport_offset.x,
                local_pos.y * _viewport_scale.y + _viewport_offset.y};
            if (_input_viewport_rect.z > 0.0f && _input_viewport_rect.w > 0.0f)
            {
                if (_input_output_size.x > 0.0f && _input_output_size.y > 0.0f)
                {
                    output_pos.x *= _input_viewport_rect.z / _input_output_size.x;
                    output_pos.y *= _input_viewport_rect.w / _input_output_size.y;
                }
                output_pos += _input_viewport_rect.xy;
            }
            return output_pos;
        }
        UIElement *Widget::HitTestWindow(Vector2f window_pos) const
        {
            if (_root == nullptr || !IsHover(window_pos))
                return nullptr;
            const Vector2f local_pos = WindowToLocalPosition(window_pos);
            const auto &children = _root->GetChildren();
            for (auto it = children.rbegin(); it != children.rend(); ++it)
            {
                if (*it == nullptr)
                    continue;
                if (UIElement *hit = (*it)->HitTest(local_pos))
                    return hit;
            }
            return nullptr;
        }
        void Widget::ClearHoverState()
        {
            if (_prev_hover_path.empty())
                return;
            for (auto it = _prev_hover_path.rbegin(); it != _prev_hover_path.rend(); ++it)
            {
                if (*it == nullptr)
                    continue;
                UIEvent e{};
                e._type = UIEvent::EType::kMouseExit;
                e._mouse_position = {-1.0f, -1.0f};
                e._target = *it;
                e._current_target = *it;
                (*it)->OnEvent(e);
            }
            _prev_hover_path.clear();
        }

        bool Widget::DispatchEvent(UIEvent &e)
        {
            UIElement *node = e._target;
            while (node)
            {
                e._current_target = node;
                node->OnEvent(e);
                if (e._is_handled)
                    break;// 拦截冒泡
                node = node->GetParent();
            }
            return e._is_handled;
        }

        bool Widget::OnEvent(UIEvent &event)
        {
            // Keep the widget alive across callbacks that destroy or unregister it mid-dispatch.
            Ref<Object> self_guard = weak_from_this().lock();
            // Designer previews deliberately disable global routing and still forward events directly.
            if (IsPopup() && !_is_receive_event) return false;
            RequestUpdate();
            bool is_event_gen = false;
            if (event._type == UIEvent::EType::kMouseExitWindow)
            {
                for (auto it = _prev_hover_path.rbegin(); it != _prev_hover_path.rend(); ++it)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseExit;
                    e._mouse_position = {-1, -1};// 失效位置
                    e._target = *it;
                    event._is_handled = DispatchEvent(e);
                }
                _prev_hover_path.clear();
                ResetClickState();
                return false;
            }

            if (event._type == UIEvent::EType::kMouseDown && IsHover(event._mouse_position))
            {
                // Game HUD/menu layering is owned by GameUIService sort keys. Reordering here would
                // desync input priority from the game render order and steal clicks from a menu.
                if (!IsGameUI())
                    UI::UIManager::Get()->BringToFront(this);
            }
            UIElement *focus = UIManager::Get()->GetFocusedElement();
            if (event._type == UIEvent::EType::kKeyDown || event._type == UIEvent::EType::kKeyUp ||
                event._type == UIEvent::EType::kTextInput || event._type == UIEvent::EType::kNavigate ||
                event._type == UIEvent::EType::kSubmit || event._type == UIEvent::EType::kCancel)
            {
                if (focus != nullptr)
                {
                    UIEvent e(event);
                    e._target = focus;
                    event._is_handled = DispatchEvent(e);
                }
                return event._is_handled;
            }
            const Vector2f local_mouse_pos = WindowToLocalPosition(event._mouse_position);
            Vector2f local_mouse_delta = event._mouse_delta;
            if (HasViewportTransform() || (_input_viewport_rect.z > 0.0f && _input_viewport_rect.w > 0.0f))
            {
                f32 scale_x = _viewport_scale.x;
                f32 scale_y = _viewport_scale.y;
                if (_input_viewport_rect.z > 0.0f && _input_viewport_rect.w > 0.0f &&
                    _input_output_size.x > 0.0f && _input_output_size.y > 0.0f)
                {
                    scale_x *= _input_viewport_rect.z / _input_output_size.x;
                    scale_y *= _input_viewport_rect.w / _input_output_size.y;
                }
                if (scale_x > 0.0f) local_mouse_delta.x /= scale_x;
                if (scale_y > 0.0f) local_mouse_delta.y /= scale_y;
            }
            UIElement *target = nullptr;
            if (_root != nullptr)
            {
                const auto &children = _root->GetChildren();
                for (auto it = children.rbegin(); it != children.rend(); ++it)
                {
                    if (*it == nullptr)
                        continue;
                    target = (*it)->HitTest(local_mouse_pos);
                    if (target)
                        break;
                }
            }
            if (event._type == UIEvent::EType::kMouseDown)
            {
                if (!IsGameUI() || target == nullptr || target->CanReceiveFocus())
                    UIManager::Get()->SetFocus(target);
            }
            UIManager::Get()->_hover_target = target;
            // if (target)
            //    LOG_INFO("target is {}",target->Name());
            // 2. 构造 HoverPath
            Vector<UIElement *> cur_hover_path;
            if (target)
            {
                UIElement *node = target;
                while (node)
                {
                    cur_hover_path.push_back(node);
                    node = node->GetParent();
                }
                std::reverse(cur_hover_path.begin(), cur_hover_path.end());// root → child
            }
            // 3. 比较 prevHoverPath 与 currHoverPath，生成 Enter/Exit
            {
                size_t i = 0;
                while (i < _prev_hover_path.size() && i < cur_hover_path.size() && _prev_hover_path[i] == cur_hover_path[i])
                {
                    i++;// 找公共前缀
                }
                // Exit: 从 i 开始的 prevHoverPath
                for (size_t j = _prev_hover_path.size(); j > i; j--)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseExit;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    e._target = _prev_hover_path[j - 1];
                    e._current_target = e._target;
                    _prev_hover_path[j - 1]->OnEvent(e);
                    //event._is_handled = DispatchEvent(e);
                    is_event_gen = true;
                    //LOG_INFO("Event stop at widget: {},event: {}", _name,e.ToString());
                }

                // Enter: 从 i 开始的 currHoverPath
                for (size_t j = i; j < cur_hover_path.size(); j++)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseEnter;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    e._target = cur_hover_path[j];
                    e._current_target = e._target;
                    cur_hover_path[j]->OnEvent(e);
                    //event._is_handled = DispatchEvent(e);
                    is_event_gen = true;

                    //LOG_INFO("Event stop at widget: {},event: {}", _name, e.ToString());
                }
                _prev_hover_path = std::move(cur_hover_path);
            }
            // 4. 生成基本事件（Move / Down / Up / Click / Scroll）
            if (target || UIManager::Get()->_capture_target)
            {
                is_event_gen = true;
                if (event._type == UIEvent::EType::kDropFiles)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kDropFiles;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    e._target = target;
                    e._drop_files = event._drop_files;
                    event._is_handled = DispatchEvent(e);
                }
                // 鼠标移动
                else if (event._type == UIEvent::EType::kMouseMove)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseMove;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    if (UIManager::Get()->_capture_target)
                    {
                        e._target = UIManager::Get()->_capture_target;
                        event._is_handled = DispatchEvent(e);
                        //LOG_INFO("Event stop at widget: {},event: {}", _name, e.ToString());
                    }
                    e._target = target;
                    event._is_handled = DispatchEvent(e);// 从 currTarget 开始冒泡
                                                         //LOG_INFO("Event stop at widget: {},event: {}", _name, e.ToString());
                }
                // 鼠标按下
                else if (event._type == UIEvent::EType::kMouseDown)
                {
                    const bool was_owned = target != nullptr && target->GetOwningWidget() == this;
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseDown;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    e._target = target;
                    UIElement *capture_before_dispatch = UIManager::Get()->_capture_target;
                    event._is_handled = DispatchEvent(e);
                    // A callback can establish capture for another target/Scene. Do not replace that capture with the old hit.
                    if (UIManager::Get()->_capture_target == capture_before_dispatch &&
                        (!was_owned || (target != nullptr && target->GetOwningWidget() == this)))
                    {
                        UIManager::Get()->_capture_target = target;
                    }
                }
                // 鼠标释放
                else if (event._type == UIEvent::EType::kMouseUp)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseUp;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;

                    if (UIManager::Get()->_capture_target)
                    {
                        // Up 始终交给 capture_target
                        e._target = UIManager::Get()->_capture_target;
                        const bool up_handled = DispatchEvent(e);
                        event._is_handled = up_handled;

                        // 判断 Click（按下和抬起在同一元素上）
                        if (UIManager::Get()->_capture_target == target)
                        {
                            // 双击检测
                            const auto now = std::chrono::steady_clock::now();
                            const bool same_target = (_last_click_target == target);
                            const bool same_btn = (_last_click_button == event._key_code);
                            const bool within_time = _last_click_time.time_since_epoch().count() != 0 &&
                                                     std::chrono::duration_cast<std::chrono::milliseconds>(now - _last_click_time).count() <= _double_click_time_ms;
                            const f32 dx = local_mouse_pos.x - _last_click_pos.x;
                            const f32 dy = local_mouse_pos.y - _last_click_pos.y;
                            const f32 dist2 = dx * dx + dy * dy;
                            const f32 max_dist2 = _double_click_max_dist * _double_click_max_dist;
                            const bool within_dist = dist2 <= max_dist2;

                            if (same_target && same_btn && within_time && within_dist)
                            {
                                // 生成双击事件（第二次点击）
                                UIEvent dbl(event);
                                dbl._type = UIEvent::EType::kMouseDoubleClick;
                                dbl._mouse_position = local_mouse_pos;
                                dbl._mouse_delta = local_mouse_delta;
                                dbl._target = UIManager::Get()->_capture_target;
                                dbl._key_code = event._key_code;
                                dbl._is_handled = false;
                                const bool dbl_handled = DispatchEvent(dbl);
                                event._is_handled = up_handled || dbl_handled;

                                // 消费本次双击，重置点击状态，避免多次叠加
                                ResetClickState();
                            }
                            else
                            {
                                // 第一次点击或不满足双击条件 → 普通点击
                                UIEvent click(event);
                                click._type = UIEvent::EType::kMouseClick;
                                click._mouse_position = local_mouse_pos;
                                click._mouse_delta = local_mouse_delta;
                                click._target = UIManager::Get()->_capture_target;
                                click._key_code = event._key_code;
                                click._is_handled = false;
                                const bool click_handled = DispatchEvent(click);
                                event._is_handled = up_handled || click_handled;

                                // 更新点击状态，等待潜在第二次点击
                                _last_click_time = now;
                                _last_click_pos = local_mouse_pos;
                                _last_click_target = UIManager::Get()->_capture_target;
                                _last_click_button = event._key_code;
                            }
                        }

                        UIManager::Get()->_capture_target = nullptr;// 清理捕获
                    }
                }
                // 鼠标滚轮
                else if (event._type == UIEvent::EType::kMouseScroll)
                {
                    UIEvent e(event);
                    e._type = UIEvent::EType::kMouseScroll;
                    e._mouse_position = local_mouse_pos;
                    e._mouse_delta = local_mouse_delta;
                    e._target = target;
                    e._scroll_delta = event._scroll_delta;
                    event._is_handled = DispatchEvent(e);
                    //LOG_INFO("Event stop at widget: {},event: {}", _name, e.ToString());
                }
                else
                {
                    is_event_gen = false;
                }
            }
            return is_event_gen;
        }
        bool Widget::IsHover(Vector2f pos) const
        {
            if (_input_viewport_rect.z > 0.0f && _input_viewport_rect.w > 0.0f &&
                !UIElement::IsPointInside(pos, _input_viewport_rect))
            {
                return false;
            }
            const Vector2f local_pos = WindowToLocalPosition(pos);
            return UIElement::IsPointInside(local_pos, Vector4f{_position.x, _position.y, _size.x, _size.y});
        }
        // namespace UI
    }// namespace UI
}// namespace Ailu
