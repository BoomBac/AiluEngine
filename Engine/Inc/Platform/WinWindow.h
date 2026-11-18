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
	protected:
		f32 QueryContentScale() const final;
	private:
		void Init(const WindowProps& prop);
		void Shutdown();
		void EmitTextInput(const WString &text);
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
        std::vector<std::tuple<f32, f32, f32, f32>> _reserver_areas;
	};
}



#endif // !WIN_WINDOW_H__
