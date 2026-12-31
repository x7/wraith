<div align="center">

# Wraith

**A lightweight injectable client for Minecraft 1.7.10 and 1.8.9**

[![Minecraft](https://img.shields.io/badge/minecraft-1.7.10%20%7C%201.8.9-62b47a?style=flat-square)](#supported-clients)
[![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20%7C%20macOS-555?style=flat-square)](#download)
[![C++](https://img.shields.io/badge/C%2B%2B-20-00599c?style=flat-square)](#building)
[![Release](https://img.shields.io/github/actions/workflow/status/x7/wraith/release.yml?branch=main&label=build&style=flat-square)](https://github.com/x7/wraith/actions/workflows/release.yml)

[Download](#download) · [Usage](#usage) · [Modules](#modules) · [Controls](#controls) · [Building](#building)

</div>

---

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

## Download

Every push to `main` is built for all three platforms and published as the [latest build](https://github.com/x7/wraith/releases/tag/latest).

| Platform | Archive | Contents |
|---|---|---|
| Windows | [`wraith-windows.zip`](https://github.com/x7/wraith/releases/download/latest/wraith-windows.zip) | `wraith-injector.exe`, `wraith-client.dll` |
| Linux | [`wraith-linux.tar.gz`](https://github.com/x7/wraith/releases/download/latest/wraith-linux.tar.gz) | `wraith-injector`, `libwraith-client.so` |
| macOS | [`wraith-macos.zip`](https://github.com/x7/wraith/releases/download/latest/wraith-macos.zip) | `wraith-injector`, `libwraith-client.dylib` (Apple Silicon + Intel) |

Keep the injector and the client library in the same folder.

## Usage

Start Minecraft, then run the injector. Pick your game from the list and press **Inject**. To skip the window, pass the PID with `--pid <pid>`.

<details>
<summary><b>Windows</b></summary>

<br>

```powershell
.\wraith-injector.exe
```

- The injector and the game's JVM must both be 64-bit.
- The process picker detects Java games by their window title. For a custom title, use `wraith-injector.exe --pid <pid>`.
- The game must render through OpenGL.

</details>

<details>
<summary><b>Linux</b></summary>

<br>

```bash
./wraith-injector
```

The injector attaches with ptrace. If injecting fails, run it with `sudo` or allow ptrace for the session:

```bash
echo 0 | sudo tee /proc/sys/kernel/yama/ptrace_scope
```

</details>

<details>
<summary><b>macOS</b></summary>

<br>

```bash
./wraith-injector
```

- LLDB needs a Java runtime with the `com.apple.security.get-task-allow` entitlement. If the runtime blocks attachment, select a debug-enabled runtime in your launcher and restart Minecraft.
- The overlay uses Cocoa's OpenGL buffer swap and picks the renderer for the game's OpenGL version. Metal-only renderers are unsupported.
- Input comes from local Cocoa events, and text entry currently assumes a US keyboard layout.

</details>

## Modules

<table>
<tr>
<th>Combat</th>
<th>Movement</th>
<th>Utility</th>
<th>Visuals</th>
</tr>
<tr valign="top">
<td>

Aim Assist<br>
Auto Weapon<br>
Hit Select<br>
Hitboxes<br>
Left Clicker<br>
Piercing<br>
Reach<br>
Right Clicker<br>
Sprint Reset<br>
Velocity<br>
Weapons

</td>
<td>

Fast Accel<br>
Instant Stop<br>
Inventory Walk<br>
Keep Sprint<br>
No Jump Delay<br>
No Slow<br>
Null Move<br>
Safe Walk<br>
Sprint

</td>
<td>

Auto Rod<br>
Auto Tool<br>
Blink<br>
Block In<br>
Bridge Assist<br>
Chest Stealer<br>
Clutch<br>
Fake Lag<br>
Fast Mine<br>
Fast Place<br>
Friends<br>
Ghost Hand<br>
Inventory Manager<br>
Item Use Fix<br>
Mouse Delay Fix<br>
No Hit Delay<br>
No Use Delay<br>
Ping Fix<br>
Timer

</td>
<td>

Anti Debuff<br>
Block ESP<br>
Chams<br>
Chest ESP<br>
Freecam<br>
Freelook<br>
Item ESP<br>
Module List<br>
Nametags<br>
No Hurt Cam<br>
Player ESP<br>
Pointers<br>
Trajectories

</td>
</tr>
</table>

## Controls

| Key | Action |
|---|---|
| <kbd>Right Shift</kbd> | Open or close the GUI |
| <kbd>Esc</kbd> | Close the GUI |
| Left click | Toggle a module |
| Right click | Open a module's settings |

To bind a module, click its bind badge and press a key. <kbd>Esc</kbd> or <kbd>Backspace</kbd> clears the bind. **Unload** in the sidebar removes Wraith from the game.

## Profiles

Profiles live in `~/.wraith/profiles` (`%USERPROFILE%\.wraith\profiles` on Windows). Save, load, bind and delete them from the **Configs** tab. A `default` profile is created the first time you inject, and key values are the same on every platform, so profiles can be shared between them.

## Building

You need CMake 3.16+, a C++20 compiler and a JDK for the JNI headers. Dependencies (ImGui, plus MinHook and GLFW on Windows) are downloaded by CMake on the first build. If CMake can't find the JNI headers, set `JAVA_HOME` to your JDK.

<details>
<summary><b>Windows</b></summary>

<br>

Use a 64-bit JDK and Visual Studio 2022 Build Tools with the **Desktop development with C++** workload. Then in PowerShell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
```

Output: `build\src\injector\Release\wraith-injector.exe` and `build\src\client\Release\wraith-client.dll`.

</details>

<details>
<summary><b>Linux</b></summary>

<br>

Install the X11 and OpenGL development headers, then:

```bash
cmake -S . -B build
cmake --build build
```

Output: `build/src/injector/wraith-injector` and `build/src/client/libwraith-client.so`.

</details>

<details>
<summary><b>macOS</b></summary>

<br>

Install the Xcode Command Line Tools (`xcode-select --install`). Wraith uses native Cocoa input and OpenGL, so XQuartz isn't needed.

```bash
cmake -S . -B build
cmake --build build
```

Output: `build/src/injector/wraith-injector` and `build/src/client/libwraith-client.dylib`.

The default build targets your Mac's architecture. For an Intel JVM on Apple Silicon:

```bash
cmake -S . -B build-intel -DCMAKE_OSX_ARCHITECTURES=x86_64
cmake --build build-intel
```

</details>

## Debug logging

Logging is off by default. Set `debug` to `true` in `src/client/entry.cpp` for the client or `src/injector/main.cpp` for the injector, then rebuild. The client then logs to the game's console and to `~/.wraith/wraith.log` (`%USERPROFILE%\.wraith\wraith.log` on Windows).
