/*
 * Android OS-specific Helpers, Logcat + File Logging, Crash Handler,
 * SAF Picker & Virtual Touch Gamepad JNI
 *
 * Copyright (C) 2026 xemu contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "xemu-os-utils.h"
#include "xemu-input.h"
#include "xemu-settings.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>
#include <ucontext.h>
#include <unistd.h>

JNIEXPORT void JNICALL
Java_app_xemu_xemu_XemuActivity_nativeOnFilePicked(JNIEnv *env, jclass cls,
                                                   jstring jpath);
JNIEXPORT void JNICALL
Java_app_xemu_xemu_XemuActivity_nativeSetTouchGamepadState(
    JNIEnv *env, jclass cls, jint buttons, jint lx, jint ly, jint rx, jint ry,
    jint lt, jint rt);
JNIEXPORT jboolean JNICALL
Java_app_xemu_xemu_XemuActivity_nativeHasPhysicalController(JNIEnv *env,
                                                            jclass cls);

const char *xemu_get_os_info(void)
{
    static char os_info[256];
    static int initialized = 0;

    if (!initialized) {
        char release[PROP_VALUE_MAX] = { 0 };
        char sdk[PROP_VALUE_MAX] = { 0 };
        char model[PROP_VALUE_MAX] = { 0 };

        __system_property_get("ro.build.version.release", release);
        __system_property_get("ro.build.version.sdk", sdk);
        __system_property_get("ro.product.model", model);

        snprintf(os_info, sizeof(os_info), "Android %s (API %s, %s)",
                 release[0] ? release : "unknown",
                 sdk[0] ? sdk : "unknown",
                 model[0] ? model : "unknown");
        initialized = 1;
    }

    return os_info;
}

/* Native crash handler + stdout/stderr tee to logcat and xemu-last.log */
static int g_logcat_pipe[2] = { -1, -1 };
static int g_log_file_fd = -1;
static char g_crash_log_path[512] = { 0 };

static void android_crash_signal_handler(int sig, siginfo_t *info, void *ucontext)
{
    void *pc = info ? info->si_addr : NULL;
    void *lr = NULL;
    uint32_t insn = 0;
#if defined(__aarch64__)
    if (ucontext) {
        ucontext_t *uc = (ucontext_t *)ucontext;
        pc = (void *)uc->uc_mcontext.pc;
        lr = (void *)uc->uc_mcontext.regs[30];
        if (sig == SIGILL && pc && (((uintptr_t)pc & 3) == 0)) {
            insn = *(const uint32_t *)pc;
        }
    }
#else
    (void)ucontext;
#endif
    Dl_info dl_pc = { 0 };
    Dl_info dl_lr = { 0 };
    int have_pc = pc ? dladdr(pc, &dl_pc) : 0;
    int have_lr = lr ? dladdr(lr, &dl_lr) : 0;

    uintptr_t pc_off = (have_pc && dl_pc.dli_fbase)
                           ? ((uintptr_t)pc - (uintptr_t)dl_pc.dli_fbase)
                           : 0;
    uintptr_t lr_off = (have_lr && dl_lr.dli_fbase)
                           ? ((uintptr_t)lr - (uintptr_t)dl_lr.dli_fbase)
                           : 0;

    if (g_crash_log_path[0]) {
        int fd = open(g_crash_log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            char msg[1024];
            int len = snprintf(
                msg, sizeof(msg),
                "Native crash caught!\n"
                "Signal: %d\n"
                "Code: %d\n"
                "Fault addr: %p\n"
                "PC: %p (off=0x%lx, mod=%s, sym=%s)\n"
                "LR: %p (off=0x%lx, mod=%s, sym=%s)\n"
                "Insn: 0x%08x\n",
                sig, info ? info->si_code : 0, info ? info->si_addr : NULL,
                pc, (unsigned long)pc_off,
                (have_pc && dl_pc.dli_fname) ? dl_pc.dli_fname : "(none/jit)",
                (have_pc && dl_pc.dli_sname) ? dl_pc.dli_sname : "(none)",
                lr, (unsigned long)lr_off,
                (have_lr && dl_lr.dli_fname) ? dl_lr.dli_fname : "(none/jit)",
                (have_lr && dl_lr.dli_sname) ? dl_lr.dli_sname : "(none)",
                insn);
            if (len > 0) {
                ssize_t ignored = write(fd, msg, (size_t)len);
                (void)ignored;
            }
            close(fd);
        }
    }
    __android_log_print(
        ANDROID_LOG_FATAL, "xemu",
        "Native crash sig=%d code=%d pc=%p (off=0x%lx sym=%s) lr=%p (off=0x%lx sym=%s) insn=0x%08x",
        sig, info ? info->si_code : 0,
        pc, (unsigned long)pc_off,
        (have_pc && dl_pc.dli_sname) ? dl_pc.dli_sname : "(none)",
        lr, (unsigned long)lr_off,
        (have_lr && dl_lr.dli_sname) ? dl_lr.dli_sname : "(none)",
        insn);
    signal(sig, SIG_DFL);
    raise(sig);
}

