// sdkpatch.cpp - single-file ASI plugin: makes a 64-bit D3D12 game use the Agility SDK found in a folder
// of your choice (default: <exe folder>\D3D12\). Any SDK version; the version is read from D3D12Core.dll.

#include <windows.h>
#include <initguid.h>
#include <d3d12.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static const wchar_t kDefaultPath[] = L".\\D3D12\\";

static HMODULE g_self = nullptr;

static std::wstring SelfFile() {
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(g_self, p, MAX_PATH);
    return std::wstring(p, n);
}

static void Log(const char* msg, HRESULT hr) {
    std::wstring path = SelfFile() + L".log";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"a") == 0 && f) {
        fprintf(f, "%s (hr=0x%08X)\n", msg, (unsigned)hr);
        fclose(f);
    }
}

static std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------- configuration (.ini)

// Creates the .ini with the default values if it does not exist (ASCII only: it is read as ANSI).
static void EnsureIni(const std::wstring& ini) {
    if (GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, ini.c_str(), L"wb") != 0 || !f) return;
    static const char kDefault[] =
        "; D3D12SDKPatch configuration (generated automatically)\r\n"
        "[SDK]\r\n"
        "; Folder with D3D12Core.dll (and d3d12SDKLayers.dll, optional).\r\n"
        "; Relative to the game's exe folder, or an absolute path.\r\n"
        "Path=.\\D3D12\\\r\n";
    fwrite(kDefault, 1, sizeof(kDefault) - 1, f);
    fclose(f);
}

