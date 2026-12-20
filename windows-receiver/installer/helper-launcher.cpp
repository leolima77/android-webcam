// Starts adb-forward-helper.ps1 without any console window flashing, for the HKLM Run entry that runs at
// logon and for the installer's "start it now" step. It is a GUI-subsystem program (no console of its own)
// that starts powershell.exe with CREATE_NO_WINDOW and returns immediately.
//
// The helper script and adb.exe are looked up next to this executable.
#include <windows.h>

#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t self[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return 1;
    std::wstring directory(self, length);
    directory.erase(directory.find_last_of(L'\\') + 1);

    wchar_t system[MAX_PATH]{};
    if (GetSystemDirectoryW(system, MAX_PATH) == 0) return 1;
    const std::wstring powershell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";

    std::wstring command = L"\"" + powershell + L"\" -NoProfile -ExecutionPolicy Bypass -File \"" + directory +
                           L"adb-forward-helper.ps1\" -BundledAdb \"" + directory + L"adb.exe\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, directory.c_str(), &startup, &process)) {
        return static_cast<int>(GetLastError());
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
