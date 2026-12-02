# xemu for Android (Android 16 & 17)

Pure Vulkan (`arm64-v8a`, 16KB ELF page-size aligned) Android port of **xemu** targeting Android 16 (`minSdk 36`) and Android 17 (`targetSdk 37`).

## Architecture Highlights
- **Pure Vulkan end-to-end:** Uses xemu's NV2A Vulkan backend (`hw/xbox/nv2a/pgraph/vk`) exporting its composited display image via `VK_KHR_external_memory_fd` to a native Android `VkSwapchainKHR` presenter (`ui/xemu-vk.c`) with `ImGui_ImplVulkan` (`ui/xui`). Zero OpenGL/GLES/epoxy dependency.
- **SDL3 Android Runtime:** Handles Android windowing, AAudio sound output, physical Bluetooth/USB controllers, and lifecycle events (`WILL_ENTER_BACKGROUND` / `DID_ENTER_FOREGROUND` pause/resume & Vulkan swapchain suspend/resume).
- **Storage & File Picking:** Stores `xemu.toml` in app-private external storage (`/sdcard/Android/data/app.xemu.xemu/files/`) and bridges xemu's file pickers to Android's Storage Access Framework (`ACTION_OPEN_DOCUMENT`), copying small BIOS/MCPX images into app storage and passing `/proc/self/fd/<fd>` for `.xiso` images.
- **Virtual Touch Gamepad:** Toggleable dual-stick Xbox overlay (`TouchGamepadOverlay.java`) with display-cutout safe-area insets that automatically hides when a physical controller is connected.

## Prerequisites
- Android SDK with `platforms;android-36`, `build-tools;37.0.0`, and `ndk;30.0.16248370`
- Host tools: `meson`, `ninja`, `cmake`, `pkg-config`, `python3` (+ `pyyaml`), `rustup` / `cargo`, `javac` (JDK 17+)

## Building

```bash
# 1. Cross-compile static arm64-v8a dependencies + build libxemu.so
./build.sh -p android

# 2. Package, 16KB-align (zipalign -P 16), and sign dist/android/xemu-debug.apk
./scripts/android-apk.sh
```

Alternatively, open `android/` in Android Studio or run `gradle -p android assembleDebug` after step 1.

## Installing & Debugging

```bash
# Install APK onto an Android 16/17 arm64-v8a device
adb install -r dist/android/xemu-debug.apk

# Optional: push BIOS/MCPX/HDD directly to app-private external storage
adb push mcpx_1.0.bin Complex_4627.bin xbox_hdd.qcow2 \
  /sdcard/Android/data/app.xemu.xemu/files/

# View xemu, Vulkan presenter, and SDL3 logs
adb logcat -s xemu xemu-vk SDL XemuActivity
```
