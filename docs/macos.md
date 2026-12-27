# macOS

Lyren builds and runs on macOS (Apple silicon, macOS 26 or later) with the same UI, renderer and decoders as on Linux. The platform layer is in `src/mac`:

| Linux | macOS |
|---|---|
| Wayland window, input, text-input-v3, clipboard (`src/wl`) | NSWindow / NSView with a CAMetalLayer, NSTextInputClient, NSPasteboard (`src/mac/cocoa.m`) |
| wlr-layer-shell (desktop lyrics, tray popup) | borderless transparent NSPanel; clicks outside the input region fall through |
| Vulkan on Wayland | Vulkan on MoltenVK, linked directly (`VK_EXT_metal_surface`) |
| PipeWire | CoreAudio (`src/mac/audio_output.cpp`, `src/mac/coreaudio.m`) |
| epoll event loop | kqueue, driven by the main CFRunLoop so it keeps running through live resize and menus (`src/mac/loop.cpp`) |
| fontconfig's installed configuration | rules built into the app (`src/mac/fonts.conf`) |
| inotify | FSEvents (`src/mac/fswatch.*`) |
| systemd-creds | login keychain (`src/mac/creds.cpp`) |
| MPRIS | Now Playing and the media keys (MPNowPlayingInfoCenter) |
| XDG portal global shortcuts | system hot keys (Carbon), which need no permission (`src/mac/shortcuts.cpp`) |
| StatusNotifierItem | menu bar status item |
| XDG portal colour scheme | system appearance |

`src/mac/include` shadows the few Linux headers the shared code includes (`wl/*.hpp`, `linux/input-event-codes.h`, `malloc.h`, `sys/epoll.h`), so the shared code needs almost no platform cases.

## Building

The C++ code needs GCC 16 (C++26 contracts, `#embed`, libstdc++'s `std::inplace_vector`); Apple Clang builds only the Objective-C glue, which talks to the C++ side through plain C headers. C++ libraries must use the same runtime, so TagLib and fdk-aac (no longer in Homebrew) are built from source by CMake.

```sh
brew bundle --file packaging/macos/Brewfile
cmake --preset macos
cmake --build --preset macos -j2
./build-macos/lyren
```

Do not install Homebrew's `taglib`: its headers would shadow the TagLib built for GCC.

### App bundle

```sh
LYREN_CODESIGN_IDENTITY="Apple Development: …" packaging/macos/make-app.sh build-macos
cp -R build-macos/Lyren.app /Applications/
```

The script copies the Homebrew libraries Lyren links into `Lyren.app/Contents/Frameworks` and renders the icon from `assets/lyren.svg`. The bundle runs without Homebrew, on the macOS it was built on or later: Homebrew's libraries target the system they are installed on. Without `LYREN_CODESIGN_IDENTITY` the bundle is signed ad hoc, and every rebuild then asks again for keychain access to the saved sign-ins; a stable signing identity keeps the "Always Allow" answer.

## Tests

```sh
cmake --preset macos -DLYREN_TEST_GRAPHICS=ON
cmake --build --preset macos -j2
ctest --test-dir build-macos --output-on-failure
```

`LYREN_TEST_GRAPHICS` adds the view and renderer tests, which need no compositor here. The keychain is off until `main` turns it on for a normal start, so tests and `--script` runs keep sign-ins in memory: they never read or change the user's, and never bring up a password prompt. They also show their windows without taking the keyboard.

## Differences

- The traffic lights replace the app's own window buttons. `Ui::titlebar_start` is where the title bar is free of them; anything drawn there (the now-playing page, the folded sidebar's navigation) starts after it.
- The defaults for fonts are the system's (SF and PingFang SC). Closing the window keeps the music playing; the Dock icon brings it back.
- Shortcuts written as `Ctrl+…` use ⌘, `Alt` is ⌥ and `Super` is ⌃, and show as such. The window's fullscreen (the green button, ⌃⌘F) is separate from the now-playing page's immersive mode (its button, F), which enlarges the lyrics within the window as it is; on Linux they are one. Back and forward are ⌘[ and ⌘], settings are ⌘,. Text fields follow the system's editing keys (⌥← by word, ⌘← to the line's start, ⌘⌫, ⌃A …).
- Config and state live in `~/Library/Application Support/lyren`, the cache in `~/Library/Caches/lyren` (the `XDG_*_HOME` variables still win). Sign-ins are stored in the login keychain under "Lyren".
- Media keys reach Lyren once it has played something in the session; before that macOS hands them to Music.
- Global shortcuts are bindings like the others (the `global_*` settings, "Global control" in the shortcut sheet): ⌃⌥⌘ with Space, [, ] and D by default. They need a modifier or a function key.
- Finder opens audio files, playlists and folders in the running Lyren (Open With, or dropped on the Dock icon). A double click does so where macOS picks Lyren among the players installed; "Set as default" in the general settings claims the remaining audio types, each of which macOS has the user confirm.
- On a screen with a notch the lyrics island hangs from it (`desktop_lyrics.island.notch`, "Join the notch" in the lyrics settings): the cover and the level meter on either side, the line below. Pointing at the notch opens the card; the line itself lets clicks through, and thins out while the pointer is over it. Paused, it all goes behind the notch. Screens without one, and the setting turned off, keep the pill. Desktop lyrics of either kind stay put while desktops slide past, in a space of their own made with private calls (`stay_put` in `src/mac/cocoa.m`).
- There is no update check (`interface.check_updates`, and its rows in the general settings): the releases are Linux packages.
- "User data" in the general settings and `--purge` also delete the sign-ins from the keychain. The GNOME Shell extension and the D-Bus interface that feeds it are left out (`src/mac/gnome.cpp`).
- Exclusive output and `--toggle` / `--next` / `--open` remote commands to a running instance are not available yet, and their settings are hidden.
