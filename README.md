# D3D12SDKPatch

**A one file ASI plugin that makes a 64-bit Direct3D 12 game use any version of the D3D12 Agility SDK you drop into a `D3D12` folder, with no changes to the game executable.**

Swap `D3D12Core.dll` for a different Agility SDK build (retail or preview), start the game, and the plugin detects the version and tells the D3D12 runtime to load it. No recompiling.

---

## Why this exists

The D3D12 runtime only loads an Agility SDK from the application folder if the executable *opts in*, either by exporting `D3D12SDKVersion` / `D3D12SDKPath` or by asking at runtime through `ID3D12SDKConfiguration`.

Tools that patch the exe to add those exports (such as [D3D12SDKVersionPatcher](https://github.com/smourier/D3D12SDKVersionPatcher)) fail when the executable already has an export section. D3D12SDKPatch takes the runtime route instead: it calls `ID3D12SDKConfiguration::SetSDKVersion` before the game creates its device, so the executable is never modified.

## Features

- **Version-agnostic.** The SDK version is read from the `D3D12Core.dll` you provide (file version `1.N.x.x` becomes `N`). Nothing is hardcoded.
- **No exe patching.** The game's files stay untouched; remove the `.asi` to undo everything.
- **Configurable folder.** Defaults to `.\D3D12\` next to the game's exe; a one-line `.ini` (generated automatically) points it somewhere else.
- **Safe fallback.** If `D3D12\D3D12Core.dll` is missing, the plugin does nothing and the game uses the system D3D12 runtime.
- **Single small source file**, no external dependencies, no `version.dll` import (which can conflict with ASI loaders that are `version.dll` proxies).
- **Debug layer check.** If `d3d12SDKLayers.dll` is in the folder, the log tells you whether its version matches `D3D12Core.dll`.
- **Optional DLL preload.** Any DLL placed in `D3D12\preload\` is loaded at startup (see below).
- **Log file** next to the plugin showing the detected version and the result of each step.

## Requirements

- A **64-bit** game that uses Direct3D 12.
- An **ASI loader** already working in the game (for example [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)).
- Windows 10 or 11 with a D3D12 runtime that supports the Agility SDK.
- The `D3D12Core.dll` of the Agility SDK version you want. Get it from the `Microsoft.Direct3D.D3D12` NuGet package (a `.nupkg` is just a zip): `build/native/bin/x64/D3D12Core.dll`.
- **Preview** SDK versions require Windows **Developer Mode** to be turned on.

## Installation

1. Create a `D3D12` folder **next to the game's `.exe`**.
2. Copy `D3D12Core.dll` (and optionally `d3d12SDKLayers.dll`, same version) into it:

   ```
   <game folder>\
   ├── Game.exe
   └── D3D12\
       ├── D3D12Core.dll
       └── d3d12SDKLayers.dll   (optional)
   ```

3. Put `D3D12SDKPatch.asi` in your ASI loader's plugin folder (where the loader looks for `.asi` files).
4. Start the game and check the log (see below).

To try another SDK version, replace the DLL(s) in `D3D12`. The plugin picks up the new version on the next launch. To keep the SDK in a different folder, see [Configuration](#configuration).

## Verifying that it works

The plugin writes `D3D12SDKPatch.asi.log` next to the `.asi`. A healthy run looks like this:

```
DllMain attach (hr=0x00000000)
SDK folder: D:\Game\D3D12\ (hr=0x00000000)
SetSDKVersion(722, ".\D3D12\") OK (hr=0x00000000)
d3d12SDKLayers.dll found, version 722 (matches) (hr=0x00000000)
```

To confirm the runtime really loaded your DLL, check that `D3D12Core.dll` is loaded from `<game folder>\D3D12\` (Process Explorer, or the module list in Special K) and not from `System32`.

## Configuration

On first run the plugin creates `D3D12SDKPatch.asi.ini` next to the `.asi`:

```ini
[SDK]
Path=.\D3D12\
```

- **`Path`** is the folder that contains `D3D12Core.dll` (and optionally `d3d12SDKLayers.dll`). The default is `.\D3D12\`, relative to the game's exe folder.
- It can be **relative** to the exe folder (`.\Agility\`, `..\SDKs\1.722\`) or **absolute** (`D:\SDKs\1.722\`).
- The D3D12 runtime expects a path relative to the exe, so the plugin converts the configured folder into a relative path automatically (using `..\` where needed). This works when the folder is on the same drive as the game. On a different drive there is no relative form; the plugin then logs a warning and passes the absolute path, which the runtime may reject.
- The plugin does not overwrite an existing `.ini`. Delete it to get the defaults back.

## Other DLLs from the NuGet package

- **`D3D12Core.dll`** is loaded by the D3D12 runtime itself from the SDK folder, once the game creates its device.
- **`d3d12SDKLayers.dll`** is also loaded by the runtime from that folder, but only when the game enables the debug layer. It must be the same version as `D3D12Core.dll`; the plugin only checks this and logs a warning on mismatch.
- **Any other DLL**: if a game or feature loads a DLL by name, Windows picks it from the game folder or `System32`, not from `D3D12`. To force a specific copy, put it in `<SDK folder>\preload\`. The plugin loads every `.dll` there at startup, and a later `LoadLibrary("name.dll")` by the game then returns the module that is already loaded.

```
<game folder>\
└── D3D12\
    ├── D3D12Core.dll
    ├── d3d12SDKLayers.dll
    └── preload\
        └── SomeOther.dll
```

Preloading is opt-in (no `preload` folder, nothing happens), runs inside `DllMain`, and does not apply to libraries Windows treats as system DLLs. Dependencies of a preloaded DLL are searched in its own folder first.

## Building

Open the **x64 Native Tools Command Prompt for VS** (an x86 prompt produces a 32-bit DLL that a 64-bit game will not load) and run:

```
cl /LD /O2 /EHsc sdkpatch.cpp /Fe:D3D12SDKPatch.asi
```

You need a recent Windows SDK (`ID3D12SDKConfiguration` must be available in `d3d12.h`). To check the architecture:

```
dumpbin /headers D3D12SDKPatch.asi | findstr machine
```

It should print `8664 machine (x64)`.

## How it works

1. On load (`DLL_PROCESS_ATTACH`), the plugin reads the SDK folder from its `.ini` (default `.\D3D12\`) and looks for `D3D12Core.dll` there.
2. It reads the file's version resource directly from the file (no `LoadLibrary`, no `version.dll`) and extracts the minor number, for example `1.620.2.0` gives `620`.
3. It obtains `ID3D12SDKConfiguration` through `D3D12GetInterface` and calls `SetSDKVersion(<version>, <folder relative to the exe>)`.
4. When the game later creates its D3D12 device, the runtime loads `D3D12Core.dll` from that folder.

`SetSDKVersion` must run **before any D3D12 device exists in the process**, which is why this is done from an ASI plugin that loads early.

## Troubleshooting

| Symptom | Likely cause |
| --- | --- |
| No log file at all | The loader did not load the `.asi`: wrong folder, wrong extension, or the DLL is 32-bit. |
| Log says `D3D12Core.dll not found in the SDK folder` | The folder in the `.ini` (default `.\D3D12\`) is wrong or does not contain the DLL. The `SDK folder:` log line shows the resolved path. |
| Log shows `SetSDKVersion ... OK` but the game fails to create a device or closes right away | The `D3D12Core.dll` and `d3d12SDKLayers.dll` versions do not match, a preview version is used without Developer Mode, or the DLL is not the x64 build. |
| `SetSDKVersion` fails | Another mod or injector (overlay, upscaler hook, etc.) created a D3D12 device before the plugin ran. Check the load order. |
| Odd graphics after switching versions | Newer SDKs can change behavior in games not tested with them. Try another version, or remove the plugin to compare against the system runtime. |

## Limitations

- The automatic detection assumes the file version of `D3D12Core.dll` looks like `1.N.x.x` with `N` equal to the number `SetSDKVersion` expects. That holds for the versions this was tested with, but Microsoft does not guarantee it. If a future version breaks the convention, the log will show the number that was used.
- The runtime wants a path relative to the exe. Folders on another drive than the game have no relative form, so they may not work.
- Tested so far with one game (Atelier Yumia) using a retail (1.620) and a preview (722) Agility SDK. Behavior in games that already export `D3D12SDKVersion` / `D3D12SDKPath` is untested.
- Do not use this in online games or with anti-cheat. Loading plugins and replacing runtime DLLs can get your account flagged or banned.

## Disclaimer

This project is not affiliated with Microsoft or any game developer. The D3D12 Agility SDK is a Microsoft product and is subject to its own license terms; this repository does not include or redistribute it. Use at your own risk.
