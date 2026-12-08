# Wraith

A lightweight injectable client for Minecraft 1.7.10 and 1.8.9 on Linux.

Wraith is a native library that gets loaded into a running game. It draws its own click GUI on top of the game with ImGui, reads the game through JNI and finds Minecraft's classes at runtime, so it works on the obfuscated vanilla jar without any mods or a custom launcher.

## Support

| | |
|---|---|
| Versions | 1.7.10, 1.8.9 |
| Clients | Vanilla |
| Platform | Linux x86_64, X11 |

## Building

You need CMake 3.16+, a C++17 compiler, the X11 and OpenGL development headers and a JDK (for the JNI headers).

```bash
cmake -S . -B build
cmake --build build
```

ImGui is downloaded by CMake on the first build. This gives you two files:

- `build/src/injector/wraith-injector`
- `build/src/client/libwraith-client.so`

If CMake can't find the JNI headers, set `JAVA_HOME` to your JDK.

## Usage

Start Minecraft, then run the injector:

```bash
./build/src/injector/wraith-injector
```

Pick the game from the list and press **Inject**. To skip the window, pass the PID:

```bash
./build/src/injector/wraith-injector --pid <pid>
```

The injector attaches with ptrace. If injecting fails, either run it with `sudo` or allow ptrace for the session:

```bash
echo 0 | sudo tee /proc/sys/kernel/yama/ptrace_scope
```

## In game

- **Right Shift** opens and closes the GUI. **Esc** also closes it.
- Click a module to toggle it. Right click or use the gear to open its settings.
- Click a module's bind badge and press a key to bind it. **Esc** or **Backspace** clears the bind.
- **Allow Input** on the GUI module lets you keep playing while the GUI is open.
- **Unload** in the sidebar removes Wraith from the game.

## Profiles

Profiles live in `~/.wraith/profiles`. Save, load, bind and delete them from the Configs tab. The `default` profile is created on first launch.

## Debug logging

Logging is off by default. Set `debug` to `true` in `src/client/entry.cpp` (client) or `src/injector/main.cpp` (injector) and rebuild. The client then logs to the game's console and to `~/.wraith/wraith.log`.
