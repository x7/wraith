<div align="center">

# Wraith

A lightweight injectable client for Minecraft 1.7.10 and 1.8.9 on Windows, Linux and macOS.

![Minecraft](https://img.shields.io/badge/minecraft-1.7.10%20%7C%201.8.9-62b47a)
![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20linux%20%7C%20macOS-informational)
![Language](https://img.shields.io/badge/c%2B%2B-20-blue)

</div>

Wraith is a native library that gets loaded into a game that's already running. It reads the game through JNI, finds Minecraft's classes at runtime and draws its own click GUI on top with ImGui. Nothing has to be installed into the game, and it doesn't need a mod loader or a custom launcher.

## Supported clients

| Vanilla | Forge | OneClient | LabyMod | Lunar Client | Badlion Client | CheatBreaker |
|:---:|:---:|:---:|:---:|:---:|:---:|:---:|
| ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |

The injector finds running instances by itself and shows which client and version each one is.

## Features

- Click GUI with categories, search and per-module settings (toggles, modes, sliders and ranges)
- Keybinds for every module, with an optional hold-to-enable mode
- Profiles you can save, load, bind to a key and switch between in game
- Notifications when a module turns on or off
- **Allow Input** mode, so you can keep moving while the GUI is open
- Unloads cleanly without restarting the game

## Building

You need CMake 3.16+, a C++20 compiler and a JDK (for the JNI headers). Linux also requires X11 and OpenGL development headers. macOS requires Xcode Command Line Tools (`xcode-select --install`); it uses native Cocoa input and OpenGL without XQuartz.

```bash
cmake -S . -B build
cmake --build build
```

ImGui is downloaded by CMake on the first build. You end up with:

| File | What it is |
|---|---|
| `build/src/injector/wraith-injector` | The injector |
| `build/src/client/libwraith-client.so` | Linux client library |
| `build/src/client/libwraith-client.dylib` | macOS client library |

If CMake can't find the JNI headers, set `JAVA_HOME` to your JDK.

## Usage

Start Minecraft, then run the injector:

```bash
./build/src/injector/wraith-injector
```

Pick your game from the list and press **Inject**. To skip the window, pass the PID:

```bash
./build/src/injector/wraith-injector --pid <pid>
```

On Linux, the injector attaches with ptrace. If injecting fails, run it with `sudo` or allow ptrace for the session:

```bash
echo 0 | sudo tee /proc/sys/kernel/yama/ptrace_scope
```

### macOS

The macOS injector has the same process picker as Linux. Pass `--pid` to inject from the terminal instead. LLDB needs a Java runtime with the `com.apple.security.get-task-allow` entitlement; if the runtime blocks attachment, select a debug-enabled runtime in your launcher and restart Minecraft.

The default build uses your Mac's architecture. For an Intel JVM on Apple Silicon:

```bash
cmake -S . -B build-intel -DCMAKE_OSX_ARCHITECTURES=x86_64
cmake --build build-intel
./build-intel/src/injector/wraith-injector --pid <pid>
```

The overlay uses Cocoa's OpenGL buffer swap and selects the renderer for the game's OpenGL version. Metal-only renderers are unsupported. Input comes from local Cocoa events, and text entry currently assumes a US keyboard layout. Profiles use the same key values on Windows, Linux and macOS.

## Controls

| Key | Action |
|---|---|
| Right Shift | Open or close the GUI |
| Esc | Close the GUI |
| Left click | Toggle a module |
| Right click | Open a module's settings |

To bind a module, click its bind badge and press a key. **Esc** or **Backspace** clears the bind. **Unload** in the sidebar removes Wraith from the game.

## Profiles

Profiles are stored in `~/.wraith/profiles`. Save, load, bind and delete them from the **Configs** tab. A `default` profile is created the first time you inject.

## Debug logging

Logging is off by default. Set `debug` to `true` in `src/client/entry.cpp` for the client or `src/injector/main.cpp` for the injector, then rebuild. The client then logs to the game's console and to `~/.wraith/wraith.log`.

### Windows

Use a 64-bit JDK and Visual Studio 2022 Build Tools with the Desktop development with C++ workload. Set `JAVA_HOME` to your JDK, then build in PowerShell.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
.\build\src\injector\Release\wraith-injector.exe
```

The client is `build/src/client/Release/wraith-client.dll`. Release archives contain the EXE and DLL together. Keep both files in the same folder. The injector and game JVM must both be 64-bit. The process picker detects Java games by their window title. For a custom title, use `wraith-injector.exe --pid <pid>`. The game must render through OpenGL.

Profiles and logs are stored under `%USERPROFILE%/.wraith` on Windows. MinHook and GLFW are downloaded by CMake for Windows builds. GitHub Actions builds and packages Windows alongside Linux and macOS.
