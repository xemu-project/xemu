/*
 * Android OS-specific Helpers, Logcat Redirection, SAF Picker & Touch Gamepad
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

#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>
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

/* Redirect stdout/stderr to Android logcat */
static int g_logcat_pipe[2] = { -1, -1 };

static void *logcat_thread_fn(void *arg)
{
    (void)arg;
    char buf[1024];
    ssize_t n;
    while ((n = read(g_logcat_pipe[0], buf, sizeof(buf) - 1)) > 0) {
        if (buf[n - 1] == '\n') {
            n--;
        }
        buf[n] = '\0';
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

void xemu_android_open_file_dialog(xemu_android_file_cb cb, void *userdata)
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
    jmethodID mid = (*env)->GetMethodID(env, cls, "openDocumentPicker", "()V");
    if (mid) {
        (*env)->CallVoidMethod(env, activity, mid);
    }
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, activity);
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