static void install_crash_handlers(const char *log_dir)
{
    if (log_dir && log_dir[0]) {
        snprintf(g_crash_log_path, sizeof(g_crash_log_path),
                 "%s/xemu-crash.log", log_dir);
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = android_crash_signal_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
}

static void *logcat_thread_fn(void *arg)
{
    (void)arg;
    char buf[1024];
    ssize_t n;
    while ((n = read(g_logcat_pipe[0], buf, sizeof(buf) - 1)) > 0) {
        if (g_log_file_fd >= 0) {
            ssize_t ignored = write(g_log_file_fd, buf, (size_t)n);
            (void)ignored;
        }
        ssize_t log_len = n;
        if (buf[log_len - 1] == '\n') {
            log_len--;
        }
        buf[log_len] = '\0';
        __android_log_write(ANDROID_LOG_INFO, "xemu", buf);
    }
    return NULL;
}

void xemu_android_redirect_stdio_to_logcat(void)
{
    static bool started = false;
    if (started) {
        return;
    }

    const char *ext_dir = SDL_GetAndroidExternalStoragePath();
    if (!ext_dir || !ext_dir[0]) {
        ext_dir = SDL_GetAndroidInternalStoragePath();
    }
    if (ext_dir && ext_dir[0]) {
        char log_path[512];
        char prev_log_path[512];
        snprintf(log_path, sizeof(log_path), "%s/xemu-last.log", ext_dir);
        snprintf(prev_log_path, sizeof(prev_log_path), "%s/xemu-prev.log", ext_dir);
        rename(log_path, prev_log_path);
        g_log_file_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        install_crash_handlers(ext_dir);
    }

    if (pipe(g_logcat_pipe) != 0) {
        return;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(g_logcat_pipe[1], STDOUT_FILENO);
    dup2(g_logcat_pipe[1], STDERR_FILENO);

    pthread_t tid;
    if (pthread_create(&tid, NULL, logcat_thread_fn, NULL) == 0) {
        pthread_detach(tid);
        started = true;
    }
}

/* Thread-safe SAF file picker queue (marshaled to SDL main thread) */
static pthread_mutex_t g_picker_lock = PTHREAD_MUTEX_INITIALIZER;
static xemu_android_file_cb g_picker_cb = NULL;
static void *g_picker_userdata = NULL;
static bool g_picker_ready = false;
static char *g_picker_result_path = NULL;

static void android_launch_picker(const char *java_method_name,
                                  xemu_android_file_cb cb, void *userdata)
{
    pthread_mutex_lock(&g_picker_lock);
    g_picker_cb = cb;
    g_picker_userdata = userdata;
    g_picker_ready = false;
    g_free(g_picker_result_path);
    g_picker_result_path = NULL;
    pthread_mutex_unlock(&g_picker_lock);

    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!env || !activity) {
        return;
    }

    jclass cls = (*env)->GetObjectClass(env, activity);
    jmethodID mid = (*env)->GetMethodID(env, cls, java_method_name, "()V");
    if (mid) {
        (*env)->CallVoidMethod(env, activity, mid);
    }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, activity);
}

void xemu_android_open_file_dialog(xemu_android_file_cb cb, void *userdata)
{
    android_launch_picker("openDocumentPicker", cb, userdata);
}

