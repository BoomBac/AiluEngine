#pragma once
#ifndef __WINDOW_H__
#define __WINDOW_H__

#include <string>
#include <tuple>
#include <functional>
#include <vector>

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/String.h"
#include "Framework/Events/Event.h"
#include "Framework/Math/Vector.hpp"

namespace Ailu
{
	enum EWindowFlags
	{
		kWindow_NoTitleBar = 1 << 0,
		kWindow_NoResize = 1 << 1,
		kWindow_NoMove = 1 << 2,
		kWindow_Hidden = 1 << 3,
	};
	struct AILU_API WindowProps
	{
		String Title;
		u32 Width;
		u32 Height;
		u32 _flag;
        Path _icon_directory;
		WindowProps(const String& title = "Ailu Engine",
			u32 width = 1600,
			u32 height = 900)
			: Title(title), Width(width), Height(height), _flag(0u)
		{
		}
	};
	class AILU_API Window
	{
	public:
		using EventHandler = std::function<void(Event&)>;
		virtual ~Window() {};
		virtual void OnUpdate() = 0;
		virtual u32 GetWidth() const = 0;
		virtual u32 GetHeight() const = 0;
        // 直接设置整个窗口大小（包含边框/标题栏）
		virtual void SetWindowSize(u16 w,u16 h) = 0;
        // 根据期望的客户区大小调整整个窗口大小
		virtual void SetClientSize(u16 w,u16 h) = 0;
		virtual void SetMinimumClientSize(u16 w, u16 h) = 0;
        virtual std::tuple<u16, u16> GetWindowSize() = 0;
        virtual std::tuple<u16, u16> GetClientSize() = 0;
		virtual void SetEventHandler(const EventHandler& handler) = 0;
		virtual void SetVSync(bool enabled) = 0;
		virtual bool IsVSync() const = 0;
		virtual void* GetNativeWindowPtr() const = 0;
		virtual void SetTitle(const String& title) = 0;
		virtual String GetTitle() = 0;
		virtual void Minimize() = 0;
		virtual void ToggleMaximize() = 0;
		virtual void RequestClose() = 0;
		virtual bool IsMaximized() const = 0;
		virtual std::tuple<i32, i32> GetClientPosition() const = 0;
		virtual std::tuple<i32, i32> GetWindowPosition() const = 0;
		virtual void SetPosition(i32 x, i32 y) = 0;
		// 用于无边框窗口自绘标题栏：指定可拖动窗口的客户区矩形，按钮等交互区域应排除在外。
        virtual std::tuple<f32, f32, f32, f32> ReserveArea() const = 0;
        virtual void ReserveArea(f32 x, f32 y, f32 w, f32 h) = 0;
        virtual void ReserveAreas(const std::vector<std::tuple<f32, f32, f32, f32>> &areas) = 0;
        // Effective host pixels per logical UI unit. 1.0 keeps the legacy 96-DPI contract.
        virtual f32 GetContentScale() const
        {
            return _content_scale_override > 0.0f ? _content_scale_override : QueryContentScale();
        }
        void SetContentScaleOverride(f32 scale) { _content_scale_override = scale; }
        // Owner-thread APIs. A request is suspended while this window is inactive.
        virtual bool SetRelativeMouseMode(bool enabled) { return !enabled; }
        virtual bool IsRelativeMouseMode() const { return false; }
        virtual bool IsRelativeMouseModeRequested() const { return false; }
        virtual Math::Vector2f ConsumeRelativeMouseDelta() { return Math::Vector2f::kZero; }
        virtual u64 GetMouseInputGeneration() const { return 0u; }
	protected:
		virtual f32 QueryContentScale() const { return 1.0f; }
	private:
		f32 _content_scale_override = 0.0f;
	};

	class AILU_API WindowFactory
	{
	public:
		static Scope<Window> Create(const String &title, u32 width, u32 height, u32 flags = 0u, const Path &icon_directory = {});
	};
}


#endif // !WINDOW_H__
