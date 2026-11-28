// sdkpatch.cpp - A simple asi plugin that calls AgilitySDK's SETSDKVersion method to load a D3D12Core.dll from .\D3D12\

#include <windows.h>
#include <initguid.h>
#include <d3d12.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static HMODULE g_self = nullptr;

static void Log(const char* msg, HRESULT hr) {
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_self, p, MAX_PATH);
    std::wstring path = std::wstring(p, n) + L".log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a") == 0 && f) {
        fprintf(f, "%s (hr=0x%08X)\n", msg, (unsigned)hr);
        fclose(f);
    }
}

// Version detect from D3D12Core.dll (1.N.x.x > N) from the file's version block
static UINT DetectSdkVersion(const std::wstring& file) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart <= 0 || size.QuadPart > 256LL * 1024 * 1024) {
        CloseHandle(h);
        return 0;
    }
    std::vector<BYTE> buf((size_t)size.QuadPart);
    DWORD read = 0;
    bool ok = ReadFile(h, buf.data(), (DWORD)buf.size(), &read, nullptr) && read == buf.size();
    CloseHandle(h);
    if (!ok) return 0;

    for (size_t i = 0; i + sizeof(VS_FIXEDFILEINFO) <= buf.size(); ++i) {
        DWORD sig;
        memcpy(&sig, &buf[i], sizeof(sig));
        if (sig != 0xFEEF04BD) continue;
        VS_FIXEDFILEINFO fi;
        memcpy(&fi, &buf[i], sizeof(fi));
        if (fi.dwStrucVersion == 0x00010000) return LOWORD(fi.dwFileVersionMS);
    }
    return 0;
}

static void Apply() {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exeStr(exe, n);
    std::wstring core = exeStr.substr(0, exeStr.find_last_of(L"\\/") + 1) + L"D3D12\\D3D12Core.dll";

    if (GetFileAttributesW(core.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("D3D12\\D3D12Core.dll not found; using system runtime", 0);
        return;
    }

    UINT version = DetectSdkVersion(core);
    if (!version) {
        Log("not able to read D3D12Core.dll version; aborting", 0);
        return;
    }

    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12) d3d12 = LoadLibraryW(L"d3d12.dll");
    if (!d3d12) {
        Log("d3d12.dll did not load", 0);
        return;
    }

    using PFN_GetInterface = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    auto getInterface = (PFN_GetInterface)GetProcAddress(d3d12, "D3D12GetInterface");
    if (!getInterface) {
        Log("D3D12GetInterface not found", 0);
        return;
    }

    ID3D12SDKConfiguration* cfg = nullptr;
    HRESULT hr = getInterface(CLSID_D3D12SDKConfiguration, IID_PPV_ARGS(&cfg));
    if (FAILED(hr)) {
        Log("failed getting SDKConfiguration", hr);
        return;
    }

    // Relative path from working folder.
    hr = cfg->SetSDKVersion(version, ".\\D3D12\\");
    char msg[96];
    snprintf(msg, sizeof(msg), "SetSDKVersion(%u, \".\\D3D12\\\") %s", version, SUCCEEDED(hr) ? "OK" : "falhou");
    Log(msg, hr);
    cfg->Release();
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        Log("DllMain attach", 0);
        Apply();
    }
    return TRUE;
}
