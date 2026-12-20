// Windows 11 registration for the Android webcam source: a system-lifetime software camera
// created with MFCreateVirtualCamera. Not used on Windows 10 (that path is the PnP package in install.ps1).
// Usage (elevated, Windows 11 22000 or later):
//   virtual-camera.exe install "<absolute path to webcam-source.dll>" [camera name]
//   virtual-camera.exe remove [camera name]
// The camera name defaults to "Webcam Android". Windows appends "Windows Virtual Camera" to the
// name it shows in apps. MFCreateVirtualCamera keys the camera by its parameters, including the name,
// so a different name is a different camera: remove the old name before installing a new one.

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfvirtualcamera.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <cstdio>
#include <iterator>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t defaultName[] = L"Webcam Android";
constexpr wchar_t sourceId[] = L"{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}";
constexpr wchar_t clsidKey[] = L"SOFTWARE\\Classes\\CLSID\\{A3F1C2D4-7B6E-4F09-8C2A-51D9E4B7F063}";

using CreateVirtualCameraFn = HRESULT(__stdcall*)(MFVirtualCameraType, MFVirtualCameraLifetime,
                                                 MFVirtualCameraAccess, LPCWSTR, LPCWSTR, const GUID*,
                                                 ULONG, IMFVirtualCamera**);

void check(HRESULT result, const char* operation) {
    if (SUCCEEDED(result)) return;
    char code[64]{};
    std::snprintf(code, sizeof(code), " (0x%08lX)", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(operation) + " failed" + code);
}

void requireElevation() {
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION info{};
        DWORD size = sizeof(info);
        if (GetTokenInformation(token, TokenElevation, &info, sizeof(info), &size)) elevated = info.TokenIsElevated != 0;
        CloseHandle(token);
    }
    if (!elevated) throw std::runtime_error("Run this command from an elevated prompt.");
}

CreateVirtualCameraFn loadCreateFunction() {
    HMODULE module = LoadLibraryW(L"mfsensorgroup.dll");
    FARPROC function = module ? GetProcAddress(module, "MFCreateVirtualCamera") : nullptr;
    if (!function) throw std::runtime_error("MFCreateVirtualCamera is not available: this needs Windows 11 22000 or later.");
    return reinterpret_cast<CreateVirtualCameraFn>(function);
}

ComPtr<IMFVirtualCamera> openCamera(CreateVirtualCameraFn create, const std::wstring& name) {
    const GUID categories[] = {KSCATEGORY_VIDEO_CAMERA, KSCATEGORY_VIDEO, KSCATEGORY_CAPTURE};
    ComPtr<IMFVirtualCamera> camera;
    check(create(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System,
                 MFVirtualCameraAccess_AllUsers, name.c_str(), sourceId, categories,
                 static_cast<ULONG>(std::size(categories)), &camera),
          "MFCreateVirtualCamera");
    return camera;
}

void registerSource(const std::wstring& dllPath) {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(HKEY_LOCAL_MACHINE, (std::wstring(clsidKey) + L"\\InprocServer32").c_str(),
                                            0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) throw std::runtime_error("Cannot create the CLSID key.");
    const LONG setPath = RegSetValueExW(key, nullptr, 0, REG_EXPAND_SZ,
                                        reinterpret_cast<const BYTE*>(dllPath.c_str()),
                                        static_cast<DWORD>((dllPath.size() + 1) * sizeof(wchar_t)));
    const std::wstring threading = L"Both";
    const LONG setModel = RegSetValueExW(key, L"ThreadingModel", 0, REG_SZ,
                                         reinterpret_cast<const BYTE*>(threading.c_str()),
                                         static_cast<DWORD>((threading.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (setPath != ERROR_SUCCESS || setModel != ERROR_SUCCESS) throw std::runtime_error("Cannot write the CLSID registration.");
}

void install(const std::wstring& dllPath, const std::wstring& name) {
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        throw std::runtime_error("The DLL path does not exist.");
    }
    const auto create = loadCreateFunction();
    registerSource(dllPath);
    check(MFStartup(MF_VERSION), "MFStartup");
    ComPtr<IMFVirtualCamera> camera = openCamera(create, name);
    check(camera->Start(nullptr), "IMFVirtualCamera::Start");
    MFShutdown();
    std::printf("Installed \"%ls\" as a system camera.\n", name.c_str());
}

void remove(const std::wstring& name) {
    const auto create = loadCreateFunction();
    check(MFStartup(MF_VERSION), "MFStartup");
    ComPtr<IMFVirtualCamera> camera = openCamera(create, name);
    check(camera->Remove(), "IMFVirtualCamera::Remove");
    MFShutdown();
    const LSTATUS deleted = RegDeleteTreeW(HKEY_LOCAL_MACHINE, clsidKey);
    if (deleted != ERROR_SUCCESS && deleted != ERROR_FILE_NOT_FOUND) {
        throw std::runtime_error("Cannot delete the CLSID registration.");
    }
    std::printf("Removed \"%ls\".\n", name.c_str());
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        const std::wstring command = argc > 1 ? argv[1] : L"";
        requireElevation();
        check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx");
        int result = 0;
        std::wstring name = defaultName;
        if (command == L"install" && (argc == 3 || argc == 4)) {
            if (argc == 4) name = argv[3];
            if (name.empty()) throw std::runtime_error("The camera name cannot be empty.");
            install(argv[2], name);
        } else if (command == L"remove" && (argc == 2 || argc == 3)) {
            if (argc == 3) name = argv[2];
            remove(name);
        } else {
            std::fprintf(stderr, "Usage: virtual-camera.exe install <dll path> [camera name] | remove [camera name]\n");
            result = 2;
        }
        CoUninitialize();
        return result;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

