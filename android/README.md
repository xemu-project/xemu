# xemu for Android (Experimental / Alpha — Android 16 & 17)

> [!WARNING]
> **Experimental / Alpha Stage:** This Android port of **xemu** is experimental and in early alpha. Stability, performance, and compatibility are still under active development.
>
> **Tested GPU:** Currently **tested only on Adreno 740** (Vulkan 1.3, `arm64-v8a`). Other mobile GPUs (Mali, Xclipse, PowerVR, and other Adreno generations) have not been tested yet.

Pure Vulkan (`arm64-v8a`, 16KB ELF page-size aligned) Android port of **xemu** targeting Android 16 (`minSdk 36`) and Android 17 (`targetSdk 37`).

## Architecture Highlights
- **Pure Vulkan end-to-end:** Uses xemu's NV2A Vulkan backend (`hw/xbox/nv2a/pgraph/vk`) exporting its composited display image via `VK_KHR_external_memory_fd` to a native Android `VkSwapchainKHR` presenter (`ui/xemu-vk.c`) with isolated `VolkInstanceTable`/`VolkDeviceTable` dispatch tables and `ImGui_ImplVulkan` (`ui/xui`). Zero OpenGL/GLES/epoxy dependency.
- **Mobile ARM64 & Vulkan Tuning:** Optional `shaderTessellationAndGeometryPointSize` support, direct AAPCS64 register-swap QEMU coroutines (`util/coroutine-sigaltstack.c`) compatible with Android ARM64 Pointer Authentication (PAC), mobile-sized TCG (`64 MiB`) and NV2A GPU buffers, and sustained performance mode.
- **SDL3 Android Runtime:** Handles Android windowing, AAudio low-latency sound output, physical Bluetooth/USB controllers, and lifecycle events (`WILL_ENTER_BACKGROUND` / `DID_ENTER_FOREGROUND` pause/resume, automatic `xemu.toml` saving, and Vulkan swapchain suspend/resume).
- **Storage & File Picking:** Stores `xemu.toml` in app-private external storage (`/sdcard/Android/data/app.xemu.xemu/files/`) and supports Android **All Files Access** (`MANAGE_EXTERNAL_STORAGE`) + SAF (`ACTION_OPEN_DOCUMENT` / `ACTION_OPEN_DOCUMENT_TREE`) so BIOS, MCPX, HDD, and `.xiso` files in `Download/` resolve to persistent POSIX paths across restarts.
- **Virtual Touch Gamepad:** Toggleable dual-stick Xbox overlay (`TouchGamepadOverlay.java`) with display-cutout safe-area insets that automatically hides when a physical controller is connected.

## Prerequisites
- Android SDK with `platforms;android-36`, `build-tools;37.0.0`, and `ndk;30.0.16248370`
- Host tools: `meson`, `ninja`, `cmake`, `pkg-config`, `python3` (+ `pyyaml`), `rustup` / `cargo`, `javac` (JDK 17+)

## Building

```bash
# 1. Cross-compile static arm64-v8a dependencies + build libxemu.so
./build.sh -p android

# 2. Package, 16KB-align (zipalign -P 16), verify symbols/ABI, and sign dist/android/xemu-debug.apk
./scripts/android-apk.sh
```

Alternatively, open `android/` in Android Studio or run `gradle -p android assembleDebug` after step 1.

## Installing & Debugging

```bash
# Install APK onto an Android 16/17 arm64-v8a device
adb install -r dist/android/xemu-debug.apk

# View xemu, Vulkan presenter, and SDL3 logs
adb logcat -s xemu xemu-vk SDL XemuActivity
```
