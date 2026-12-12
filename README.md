# WIP, it has lot of crashes now

# SnowRunner startup fix for GameNative

This mod fixes snowrunner crashes when running inside gamenative, tested on samsung s25

Problem: The game crashes after few seconds of loading (wheel on the screen). If you dont approach this moment, try change config. Mine: proton-11.0.2-arm64ec-1, Wrapper-gamenative, Turnip Gen8 V30, DXVK 3.1.1-0

---

Vibecoded by GPT-6.3 Astra (Medium) X GPT-6.2 Sol (XHigh)

(Safeguards stopped doing this mod 3 times lol)

---

## Install

1. Close SnowRunner. Use your existing Steam installation in GameNative and launch from the SnowRunner library entry.
2. Copy dinput8.dll from Releases or build it yourself from sources, paste into `SnowRunner/Sources/Bin/`, near `SnowRunner.exe`. If a `dinput8.dll` already exists, back it up before replacing it.
3. In the **SnowRunner** container, open the environment settings and set `WINEDLLOVERRIDES` to `dinput8=n,b`. If the variable already has other overrides, keep them and append `;dinput8=n,b`. Update any existing `dinput8` entry in place.
4. Start SnowRunner. To confirm that the patch loaded, enable Wine debug logging with the `debugstr` channel and look for `[SRTrace] startup heap fix active`.

The [binary checksum](release/SHA256SUMS.txt) is listed alongside the DLL. In PowerShell, run `Get-FileHash .\release\dinput8.dll` from the repository root to verify it.

## Build from source

Install Visual Studio 2022 or Visual Studio Build Tools with **Desktop development with C++** and a Windows SDK. On Windows, run:

```bat
build.cmd
```

The script produces `build/dinput8.dll`, runs the local self-test, and lists the DLL's exports. The DLL in `release/` is the binary tested on the S25.

## What the mod changes

During startup, the game can pass an invalid old string buffer to its allocator. The mod checks that buffer at the affected call site before asking the allocator to release it. It forwards DirectInput calls to the system library.

The included build writes diagnostic messages to Wine's `debugstr` channel and, when a configured shared path is available, to a local `SnowRunner-S25-trace.log`. The two known crash locations can also emit a short instruction trace. The mod has no network code.
