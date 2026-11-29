#pragma once
#ifndef __WIN_WINDOW_H__
#define __WIN_WINDOW_H__
#include "Framework/Common/Window.h"
#include "Framework/Core/Containers/Array.h"
namespace Ailu
{
	class AILU_API WinWindow : public Window
	{
	public:
		WinWindow(const WindowProps& prop);
		virtual ~WinWindow();
		void OnUpdate() override;
		u32 GetWidth() const override;
		u32 GetHeight() const override;
        void SetWindowSize(u16 w, u16 h) final;
        void SetClientSize(u16 w, u16 h) final;
        void SetMinimumClientSize(u16 w, u16 h) final;
        std::tuple<u16, u16> GetWindowSize() final;
        std::tuple<u16, u16> GetClientSize() final;
		void SetEventHandler(const EventHandler& handler) override;
		void SetVSync(bool enabled) override;
		bool IsVSync() const override;
		void* GetNativeWindowPtr() const override;
		std::tuple<i32, i32> GetClientPosition() const final;
        std::tuple<i32, i32> GetWindowPosition() const final;
		void SetTitle(const String& title) final;
        String GetTitle() final;
        void Minimize() final;
        void ToggleMaximize() final;
        void RequestClose() final;
        bool IsMaximized() const final;
        void SetPosition(i32 x, i32 y);
        std::tuple<f32, f32, f32, f32> ReserveArea() const final;
        void ReserveArea(f32 x, f32 y, f32 w, f32 h) final;
        void ReserveAreas(const std::vector<std::tuple<f32, f32, f32, f32>> &areas) final;
        bool SetRelativeMouseMode(bool enabled) final;
        bool IsRelativeMouseMode() const final { return _relative_mouse_active; }
        bool IsRelativeMouseModeRequested() const final { return _relative_mouse_requested; }
        Math::Vector2f ConsumeRelativeMouseDelta() final;
        u64 GetMouseInputGeneration() const final { return _mouse_input_generation; }
	protected:
		f32 QueryContentScale() const final;
	private:
		void Init(const WindowProps& prop);
		void Shutdown();
		void EmitTextInput(const WString &text);
        bool ActivateRelativeMouse();
        void DeactivateRelativeMouse(bool restore_position = true);
        bool OwnsRawMouseRegistration() const;
        void UpdateMouseClip();
        void NotifyMouseModeChanged();
		static LRESULT WindowProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);
		LRESULT WindowProcImpl(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);
	private:
		struct WindowData
		{
			String Title;
			u32 Width, Height;
			u16 _minimum_client_width = 0u;
			u16 _minimum_client_height = 0u;
			bool VSync;
			EventHandler Handler;
            u32 _flags;
		};
		WindowData _data;
		HWND _hwnd;
        bool _is_focused;
        wchar_t _pending_high_surrogate = 0;
        bool _ole_initialized = false;
        UINT_PTR _modal_timer = 0;
        bool _relative_mouse_requested = false;
        bool _relative_mouse_active = false;
        u64 _mouse_input_generation = 0u;
        Math::Vector2f _relative_mouse_delta = Math::Vector2f::kZero;
        POINT _restore_mouse_position{};
        RECT _mouse_clip_rect{};
        RECT _restore_mouse_clip{};
        bool _owns_mouse_clip = false;
        u32 _cursor_hide_calls = 0u;
        std::vector<std::tuple<f32, f32, f32, f32>> _reserver_areas;
	};
}



#endif // !WIN_WINDOW_H__
