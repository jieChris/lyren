# macOS

Lyren builds on macOS (Apple silicon, macOS 27) with the same UI, renderer and decoders as on Linux. The platform layer is in `src/mac`:

| Linux | macOS |
|---|---|
| Wayland window, input, text-input-v3, clipboard (`src/wl`) | NSWindow / NSView with a CAMetalLayer, NSTextInputClient, NSPasteboard (`src/mac/cocoa.m`) |
| wlr-layer-shell (desktop lyrics, tray popup) | borderless transparent NSPanel; clicks outside the input region fall through |
| Vulkan on Wayland | Vulkan on MoltenVK (`VK_EXT_metal_surface`, portability enumeration) |
| PipeWire | CoreAudio (`src/mac/audio_output.cpp`, `src/mac/coreaudio.m`) |
| epoll event loop | kqueue, driven by the main CFRunLoop so it keeps running through live resize and menus (`src/mac/loop.cpp`) |
| inotify | FSEvents (`src/mac/fswatch.*`) |
| systemd-creds | login keychain (`src/mac/creds.cpp`) |
| MPRIS | Now Playing and the media keys (MPNowPlayingInfoCenter) |
| StatusNotifierItem | menu bar status item |
| XDG portal colour scheme | system appearance |

`src/mac/include` shadows the few Linux headers the shared code includes (`wl/*.hpp`, `linux/input-event-codes.h`, `malloc.h`, `sys/epoll.h`), so the shared code needs almost no platform cases.

## Building

The C++ code needs GCC 16 (C++26 contracts, `#embed`, libstdc++'s `std::inplace_vector`); Apple Clang builds only the Objective-C glue, which talks to the C++ side through plain C headers. C++ libraries must use the same runtime, so TagLib and fdk-aac (no longer in Homebrew) are built from source by CMake.

```sh
brew install gcc cmake ninja pkgconf molten-vk vulkan-loader vulkan-headers shaderc \
  curl openssl mpg123 flac libogg opus libvorbis freetype harfbuzz fontconfig libpng \
  jpeg-turbo webp giflib qrencode sqlite libxkbcommon utf8cpp doctest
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

The script copies the Homebrew libraries Lyren links into `Lyren.app/Contents/Frameworks` and renders the icon from `assets/lyren.svg`. The Vulkan driver (`molten-vk`) and the fontconfig configuration still come from Homebrew. Without `LYREN_CODESIGN_IDENTITY` the bundle is signed ad hoc, and every rebuild then asks again for keychain access to the saved sign-ins; a stable signing identity keeps the "Always Allow" answer.

## Differences

- Keyboard shortcuts written as `ctrl+…` use ⌘ (Command); the Control key reports as `super`.
- Config, state and credentials live in `~/Library/Application Support/lyren`, the cache in `~/Library/Caches/lyren` (the `XDG_*_HOME` variables still win). Sign-ins are stored in the login keychain under "Lyren".
- Media keys reach Lyren once it has played something in the session; before that macOS hands them to Music.
- Global shortcuts and `--toggle` / `--next` / `--open` remote commands to a running instance are not available yet.
