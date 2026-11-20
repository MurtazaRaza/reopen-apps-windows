// A stand-in for apps the smoke tests must not start for real. It shows one plain window.
//
//   fakeapp.exe --class <window class> --title <title>
//
// Copied to a file called Unity.exe it behaves like a Unity editor as far as Reopener can
// see: the window class is Unity's and the title starts with the name of the folder given
// after -projectPath.

#include <windows.h>

#include <shellapi.h>

#include <string>
#include <vector>

namespace {

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring FileName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring ArgAfter(const std::vector<std::wstring>& args, const wchar_t* name) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (Lower(args[i]) == Lower(name)) return args[i + 1];
    }
    return {};
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    for (int i = 1; argv && i < argc; ++i) args.emplace_back(argv[i]);
    LocalFree(argv);

    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);

    std::wstring cls = ArgAfter(args, L"--class");
    std::wstring title = ArgAfter(args, L"--title");
    if (Lower(FileName(self)) == L"unity.exe") {
        std::wstring project = ArgAfter(args, L"-projectPath");
        while (!project.empty() && (project.back() == L'\\' || project.back() == L'/')) {
            project.pop_back();
        }
        cls = L"UnityContainerWndClass";
        title = (project.empty() ? L"(no project)" : FileName(project)) +
                L" - SampleScene - Windows, Mac, Linux - Unity (stand-in)";
    }
    if (cls.empty()) cls = L"ReopenerFakeApp";
    if (title.empty()) title = L"Reopener stand-in";

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = cls.c_str();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&wc)) return 1;

    const HWND hwnd = CreateWindowExW(0, cls.c_str(), title.c_str(), WS_OVERLAPPEDWINDOW,
                                      CW_USEDEFAULT, CW_USEDEFAULT, 900, 600, nullptr, nullptr,
                                      instance, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
