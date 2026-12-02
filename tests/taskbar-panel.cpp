// Exercise the reusable view in this process only. All input is synthetic.
#define NOMINMAX
#include <windows.h>
#undef GetCurrentTime
#include <unknwn.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include "taskbar-panel.hpp"
#include <cstdio>
int main() {
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        using namespace winrt::Windows::UI::Xaml;
        using namespace winrt::Windows::UI::Xaml::Hosting;
        auto manager = WindowsXamlManager::InitializeForCurrentThread();
        auto w = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Memory Monitor UI test", WS_POPUP, 100,
                                 100, 240, 54, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!w)
            return 1;
        DesktopWindowXamlSource source;
        auto native = source.as<IDesktopWindowXamlSourceNative>();
        winrt::check_hresult(native->AttachToWindow(w));
        HWND island = nullptr;
        winrt::check_hresult(native->get_WindowHandle(&island));
        ShowWindow(w, SW_SHOWNOACTIVATE);
        SetWindowPos(island, nullptr, 0, 0, 240, 54, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        {
            memory_monitor::TaskbarPanel view([](auto) {});
            source.Content(view.element());
            const wchar_t *lines[] = {L"12.3/32.0G 38.4%", L" 7.5/ 8.0G 93.8%"};
            const bool alert[] = {false, true};
            bool ready = false;
            for (int i = 0; i < 100 && !ready; i++) {
                MSG m;
                while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&m);
                    DispatchMessageW(&m);
                }
                ready = view.update(lines, alert);
                view.element().UpdateLayout();
                Sleep(10);
            }
            if (!ready || view.element().ActualWidth() != 150)
                return 2;
            auto rows = view.element().FindName(L"Rows").as<Controls::StackPanel>();
            if (rows.Children().Size() != 2)
                return 3;
            auto first = rows.Children().GetAt(0).as<Controls::StackPanel>();
            auto second = rows.Children().GetAt(1).as<Controls::StackPanel>();
            auto label = [](auto row) {
                return Automation::AutomationProperties::GetName(
                    row.FindName(L"Reading").template as<FrameworkElement>());
            };
            auto highColor = second.FindName(L"Used")
                                 .as<Controls::TextBlock>()
                                 .Foreground()
                                 .as<Media::SolidColorBrush>()
                                 .Color();
            if (label(first) != lines[0] || label(second) != lines[1] || highColor.R != 219 ||
                highColor.G != 64 || highColor.B != 64)
                return 4;
            std::printf("View in own process: %.1f x %.1f, both rows and high-usage color checked\n",
                        view.element().ActualWidth(), view.element().ActualHeight());
            const wchar_t *stale[] = {lines[0], L"   -/   -     -"};
            const bool normal[] = {false, false};
            view.update(stale, normal);
            if (label(second) != stale[1] ||
                second.FindName(L"Percent").as<FrameworkElement>().Visibility() !=
                    Visibility::Collapsed ||
                second.FindName(L"Used").as<Controls::TextBlock>().ReadLocalValue(
                    Controls::TextBlock::ForegroundProperty()) != DependencyProperty::UnsetValue())
                return 5;
            view.hide();
            if (view.element().Visibility() != Visibility::Collapsed)
                return 6;
            source.Content(nullptr);
        }
        source.Close();
        DestroyWindow(w);
        manager.Close();
        std::puts("panel layout, collapse and teardown passed");
        return 0;
    } catch (winrt::hresult_error const &e) {
        std::fprintf(stderr, "XAML failure: %08x %ls\n", (unsigned)e.code().value, e.message().c_str());
        return 4;
    }
}