static bool IsAbsolute(const std::wstring& p) {
    return (p.size() >= 2 && p[1] == L':') || (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\');
}

// Configured folder -> full normalized path with a trailing backslash.
static std::wstring ResolveDir(const std::wstring& exeDir, std::wstring cfg) {
    if (cfg.empty()) cfg = kDefaultPath;
    for (auto& c : cfg) {
        if (c == L'/') c = L'\\';
    }
    std::wstring p = IsAbsolute(cfg) ? cfg : exeDir + cfg;
    wchar_t full[MAX_PATH];
    DWORD len = GetFullPathNameW(p.c_str(), MAX_PATH, full, nullptr);
    std::wstring r = (len && len < MAX_PATH) ? std::wstring(full, len) : p;
    if (r.empty() || r.back() != L'\\') r += L'\\';
    return r;
}

// The runtime expects the path relative to the exe folder. Builds ".\sub\" or "..\other\" from two full
// paths (both with a trailing backslash). Returns false if there is no relative form (different drive, UNC).
static bool MakeRelative(const std::wstring& base, const std::wstring& target, std::wstring& out) {
    if (base.size() < 2 || target.size() < 2 || base[1] != L':' || target[1] != L':') return false;
    if (_wcsnicmp(base.c_str(), target.c_str(), 1) != 0) return false;

    auto split = [](const std::wstring& s) {
        std::vector<std::wstring> v;
        size_t i = 0;
        while (i < s.size()) {
            size_t j = s.find(L'\\', i);
            if (j == std::wstring::npos) j = s.size();
            if (j > i) v.push_back(s.substr(i, j - i));
            i = j + 1;
        }
        return v;
    };
    std::vector<std::wstring> b = split(base), t = split(target);

    size_t k = 0;
    while (k < b.size() && k < t.size() && _wcsicmp(b[k].c_str(), t[k].c_str()) == 0) ++k;
    if (k == 0) return false;

    out = (k == b.size()) ? L".\\" : L"";
    for (size_t i = k; i < b.size(); ++i) out += L"..\\";
    for (size_t i = k; i < t.size(); ++i) out += t[i] + L"\\";
    return true;
}

// ---------------------------------------------------------------- version detection

// SDK version from a DLL's file version (1.N.x.x -> N). Reads the version block straight from the file,
// without LoadLibrary and without version.dll. Returns 0 if not found.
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

// ---------------------------------------------------------------- extras

// The runtime loads d3d12SDKLayers.dll itself, and only when the debug layer is enabled. It must match the
// core DLL's version, so just report what is in the folder.
static void CheckLayers(const std::wstring& dir, UINT coreVersion) {
    std::wstring layers = dir + L"d3d12SDKLayers.dll";
    if (GetFileAttributesW(layers.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("d3d12SDKLayers.dll not found in the SDK folder (debug layer will be unavailable)", 0);
        return;
    }
    UINT v = DetectSdkVersion(layers);
    char msg[160];
    if (v && v == coreVersion)
        snprintf(msg, sizeof(msg), "d3d12SDKLayers.dll found, version %u (matches)", v);
    else
        snprintf(msg, sizeof(msg), "WARNING: d3d12SDKLayers.dll version %u does not match D3D12Core.dll version %u",
                 v, coreVersion);
    Log(msg, 0);
}

// Opt-in: every DLL in <SDK folder>\preload\ is loaded now. If the game later calls LoadLibrary with just the
// file name, Windows hands back the module that is already loaded, which is this copy.
static void PreloadExtras(const std::wstring& dir) {
    std::wstring folder = dir + L"preload\\";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;  // no preload folder: nothing to do
    do {
        std::wstring full = folder + fd.cFileName;
        HMODULE m = LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        char msg[MAX_PATH * 3 + 32];
        snprintf(msg, sizeof(msg), "preload %s: %s", Utf8(fd.cFileName).c_str(), m ? "loaded" : "FAILED");
        Log(msg, m ? S_OK : HRESULT_FROM_WIN32(GetLastError()));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// ---------------------------------------------------------------- main logic

static void Apply() {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exeStr(exe, n);
    std::wstring exeDir = exeStr.substr(0, exeStr.find_last_of(L"\\/") + 1);

    // Configuration
    std::wstring ini = SelfFile() + L".ini";
    EnsureIni(ini);
    wchar_t cfg[MAX_PATH];
    GetPrivateProfileStringW(L"SDK", L"Path", kDefaultPath, cfg, MAX_PATH, ini.c_str());
    std::wstring dir = ResolveDir(exeDir, cfg);
    std::wstring core = dir + L"D3D12Core.dll";

    char msg[MAX_PATH * 3 + 64];
    snprintf(msg, sizeof(msg), "SDK folder: %s", Utf8(dir).c_str());
    Log(msg, 0);

    if (GetFileAttributesW(core.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("D3D12Core.dll not found in the SDK folder; the game will use the system runtime", 0);
        return;
    }

    UINT version = DetectSdkVersion(core);
    if (!version) {
        Log("could not read the version of D3D12Core.dll; aborting", 0);
        return;
    }

    // The runtime expects a path relative to the exe folder; convert when possible.
    std::wstring sdkPath;
    if (!MakeRelative(exeDir, dir, sdkPath)) {
        sdkPath = dir;
        Log("WARNING: no relative path from the exe folder to the SDK folder (different drive?); using the absolute path, which the runtime may reject", 0);
    }
    char narrow[MAX_PATH * 2];
    BOOL usedDefault = FALSE;
    if (!WideCharToMultiByte(CP_ACP, 0, sdkPath.c_str(), -1, narrow, sizeof(narrow), nullptr, &usedDefault)) {
        Log("could not convert the SDK path to ANSI", HRESULT_FROM_WIN32(GetLastError()));
        return;
    }
    if (usedDefault) Log("WARNING: the SDK path has characters outside the ANSI code page; it may not resolve", 0);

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

    ID3D12SDKConfiguration* cfgIface = nullptr;
    HRESULT hr = getInterface(CLSID_D3D12SDKConfiguration, IID_PPV_ARGS(&cfgIface));
    if (FAILED(hr)) {
        Log("could not get ID3D12SDKConfiguration", hr);
        return;
    }

    hr = cfgIface->SetSDKVersion(version, narrow);
    snprintf(msg, sizeof(msg), "SetSDKVersion(%u, \"%s\") %s", version, narrow, SUCCEEDED(hr) ? "OK" : "failed");
    Log(msg, hr);
    cfgIface->Release();

    CheckLayers(dir, version);
    PreloadExtras(dir);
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
