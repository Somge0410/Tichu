#include "table_window.h"
#include <objidl.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <exception>

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show) {
    SetProcessDPIAware();
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok)
        return 1;
    int status = 0;
    try {
        int argc = 0;
        auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (!argv)
            throw std::runtime_error("Could not read the command line.");
        std::unique_ptr<void, decltype(&LocalFree)> args(argv, LocalFree);
        wchar_t executable[32768];
        const auto count = GetModuleFileNameW(nullptr, executable, 32768);
        if (!count || count >= 32768)
            throw std::runtime_error("Could not locate the table executable.");
        std::filesystem::path custom;
        if (argc == 3 && std::wstring(argv[1]) == L"--model")
            custom = argv[2];
        else if (argc != 1)
            throw std::invalid_argument("Usage: ChaharToranj [--model FILE]");
        table::BotCatalog bots(std::filesystem::path(executable).parent_path(), custom);
        table::TableWindow window(bots);
        window.run(instance, show);
    } catch (const std::exception& error) {
        MessageBoxA(nullptr, error.what(), "Chahar Toranj", MB_OK | MB_ICONERROR);
        status = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    return status;
}