void xemu_android_open_folder_dialog(xemu_android_file_cb cb, void *userdata)
{
    android_launch_picker("openFolderPicker", cb, userdata);
}

JNIEXPORT void JNICALL
Java_app_xemu_xemu_XemuActivity_nativeOnFilePicked(JNIEnv *env, jclass cls,
                                                   jstring jpath)
{
    (void)cls;
    const char *path = NULL;
    if (jpath) {
        path = (*env)->GetStringUTFChars(env, jpath, NULL);
    }

    pthread_mutex_lock(&g_picker_lock);
    g_free(g_picker_result_path);
    g_picker_result_path = (path && path[0]) ? g_strdup(path) : NULL;
    g_picker_ready = true;
    pthread_mutex_unlock(&g_picker_lock);

    if (jpath && path) {
        (*env)->ReleaseStringUTFChars(env, jpath, path);
    }
}

/* Thread-safe virtual touch gamepad state (marshaled to SDL main thread) */
static pthread_mutex_t g_touch_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_touch_dirty = false;
static uint16_t g_touch_buttons = 0;
static int16_t g_touch_axes[CONTROLLER_AXIS__COUNT] = { 0 };

JNIEXPORT void JNICALL
Java_app_xemu_xemu_XemuActivity_nativeSetTouchGamepadState(
    JNIEnv *env, jclass cls, jint buttons, jint lx, jint ly, jint rx, jint ry,
    jint lt, jint rt)
{
    (void)env;
    (void)cls;

    pthread_mutex_lock(&g_touch_lock);
    g_touch_buttons = (uint16_t)(buttons & 0x7FFF);
    g_touch_axes[CONTROLLER_AXIS_LSTICK_X] = (int16_t)lx;
    g_touch_axes[CONTROLLER_AXIS_LSTICK_Y] = (int16_t)ly;
    g_touch_axes[CONTROLLER_AXIS_RSTICK_X] = (int16_t)rx;
    g_touch_axes[CONTROLLER_AXIS_RSTICK_Y] = (int16_t)ry;
    g_touch_axes[CONTROLLER_AXIS_LTRIG] = (int16_t)lt;
    g_touch_axes[CONTROLLER_AXIS_RTRIG] = (int16_t)rt;
    g_touch_dirty = true;
    pthread_mutex_unlock(&g_touch_lock);
}

void xemu_android_drain_pending_events(void)
{
    /* Drain SAF file picker callback on SDL main thread */
    xemu_android_file_cb cb = NULL;
    void *userdata = NULL;
    char *picked_path = NULL;

    pthread_mutex_lock(&g_picker_lock);
    if (g_picker_ready) {
        cb = g_picker_cb;
        userdata = g_picker_userdata;
        picked_path = g_picker_result_path;
        g_picker_cb = NULL;
        g_picker_userdata = NULL;
        g_picker_result_path = NULL;
        g_picker_ready = false;
    }
    pthread_mutex_unlock(&g_picker_lock);

    if (cb) {
        cb(userdata, picked_path);
        xemu_settings_save();
    }
    g_free(picked_path);

    /* Apply staged virtual touch gamepad state on SDL main thread */
    bool apply_touch = false;
    uint16_t buttons = 0;
    int16_t axes[CONTROLLER_AXIS__COUNT] = { 0 };

    pthread_mutex_lock(&g_touch_lock);
    if (g_touch_dirty) {
        buttons = g_touch_buttons;
        memcpy(axes, g_touch_axes, sizeof(axes));
        g_touch_dirty = false;
        apply_touch = true;
    }
    pthread_mutex_unlock(&g_touch_lock);

    if (apply_touch) {
        ControllerState *state = xemu_input_get_bound(0);
        if (state) {
            state->buttons = buttons;
            memcpy(state->axis, axes, sizeof(axes));
            xemu_input_update_controller(state);
        }
    }
}

JNIEXPORT jboolean JNICALL
Java_app_xemu_xemu_XemuActivity_nativeHasPhysicalController(JNIEnv *env,
                                                            jclass cls)
{
    (void)env;
    (void)cls;
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    if (ids) {
        SDL_free(ids);
    }
    return count > 0 ? JNI_TRUE : JNI_FALSE;
}
