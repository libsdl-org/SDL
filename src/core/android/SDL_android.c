/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/
#include "SDL_internal.h"

#ifdef SDL_PLATFORM_ANDROID

// Uncomment this so that gamepad events are first sent as commands to main SDLThread
// #define SDL_ANDROID_GAMEPAD_AS_RPC

// Uncomment this to log commands sent between SDLActivity and main SDLThread
// #define DEBUG_RPC

// Uncomment this to log messages entering and exiting methods in this file
// #define DEBUG_JNI

// Uncomment to measure latency with touch event
// #define MEASURE_LATENCY

#include "SDL_android.h"

#include "../../events/SDL_events_c.h"
#ifndef SDL_VIDEO_DISABLED
#include "../../video/android/SDL_androidkeyboard.h"
#include "../../video/android/SDL_androidmouse.h"
#include "../../video/android/SDL_androidtouch.h"
#include "../../video/android/SDL_androidpen.h"
#include "../../video/android/SDL_androidvideo.h"
#include "../../video/android/SDL_androidwindow.h"
#endif
#include "../../video/android/SDL_androidevents.h"
#include "../../joystick/android/SDL_sysjoystick_c.h"
#include "../../haptic/android/SDL_syshaptic_c.h"
#include "../../hidapi/android/hid.h"
#include "../../SDL_hints_c.h"
#include "../../main/android/SDL_sysmain_callbacks.h"

#include <android/log.h>
#include <android/configuration.h>
#include <android/asset_manager_jni.h>
#include <sys/system_properties.h>
#include <pthread.h>
#include <sys/types.h>
#include <unistd.h>
#include <dlfcn.h>
#include <time.h>

#define LOGI(...) ((void)__android_log_print(ANDROID_LOG_INFO, "SDL", __VA_ARGS__))
#define LOGE(...) ((void)__android_log_print(ANDROID_LOG_ERROR, "SDL", __VA_ARGS__))

#define SDL_JAVA_PREFIX                               org_libsdl_app
#define CONCAT1(prefix, class, function)              CONCAT2(prefix, class, function)
#define CONCAT2(prefix, class, function)              Java_##prefix##_##class##_##function
#define SDL_JAVA_INTERFACE(function)                  CONCAT1(SDL_JAVA_PREFIX, SDLActivity, function)
#define SDL_JAVA_AUDIO_INTERFACE(function)            CONCAT1(SDL_JAVA_PREFIX, SDLAudioManager, function)
#define SDL_JAVA_CONTROLLER_INTERFACE(function)       CONCAT1(SDL_JAVA_PREFIX, SDLControllerManager, function)
#define SDL_JAVA_INTERFACE_INPUT_CONNECTION(function) CONCAT1(SDL_JAVA_PREFIX, SDLInputConnection, function)



// The SDLControllerManager Java class backs both the joystick and haptic subsystems.
// Haptic requires joystick (enforced in CMake), so gating on joystick covers both.
#ifndef SDL_JOYSTICK_DISABLED
#define SDL_ANDROID_NEED_CONTROLLER_MANAGER
#endif

// Java class SDLActivity
JNIEXPORT jstring JNICALL SDL_JAVA_INTERFACE(nativeGetVersion)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetupJNI)(
    JNIEnv *env, jclass cls);

JNIEXPORT jint JNICALL SDL_JAVA_INTERFACE(nativeGetCompiledSubsystems)(
    JNIEnv *env, jclass jcls);

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeIsHIDAPIEnabled)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeInitMainThread)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeCleanupMainThread)(
    JNIEnv *env, jclass cls);

JNIEXPORT int JNICALL SDL_JAVA_INTERFACE(nativeRunMain)(
    JNIEnv *env, jclass cls,
    jstring library, jstring function, jobject array);

#ifndef SDL_VIDEO_DISABLED
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeDropFile)(
    JNIEnv *env, jclass jcls,
    jstring filename);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetScreenResolution)(
    JNIEnv *env, jclass jcls,
    jint surfaceWidth, jint surfaceHeight,
    jint deviceWidth, jint deviceHeight, jfloat density, jfloat rate);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetScreenHDRHeadroom)(
    JNIEnv *env, jclass jcls,
    jfloat headroom);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeResize)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeRotationChanged)(
    JNIEnv *env, jclass cls,
    jint rotation);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeInsetsChanged)(
    JNIEnv *env, jclass cls,
    jint left, jint right, jint top, jint bottom);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeAddTouch)(
    JNIEnv *env, jclass cls,
    jint touchId, jstring name);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceCreated)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceChanged)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceDestroyed)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeScreenKeyboardShown)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeScreenKeyboardHidden)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyDown)(
    JNIEnv *env, jclass jcls,
    jint keycode);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyUp)(
    JNIEnv *env, jclass jcls,
    jint keycode);

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(onNativeSoftReturnKey)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyboardFocusLost)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeTouch)(
    JNIEnv *env, jclass jcls,
    jint touch_device_id_in, jint pointer_finger_id_in,
    jint action, jfloat x, jfloat y, jfloat p);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchStart)(
    JNIEnv *env, jclass jcls,
    jfloat span_x, jfloat span_y, jfloat focus_x, jfloat focus_y);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchUpdate)(
    JNIEnv *env, jclass jcls,
    jfloat scale, jfloat span_x, jfloat span_y, jfloat focus_x, jfloat focus_y);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchEnd)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeMouse)(
    JNIEnv *env, jclass jcls,
    jint button, jint action, jfloat x, jfloat y, jboolean relative);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePen)(
    JNIEnv *env, jclass jcls,
    jint pen_id_in, jint device_type, jint button, jint action, jfloat x, jfloat y, jfloat p);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeClipboardChanged)(
    JNIEnv *env, jclass jcls);

// Java class SDLInputConnection
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeCommitText)(
    JNIEnv *env, jclass cls,
    jstring text, jint newCursorPosition);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeGenerateScancodeForUnichar)(
    JNIEnv *env, jclass cls,
    jchar chUnicode);

static JNINativeMethod SDLInputConnection_tab[] = {
    { "nativeCommitText", "(Ljava/lang/String;I)V", SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeCommitText) },
    { "nativeGenerateScancodeForUnichar", "(C)V", SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeGenerateScancodeForUnichar) }
};
#endif // !SDL_VIDEO_DISABLED

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeLowMemory)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeLocaleChanged)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeDarkModeChanged)(
    JNIEnv *env, jclass cls, jboolean enabled);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSendQuit)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeQuit)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativePause)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeResume)(
    JNIEnv *env, jclass cls);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeFocusChanged)(
    JNIEnv *env, jclass cls, jboolean hasFocus);

JNIEXPORT jstring JNICALL SDL_JAVA_INTERFACE(nativeGetHint)(
    JNIEnv *env, jclass cls,
    jstring name);

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeGetHintBoolean)(
    JNIEnv *env, jclass cls,
    jstring name, jboolean default_value);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetenv)(
    JNIEnv *env, jclass cls,
    jstring name, jstring value);

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativePermissionResult)(
    JNIEnv *env, jclass cls,
    jint requestCode, jboolean result);

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeAllowRecreateActivity)(
    JNIEnv *env, jclass jcls);

JNIEXPORT int JNICALL SDL_JAVA_INTERFACE(nativeCheckSDLThreadCounter)(
    JNIEnv *env, jclass jcls);

#ifndef SDL_DIALOG_DISABLED
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeFileDialog)(
    JNIEnv *env, jclass jcls,
    jint requestCode, jobjectArray fileList, jint filter);
#endif // !SDL_DIALOG_DISABLED

static JNINativeMethod SDLActivity_tab[] = {
    { "nativeGetVersion", "()Ljava/lang/String;", SDL_JAVA_INTERFACE(nativeGetVersion) },
    { "nativeSetupJNI", "()V", SDL_JAVA_INTERFACE(nativeSetupJNI) },
    { "nativeGetCompiledSubsystems", "()I", SDL_JAVA_INTERFACE(nativeGetCompiledSubsystems) },
    { "nativeIsHIDAPIEnabled", "()Z", SDL_JAVA_INTERFACE(nativeIsHIDAPIEnabled) },
    { "nativeInitMainThread", "()V", SDL_JAVA_INTERFACE(nativeInitMainThread) },
    { "nativeCleanupMainThread", "()V", SDL_JAVA_INTERFACE(nativeCleanupMainThread) },
    { "nativeRunMain", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/Object;)I", SDL_JAVA_INTERFACE(nativeRunMain) },
    { "nativeLowMemory", "()V", SDL_JAVA_INTERFACE(nativeLowMemory) },
    { "onNativeLocaleChanged", "()V", SDL_JAVA_INTERFACE(onNativeLocaleChanged) },
    { "onNativeDarkModeChanged", "(Z)V", SDL_JAVA_INTERFACE(onNativeDarkModeChanged) },
    { "nativeSendQuit", "()V", SDL_JAVA_INTERFACE(nativeSendQuit) },
    { "nativeQuit", "()V", SDL_JAVA_INTERFACE(nativeQuit) },
    { "nativePause", "()V", SDL_JAVA_INTERFACE(nativePause) },
    { "nativeResume", "()V", SDL_JAVA_INTERFACE(nativeResume) },
    { "nativeFocusChanged", "(Z)V", SDL_JAVA_INTERFACE(nativeFocusChanged) },
    { "nativeGetHint", "(Ljava/lang/String;)Ljava/lang/String;", SDL_JAVA_INTERFACE(nativeGetHint) },
    { "nativeGetHintBoolean", "(Ljava/lang/String;Z)Z", SDL_JAVA_INTERFACE(nativeGetHintBoolean) },
    { "nativeSetenv", "(Ljava/lang/String;Ljava/lang/String;)V", SDL_JAVA_INTERFACE(nativeSetenv) },
    { "nativePermissionResult", "(IZ)V", SDL_JAVA_INTERFACE(nativePermissionResult) },
    { "nativeAllowRecreateActivity", "()Z", SDL_JAVA_INTERFACE(nativeAllowRecreateActivity) },
    { "nativeCheckSDLThreadCounter", "()I", SDL_JAVA_INTERFACE(nativeCheckSDLThreadCounter) },
#ifndef SDL_DIALOG_DISABLED
    { "onNativeFileDialog", "(I[Ljava/lang/String;I)V", SDL_JAVA_INTERFACE(onNativeFileDialog) },
#endif // !SDL_DIALOG_DISABLED
#ifndef SDL_VIDEO_DISABLED
    // Video/input methods, registered only when the video subsystem is enabled
    { "onNativeDropFile", "(Ljava/lang/String;)V", SDL_JAVA_INTERFACE(onNativeDropFile) },
    { "nativeSetScreenResolution", "(IIIIFF)V", SDL_JAVA_INTERFACE(nativeSetScreenResolution) },
    { "nativeSetScreenHDRHeadroom", "(F)V", SDL_JAVA_INTERFACE(nativeSetScreenHDRHeadroom) },
    { "onNativeResize", "()V", SDL_JAVA_INTERFACE(onNativeResize) },
    { "onNativeRotationChanged", "(I)V", SDL_JAVA_INTERFACE(onNativeRotationChanged) },
    { "onNativeInsetsChanged", "(IIII)V", SDL_JAVA_INTERFACE(onNativeInsetsChanged) },
    { "nativeAddTouch", "(ILjava/lang/String;)V", SDL_JAVA_INTERFACE(nativeAddTouch) },
    { "onNativeSurfaceCreated", "()V", SDL_JAVA_INTERFACE(onNativeSurfaceCreated) },
    { "onNativeSurfaceChanged", "()V", SDL_JAVA_INTERFACE(onNativeSurfaceChanged) },
    { "onNativeSurfaceDestroyed", "()V", SDL_JAVA_INTERFACE(onNativeSurfaceDestroyed) },
    { "onNativeScreenKeyboardShown", "()V", SDL_JAVA_INTERFACE(onNativeScreenKeyboardShown) },
    { "onNativeScreenKeyboardHidden", "()V", SDL_JAVA_INTERFACE(onNativeScreenKeyboardHidden) },
    { "onNativeKeyDown", "(I)V", SDL_JAVA_INTERFACE(onNativeKeyDown) },
    { "onNativeKeyUp", "(I)V", SDL_JAVA_INTERFACE(onNativeKeyUp) },
    { "onNativeSoftReturnKey", "()Z", SDL_JAVA_INTERFACE(onNativeSoftReturnKey) },
    { "onNativeKeyboardFocusLost", "()V", SDL_JAVA_INTERFACE(onNativeKeyboardFocusLost) },
    { "onNativeTouch", "(IIIFFF)V", SDL_JAVA_INTERFACE(onNativeTouch) },
    { "onNativePinchStart", "(FFFF)V", SDL_JAVA_INTERFACE(onNativePinchStart) },
    { "onNativePinchUpdate", "(FFFFF)V", SDL_JAVA_INTERFACE(onNativePinchUpdate) },
    { "onNativePinchEnd", "()V", SDL_JAVA_INTERFACE(onNativePinchEnd) },
    { "onNativeMouse", "(IIFFZ)V", SDL_JAVA_INTERFACE(onNativeMouse) },
    { "onNativePen", "(IIIIFFF)V", SDL_JAVA_INTERFACE(onNativePen) },
    { "onNativeClipboardChanged", "()V", SDL_JAVA_INTERFACE(onNativeClipboardChanged) }
#endif // !SDL_VIDEO_DISABLED
};

#ifndef SDL_AUDIO_DISABLED
// Java class SDLAudioManager
JNIEXPORT void JNICALL SDL_JAVA_AUDIO_INTERFACE(nativeSetupJNI)(
    JNIEnv *env, jclass jcls);

JNIEXPORT void JNICALL
    SDL_JAVA_AUDIO_INTERFACE(nativeAddAudioDevice)(JNIEnv *env, jclass jcls, jboolean recording, jstring name,
                                             jint device_id);

JNIEXPORT void JNICALL
    SDL_JAVA_AUDIO_INTERFACE(nativeRemoveAudioDevice)(JNIEnv *env, jclass jcls, jboolean recording,
                                                jint device_id);

static JNINativeMethod SDLAudioManager_tab[] = {
    { "nativeSetupJNI", "()V", SDL_JAVA_AUDIO_INTERFACE(nativeSetupJNI) },
    { "nativeAddAudioDevice", "(ZLjava/lang/String;I)V", SDL_JAVA_AUDIO_INTERFACE(nativeAddAudioDevice) },
    { "nativeRemoveAudioDevice", "(ZI)V", SDL_JAVA_AUDIO_INTERFACE(nativeRemoveAudioDevice) }
};
#endif // !SDL_AUDIO_DISABLED

// Java class SDLControllerManager
#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeSetupJNI)(
    JNIEnv *env, jclass jcls);

JNIEXPORT jboolean JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeButton)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint keycode, jint scancode, jboolean down);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeAxis)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint axis, jfloat value);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeHat)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint hat_id, jint x, jint y);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeSensor)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint sensor_type, jlong sensor_timestamp, jfloat x, jfloat y, jfloat z);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativePowerInfo)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint state, jint percent);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeAddJoystick)(
    JNIEnv *env, jclass jcls,
    jint device_id, jstring device_name, jstring device_desc, jint vendor_id, jint product_id,
    jint button_mask, jint naxes, jint axis_mask, jint nhats,
    jboolean can_rumble, jboolean has_rgb_led, jboolean has_accelerometer, jboolean has_gyroscope,
    jboolean is_usb);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveJoystick)(
    JNIEnv *env, jclass jcls,
    jint device_id);
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

#ifndef SDL_HAPTIC_DISABLED
JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeAddHaptic)(
    JNIEnv *env, jclass jcls,
    jint device_id, jstring device_name);

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveHaptic)(
    JNIEnv *env, jclass jcls,
    jint device_id);
#endif // !SDL_HAPTIC_DISABLED

#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
static JNINativeMethod SDLControllerManager_tab[] = {
    { "nativeSetupJNI", "()V", SDL_JAVA_CONTROLLER_INTERFACE(nativeSetupJNI) },
    { "onNativeButton", "(IIIZ)Z", SDL_JAVA_CONTROLLER_INTERFACE(onNativeButton) },
    { "onNativeAxis", "(IIF)V", SDL_JAVA_CONTROLLER_INTERFACE(onNativeAxis) },
    { "onNativeHat", "(IIII)V", SDL_JAVA_CONTROLLER_INTERFACE(onNativeHat) },
    { "onNativeSensor", "(IIJFFF)V", SDL_JAVA_CONTROLLER_INTERFACE(onNativeSensor) },
    { "onNativePowerInfo", "(III)V", SDL_JAVA_CONTROLLER_INTERFACE(onNativePowerInfo) },
    { "nativeAddJoystick", "(ILjava/lang/String;Ljava/lang/String;IIIIIIZZZZZ)V", SDL_JAVA_CONTROLLER_INTERFACE(nativeAddJoystick) },
    { "nativeRemoveJoystick", "(I)V", SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveJoystick) },
#ifndef SDL_HAPTIC_DISABLED
    { "nativeAddHaptic", "(ILjava/lang/String;)V", SDL_JAVA_CONTROLLER_INTERFACE(nativeAddHaptic) },
    { "nativeRemoveHaptic", "(I)V", SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveHaptic) }
#endif // !SDL_HAPTIC_DISABLED
};
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

/*******************************************************************************
 This file links the Java side of Android with libsdl
*******************************************************************************/
#include <jni.h>

/*******************************************************************************
                               Globals
*******************************************************************************/
static pthread_key_t mThreadKey;
static pthread_once_t key_once = PTHREAD_ONCE_INIT;
static JavaVM *mJavaVM = NULL;

// Main activity
static jclass mActivityClass;

static jmethodID midGetContext;
static jmethodID midGetDeviceFormFactor;
static jmethodID midGetManifestEnvironmentVariables;
static jmethodID midIsAndroidTV;
static jmethodID midIsChromebook;
static jmethodID midIsDeXMode;
static jmethodID midIsGooglePlayOnPC;
static jmethodID midIsTablet;
static jmethodID midOpenURL;
static jmethodID midRequestPermission;
static jmethodID midShowToast;
static jmethodID midSendMessage;
static jmethodID midOpenFileDescriptor;
#ifndef SDL_DIALOG_DISABLED
static jmethodID midShowFileDialog;
#endif // !SDL_DIALOG_DISABLED
static jmethodID midGetDocumentChildrenNames;
static jmethodID midGetSAFDocument;
static jmethodID midGetPreferredLocales;
static jmethodID midSetBackButtonTrapEnabled;

#ifndef SDL_VIDEO_DISABLED
// Video/surface method signatures
static jmethodID midClipboardGetText;
static jmethodID midClipboardHasText;
static jmethodID midClipboardSetText;
static jmethodID midCreateCustomCursor;
static jmethodID midDestroyCustomCursor;
static jmethodID midGetNativeSurface;
static jmethodID midInitTouch;
static jmethodID midManualBackButton;
static jmethodID midMinimizeWindow;
static jmethodID midSetActivityTitle;
static jmethodID midSetCustomCursor;
static jmethodID midSetDesiredHDRHeadroom;
static jmethodID midSetOrientation;
static jmethodID midSetRelativeMouseEnabled;
static jmethodID midSetSystemCursor;
static jmethodID midSetWindowStyle;
static jmethodID midShouldMinimizeOnFocusLoss;
static jmethodID midShowTextInput;
static jmethodID midSupportsRelativeMouse;
#endif // !SDL_VIDEO_DISABLED

#ifndef SDL_AUDIO_DISABLED
// audio manager
static jclass mAudioManagerClass;

// method signatures
static jmethodID midRegisterAudioDeviceCallback;
static jmethodID midUnregisterAudioDeviceCallback;
static jmethodID midAudioSetThreadPriority;
#endif // !SDL_AUDIO_DISABLED

// controller manager
#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
static jclass mControllerManagerClass;

// method signatures
static jmethodID midDetectDevices;
static jmethodID midJoystickSetLED;
static jmethodID midJoystickSetSensorsEnabled;
static jmethodID midJoystickSendPowerInfo;
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

#ifndef SDL_HAPTIC_DISABLED
static jmethodID midDetectHapticDevices;
static jmethodID midHapticRun;
static jmethodID midHapticRumble;
static jmethodID midHapticStop;
#endif // !SDL_HAPTIC_DISABLED

static bool bHasEnvironmentVariables;

// Android AssetManager
static void Internal_Android_Create_AssetManager(void);
static void Internal_Android_Destroy_AssetManager(void);
static AAssetManager *asset_manager = NULL;
static jobject javaAssetManagerRef = 0;

// Android content file handling
static jclass mSAFDocumentClass = NULL;
static jfieldID fidIsDirectory = NULL;
static jfieldID fidLastModified = NULL;
static jfieldID fidSize = NULL;
static jmethodID midGetUri = NULL;

static SDL_Semaphore *Android_PauseSem = NULL;
static SDL_Semaphore *Android_ResumeSem = NULL;
static SDL_Semaphore *Android_BlockOnPauseSem = NULL;

// RPC commands. from SDLActivity thread to C Thread
typedef enum {

    // SDLActivity_tab

    // RPC_cmd_nativeGetVersion,
    // RPC_cmd_nativeInitMainThread,
    // RPC_cmd_nativeCleanupMainThread,
    // RPC_cmd_nativeRunMain,
    RPC_cmd_onNativeDropFile,
    RPC_cmd_nativeSetScreenResolution,
    RPC_cmd_nativeSetScreenHDRHeadroom,
    RPC_cmd_onNativeResize,
    RPC_cmd_onNativeSurfaceCreated,
    RPC_cmd_onNativeSurfaceChanged,
    RPC_cmd_onNativeSurfaceDestroyed,
    RPC_cmd_onNativeScreenKeyboardShown,
    RPC_cmd_onNativeScreenKeyboardHidden,
    RPC_cmd_onNativeKeyDown,
    RPC_cmd_onNativeKeyUp,
    RPC_cmd_onNativeSoftReturnKey,
    RPC_cmd_onNativeKeyboardFocusLost,
    RPC_cmd_onNativeTouch,
    RPC_cmd_onNativePinchStart,
    RPC_cmd_onNativePinchUpdate,
    RPC_cmd_onNativePinchEnd,
    RPC_cmd_onNativeMouse,
    RPC_cmd_onNativePen,
    RPC_cmd_onNativeClipboardChanged,
    RPC_cmd_nativeLowMemory,
    RPC_cmd_onNativeLocaleChanged,
    RPC_cmd_onNativeDarkModeChanged,
    RPC_cmd_nativeSendQuit,
// onDestroy / inverse of nativeSetupJNI
//    RPC_cmd_nativeQuit,
    RPC_cmd_nativePause,
    RPC_cmd_nativePause_CancelSem,
    RPC_cmd_nativeResume,
    RPC_cmd_nativeResume_CancelSem,
    RPC_cmd_WakeUp,
    RPC_cmd_nativeFocusChanged,
// there are not returned void and so, they cannot really be defered to C Thread:
//    RPC_cmd_nativeGetHint,
//    RPC_cmd_nativeGetHintBoolean,

// special case with recreate activity:
//    RPC_cmd_nativeSetenv,
//
    RPC_cmd_onNativeRotationChanged,
    RPC_cmd_onNativeInsetsChanged,
    RPC_cmd_nativeAddTouch,
    RPC_cmd_nativePermissionResult,

// only used within the SDLActivity thread:
//    RPC_cmd_nativeAllowRecreateActivity,
//    RPC_cmd_nativeCheckSDLThreadCounter,
    RPC_cmd_onNativeFileDialog,

    // SDLInputConnection_tab
    RPC_cmd_nativeCommitText,
    RPC_cmd_nativeGenerateScancodeForUnichar,

    // SDLControllerManager_tab
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_cmd_onNativeButton,
    RPC_cmd_onNativeAxis,
    RPC_cmd_onNativeHat,
    RPC_cmd_onNativeSensor,
    RPC_cmd_onNativePowerInfo,
    RPC_cmd_nativeAddJoystick,
    RPC_cmd_nativeRemoveJoystick,
    RPC_cmd_nativeAddHaptic,
    RPC_cmd_nativeRemoveHaptic,
#endif

    // SDLAudioManager_tab
    RPC_cmd_nativeAddAudioDevice,
    RPC_cmd_nativeRemoveAudioDevice

    // RPC TODO HID ? see HIDDeviceManager_tab

} RPC_cmd_t;


#ifdef DEBUG_RPC

static const char *cmd2Str(RPC_cmd_t cmd) {
    switch (cmd) {
#define CASE(x)     case RPC_cmd_ ## x: return #x;
    // SDLActivity_tab
#ifndef SDL_VIDEO_DISABLED
    CASE(onNativeDropFile);
    CASE(nativeSetScreenResolution);
    CASE(nativeSetScreenHDRHeadroom);
    CASE(onNativeResize);
    CASE(onNativeSurfaceCreated);
    CASE(onNativeSurfaceChanged);
    CASE(onNativeSurfaceDestroyed);
    CASE(onNativeScreenKeyboardShown);
    CASE(onNativeScreenKeyboardHidden);
    CASE(onNativeKeyDown);
    CASE(onNativeKeyUp);
    CASE(onNativeSoftReturnKey);
    CASE(onNativeKeyboardFocusLost);
    CASE(onNativeTouch);
    CASE(onNativePinchStart);
    CASE(onNativePinchUpdate);
    CASE(onNativePinchEnd);
    CASE(onNativeMouse);
    CASE(onNativePen);
    CASE(onNativeClipboardChanged);
#endif // !SDL_VIDEO_DISABLED
    CASE(nativeLowMemory);
    CASE(onNativeLocaleChanged);
    CASE(onNativeDarkModeChanged);
    CASE(nativeSendQuit);
    CASE(nativePause);
    CASE(nativePause_CancelSem);
    CASE(nativeResume);
    CASE(nativeResume_CancelSem);
    CASE(WakeUp);
    CASE(nativeFocusChanged);
#ifndef SDL_VIDEO_DISABLED
    CASE(onNativeRotationChanged);
    CASE(onNativeInsetsChanged);
#endif // !SDL_VIDEO_DISABLED
    CASE(nativeAddTouch);
    CASE(nativePermissionResult);
#ifndef SDL_DIALOG_DISABLED
    CASE(onNativeFileDialog);
#endif // !SDL_DIALOG_DISABLED

    // SDLInputConnection_tab
    CASE(nativeCommitText);
    CASE(nativeGenerateScancodeForUnichar);

    // SDLAudioManager_tab
#ifndef SDL_AUDIO_DISABLED
    CASE(nativeAddAudioDevice);
    CASE(nativeRemoveAudioDevice);
#endif // !SDL_AUDIO_DISABLED

#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    // SDLControllerManager_tab
    CASE(onNativeButton);
    CASE(onNativeAxis);
    CASE(onNativeHat);
    CASE(onNativeSensor);
    CASE(onNativePowerInfo);
    CASE(nativeAddJoystick);
    CASE(nativeRemoveJoystick);
    CASE(nativeAddHaptic);
    CASE(nativeRemoveHaptic);
#endif
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

#undef CASE
        default:
            return "unknown";
    }
}
#endif


#define RPC_Send                                                        \
    RPC_Send__(&header, &data, sizeof(data), false);                    \

#if 0

#define RPC_SendWithPriority                                            \
    ret_send = RPC_Send__(&header, &data, sizeof(data), true);          \

#endif

#define RPC_Add(foo)    data.foo = foo;

#define RPC_AddString(foo)                                              \
    const char *utf##foo = (*env)->GetStringUTFChars(env, foo, NULL);   \
    data.foo = SDL_strdup(utf##foo);                                    \
    (*env)->ReleaseStringUTFChars(env, foo, utf##foo);                  \

#define RPC_Prepare(foo)                \
    RPC_header_t header;                \
    RPC_data_##foo##_t data;            \
    header.cmd = RPC_cmd_##foo;         \

#define RPC_SendWithoutData(foo)                                \
    RPC_header_t header;                                        \
    header.cmd = RPC_cmd_##foo;                                 \
    RPC_Send__(&header, NULL, 0, false);                        \

// returning value
#define RPC_SendWithPriorityWithoutData(foo)                            \
    ({                                                                  \
        RPC_header_t header;                                            \
        header.cmd = RPC_cmd_##foo;                                     \
        RPC_Send__(&header, NULL, 0, true);                             \
    })                                                                  \


static void RPC_Init(void);

// Common RPC command header
typedef struct {
    RPC_cmd_t cmd;
} RPC_header_t;

static bool RPC_Send__(RPC_header_t *header, void *data, int data_len, bool priority);


/*******************************************************************************
                 Functions called by JNI
*******************************************************************************/

/* From http://developer.android.com/guide/practices/jni.html
 * All threads are Linux threads, scheduled by the kernel.
 * They're usually started from managed code (using Thread.start), but they can also be created elsewhere and then
 * attached to the JavaVM. For example, a thread started with pthread_create can be attached with the
 * JNI AttachCurrentThread or AttachCurrentThreadAsDaemon functions. Until a thread is attached, it has no JNIEnv,
 * and cannot make JNI calls.
 * Attaching a natively-created thread causes a java.lang.Thread object to be constructed and added to the "main"
 * ThreadGroup, making it visible to the debugger. Calling AttachCurrentThread on an already-attached thread
 * is a no-op.
 * Note: You can call this function any number of times for the same thread, there's no harm in it
 */

/* From http://developer.android.com/guide/practices/jni.html
 * Threads attached through JNI must call DetachCurrentThread before they exit. If coding this directly is awkward,
 * in Android 2.0 (Eclair) and higher you can use pthread_key_create to define a destructor function that will be
 * called before the thread exits, and call DetachCurrentThread from there. (Use that key with pthread_setspecific
 * to store the JNIEnv in thread-local-storage; that way it'll be passed into your destructor as the argument.)
 * Note: The destructor is not called unless the stored value is != NULL
 * Note: You can call this function any number of times for the same thread, there's no harm in it
 *       (except for some lost CPU cycles)
 */

// Set local storage value
static bool Android_JNI_SetEnv(JNIEnv *env)
{
    int status = pthread_setspecific(mThreadKey, env);
    if (status < 0) {
        LOGE("Failed pthread_setspecific() in Android_JNI_SetEnv() (err=%d)", status);
        return false;
    }
    return true;
}


// Destructor called for each thread where mThreadKey is not NULL
static void Android_JNI_ThreadDestroyed(void *value)
{
    // The thread is being destroyed, detach it from the Java VM and set the mThreadKey value to NULL as required
    JNIEnv *env = (JNIEnv *)value;
    if (env) {
        (*mJavaVM)->DetachCurrentThread(mJavaVM);
        Android_JNI_SetEnv(NULL);
    }
}

// Creation of local storage mThreadKey
static void Android_JNI_CreateKey(void)
{
    int status = pthread_key_create(&mThreadKey, Android_JNI_ThreadDestroyed);
    if (status < 0) {
        LOGE("Error initializing mThreadKey with pthread_key_create() (err=%d)", status);
    }
}

static void Android_JNI_CreateKey_once(void)
{
    int status = pthread_once(&key_once, Android_JNI_CreateKey);
    if (status < 0) {
        LOGE("Error initializing mThreadKey with pthread_once() (err=%d)", status);
    }
}

static void register_methods(JNIEnv *env, const char *classname, JNINativeMethod *methods, int nb)
{
    jclass clazz = (*env)->FindClass(env, classname);
    if (!clazz || (*env)->RegisterNatives(env, clazz, methods, nb) < 0) {
        LOGE("Failed to register methods of %s", classname);
        return;
    }
}

// Library init
JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
    JNIEnv *env = NULL;

    mJavaVM = vm;

    if ((*mJavaVM)->GetEnv(mJavaVM, (void **)&env, JNI_VERSION_1_4) != JNI_OK) {
        LOGE("Failed to get JNI Env");
        return JNI_VERSION_1_4;
    }

    register_methods(env, "org/libsdl/app/SDLActivity", SDLActivity_tab, SDL_arraysize(SDLActivity_tab));
#ifndef SDL_VIDEO_DISABLED
    register_methods(env, "org/libsdl/app/SDLInputConnection", SDLInputConnection_tab, SDL_arraysize(SDLInputConnection_tab));
#endif
#ifndef SDL_AUDIO_DISABLED
    register_methods(env, "org/libsdl/app/SDLAudioManager", SDLAudioManager_tab, SDL_arraysize(SDLAudioManager_tab));
#endif
#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
    register_methods(env, "org/libsdl/app/SDLControllerManager", SDLControllerManager_tab, SDL_arraysize(SDLControllerManager_tab));
#endif
#ifndef SDL_HIDAPI_DISABLED
    register_methods(env, "org/libsdl/app/HIDDeviceManager", HIDDeviceManager_tab, SDL_arraysize(HIDDeviceManager_tab));
#endif

    return JNI_VERSION_1_4;
}

// Get SDL version -- called before SDL_main() to verify JNI bindings
JNIEXPORT jstring JNICALL SDL_JAVA_INTERFACE(nativeGetVersion)(JNIEnv *env, jclass cls)
{
    char version[128];

    SDL_snprintf(version, sizeof(version), "%d.%d.%d", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);

    return (*env)->NewStringUTF(env, version);
}

// Activity initialization -- called before SDL_main() to initialize JNI bindings
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetupJNI)(JNIEnv *env, jclass cls)
{
    LOGI("nativeSetupJNI()");

    // Start with a clean slate
    SDL_ClearError();


    RPC_Init();


    /*
     * Create mThreadKey so we can keep track of the JNIEnv assigned to each thread
     * Refer to http://developer.android.com/guide/practices/design/jni.html for the rationale behind this
     */
    Android_JNI_CreateKey_once();

    // Save JNIEnv of SDLActivity
    Android_JNI_SetEnv(env);

    if (!mJavaVM) {
        LOGE("failed to found a JavaVM");
    }

#define ALLOC_SEM(foo)                                                                          \
    foo = SDL_CreateSemaphore(0);                                                               \
    if (! foo) {                                                                                \
        LOGE("failed to create " #foo "semaphore");    \
    }                                                                                           \

    ALLOC_SEM(Android_PauseSem);
    ALLOC_SEM(Android_ResumeSem);
    ALLOC_SEM(Android_BlockOnPauseSem);

#undef ALLOC_SEM

    mActivityClass = (jclass)((*env)->NewGlobalRef(env, cls));

    midGetContext = (*env)->GetStaticMethodID(env, mActivityClass, "getContext", "()Landroid/app/Activity;");
    midGetDeviceFormFactor = (*env)->GetStaticMethodID(env, mActivityClass, "getDeviceFormFactor", "()Ljava/lang/String;");
    midGetManifestEnvironmentVariables = (*env)->GetStaticMethodID(env, mActivityClass, "getManifestEnvironmentVariables", "()Z");
    midIsAndroidTV = (*env)->GetStaticMethodID(env, mActivityClass, "isAndroidTV", "()Z");
    midIsChromebook = (*env)->GetStaticMethodID(env, mActivityClass, "isChromebook", "()Z");
    midIsDeXMode = (*env)->GetStaticMethodID(env, mActivityClass, "isDeXMode", "()Z");
    midIsGooglePlayOnPC = (*env)->GetStaticMethodID(env, mActivityClass, "isGooglePlayOnPC", "()Z");
    midIsTablet = (*env)->GetStaticMethodID(env, mActivityClass, "isTablet", "()Z");
    midOpenURL = (*env)->GetStaticMethodID(env, mActivityClass, "openURL", "(Ljava/lang/String;)Z");
    midRequestPermission = (*env)->GetStaticMethodID(env, mActivityClass, "requestPermission", "(Ljava/lang/String;I)V");
    midShowToast = (*env)->GetStaticMethodID(env, mActivityClass, "showToast", "(Ljava/lang/String;IIII)Z");
    midSendMessage = (*env)->GetStaticMethodID(env, mActivityClass, "sendMessage", "(II)Z");
    midOpenFileDescriptor = (*env)->GetStaticMethodID(env, mActivityClass, "openFileDescriptor", "(Ljava/lang/String;Ljava/lang/String;Z)I");
    midManualBackButton = (*env)->GetStaticMethodID(env, mActivityClass, "manualBackButton", "()V");
#ifndef SDL_DIALOG_DISABLED
    midShowFileDialog = (*env)->GetStaticMethodID(env, mActivityClass, "showFileDialog", "([Ljava/lang/String;ZILjava/lang/String;I)Z");
#endif // !SDL_DIALOG_DISABLED
    midGetDocumentChildrenNames = (*env)->GetStaticMethodID(env, mActivityClass, "getSAFDocumentChildrenNames", "(Ljava/lang/String;)[Ljava/lang/String;");
    midGetSAFDocument = (*env)->GetStaticMethodID(env, mActivityClass, "getSAFDocument", "(Ljava/lang/String;)Lorg/libsdl/app/SDLActivity$SAFDocument;");
    midGetPreferredLocales = (*env)->GetStaticMethodID(env, mActivityClass, "getPreferredLocales", "()Ljava/lang/String;");
    midSetBackButtonTrapEnabled = (*env)->GetStaticMethodID(env, mActivityClass, "setBackButtonTrapEnabled", "(Z)V");

    if (!midGetContext ||
        !midGetDeviceFormFactor ||
        !midGetManifestEnvironmentVariables ||
        !midIsAndroidTV ||
        !midIsChromebook ||
        !midIsDeXMode ||
        !midIsGooglePlayOnPC ||
        !midIsTablet ||
        !midOpenURL ||
        !midRequestPermission ||
        !midShowToast ||
        !midSendMessage ||
        !midOpenFileDescriptor ||
        !midManualBackButton ||
#ifndef SDL_DIALOG_DISABLED
        !midShowFileDialog ||
#endif // !SDL_DIALOG_DISABLED
        !midGetDocumentChildrenNames ||
        !midGetSAFDocument ||
        !midGetPreferredLocales ||
        !midSetBackButtonTrapEnabled) {
        LOGE("Missing some core Java callbacks, do you have the latest version of SDLActivity.java?");
    }

#ifndef SDL_VIDEO_DISABLED
    midClipboardGetText = (*env)->GetStaticMethodID(env, mActivityClass, "clipboardGetText", "()Ljava/lang/String;");
    midClipboardHasText = (*env)->GetStaticMethodID(env, mActivityClass, "clipboardHasText", "()Z");
    midClipboardSetText = (*env)->GetStaticMethodID(env, mActivityClass, "clipboardSetText", "(Ljava/lang/String;)V");
    midCreateCustomCursor = (*env)->GetStaticMethodID(env, mActivityClass, "createCustomCursor", "([IIIII)I");
    midDestroyCustomCursor = (*env)->GetStaticMethodID(env, mActivityClass, "destroyCustomCursor", "(I)V");
    midGetNativeSurface = (*env)->GetStaticMethodID(env, mActivityClass, "getNativeSurface", "()Landroid/view/Surface;");
    midInitTouch = (*env)->GetStaticMethodID(env, mActivityClass, "initTouch", "()V");
    midMinimizeWindow = (*env)->GetStaticMethodID(env, mActivityClass, "minimizeWindow", "()V");
    midSetActivityTitle = (*env)->GetStaticMethodID(env, mActivityClass, "setActivityTitle", "(Ljava/lang/String;)Z");
    midSetCustomCursor = (*env)->GetStaticMethodID(env, mActivityClass, "setCustomCursor", "(I)Z");
    midSetDesiredHDRHeadroom = (*env)->GetStaticMethodID(env, mActivityClass, "setDesiredHDRHeadroom", "(F)V");
    midSetOrientation = (*env)->GetStaticMethodID(env, mActivityClass, "setOrientation", "(IIZLjava/lang/String;)V");
    midSetRelativeMouseEnabled = (*env)->GetStaticMethodID(env, mActivityClass, "setRelativeMouseEnabled", "(Z)Z");
    midSetSystemCursor = (*env)->GetStaticMethodID(env, mActivityClass, "setSystemCursor", "(I)Z");
    midSetWindowStyle = (*env)->GetStaticMethodID(env, mActivityClass, "setWindowStyle", "(Z)V");
    midShouldMinimizeOnFocusLoss = (*env)->GetStaticMethodID(env, mActivityClass, "shouldMinimizeOnFocusLoss", "()Z");
    midShowTextInput = (*env)->GetStaticMethodID(env, mActivityClass, "showTextInput", "(IIIII)Z");
    midSupportsRelativeMouse = (*env)->GetStaticMethodID(env, mActivityClass, "supportsRelativeMouse", "()Z");

    if (!midClipboardGetText ||
        !midClipboardHasText ||
        !midClipboardSetText ||
        !midCreateCustomCursor ||
        !midDestroyCustomCursor ||
        !midGetNativeSurface ||
        !midInitTouch ||
        !midMinimizeWindow ||
        !midSetActivityTitle ||
        !midSetCustomCursor ||
        !midSetDesiredHDRHeadroom ||
        !midSetOrientation ||
        !midSetRelativeMouseEnabled ||
        !midSetSystemCursor ||
        !midSetWindowStyle ||
        !midShouldMinimizeOnFocusLoss ||
        !midShowTextInput ||
        !midSupportsRelativeMouse) {
        LOGE("Missing some video Java callbacks, do you have the latest version of SDLActivity.java?");
    }
#endif // !SDL_VIDEO_DISABLED
}

JNIEXPORT jint JNICALL SDL_JAVA_INTERFACE(nativeGetCompiledSubsystems)(JNIEnv *env, jclass jcls)
{
    Uint32 subsystems = SDL_INIT_AUDIO | SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC | SDL_INIT_GAMEPAD |
                        SDL_INIT_SENSOR | SDL_INIT_CAMERA;
#ifdef SDL_AUDIO_DISABLED
    subsystems &= ~SDL_INIT_AUDIO;
#endif
#ifdef SDL_VIDEO_DISABLED
    subsystems &= ~SDL_INIT_VIDEO;
#endif
#ifdef SDL_JOYSTICK_DISABLED
    subsystems &= ~(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD);
#endif
#ifdef SDL_HAPTIC_DISABLED
    subsystems &= ~SDL_INIT_HAPTIC;
#endif
#ifdef SDL_SENSOR_DISABLED
    subsystems &= ~SDL_INIT_SENSOR;
#endif
#ifdef SDL_CAMERA_DISABLED
    subsystems &= ~SDL_INIT_CAMERA;
#endif
    return (jint)subsystems;
}

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeIsHIDAPIEnabled)(JNIEnv *env, jclass jcls)
{
#ifdef SDL_HIDAPI_DISABLED
    return JNI_FALSE;
#else
    return JNI_TRUE;
#endif
}

#ifndef SDL_AUDIO_DISABLED
// Audio support
// Audio initialization -- called before SDL_main() to initialize JNI bindings
JNIEXPORT void JNICALL SDL_JAVA_AUDIO_INTERFACE(nativeSetupJNI)(JNIEnv *env, jclass cls)
{
    LOGI("AUDIO nativeSetupJNI()");

    mAudioManagerClass = (jclass)((*env)->NewGlobalRef(env, cls));

    midRegisterAudioDeviceCallback = (*env)->GetStaticMethodID(env, mAudioManagerClass,
                                                         "registerAudioDeviceCallback",
                                                         "()V");
    midUnregisterAudioDeviceCallback = (*env)->GetStaticMethodID(env, mAudioManagerClass,
                                                         "unregisterAudioDeviceCallback",
                                                         "()V");
    midAudioSetThreadPriority = (*env)->GetStaticMethodID(env, mAudioManagerClass,
                                                          "audioSetThreadPriority", "(ZI)V");

    if (!midRegisterAudioDeviceCallback || !midUnregisterAudioDeviceCallback || !midAudioSetThreadPriority) {
        LOGE("Missing some Java callbacks, do you have the latest version of SDLAudioManager.java?");
    }
}

static void Android_JNI_AudioSetThreadPriority(int recording, int device_id)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mAudioManagerClass, midAudioSetThreadPriority, recording, device_id);
}

#endif // !SDL_AUDIO_DISABLED

#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
// Controller initialization -- called before SDL_main() to initialize JNI bindings
JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeSetupJNI)(JNIEnv *env, jclass cls)
{
    LOGI("CONTROLLER nativeSetupJNI()");

    mControllerManagerClass = (jclass)((*env)->NewGlobalRef(env, cls));

    midDetectDevices = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                                    "detectDevices", "()V");
    midJoystickSetLED = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                              "joystickSetLED", "(IIII)V");
    midJoystickSetSensorsEnabled = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                              "joystickSetSensorsEnabled", "(IZ)V");
    midJoystickSendPowerInfo = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                              "joystickSendPowerInfo", "(I)V");
#ifndef SDL_HAPTIC_DISABLED
    midDetectHapticDevices = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                                     "detectHapticDevices", "()V");
    midHapticRun = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                             "hapticRun", "(IFI)V");
    midHapticRumble = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                             "hapticRumble", "(IFFI)V");
    midHapticStop = (*env)->GetStaticMethodID(env, mControllerManagerClass,
                                              "hapticStop", "(I)V");
#endif // !SDL_HAPTIC_DISABLED

    if (!midDetectDevices || !midJoystickSetLED || !midJoystickSetSensorsEnabled || !midJoystickSendPowerInfo
#ifndef SDL_HAPTIC_DISABLED
        || !midDetectHapticDevices || !midHapticRun || !midHapticRumble || !midHapticStop
#endif
        ) {
        LOGE("Missing some Java callbacks, do you have the latest version of SDLControllerManager.java?");
    }
}
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

static void parse_args(JNIEnv *env, jobject array, const char *argv0,
        void **args_out, int *argc_out, char ***argv_out)
{
    const int len = (*env)->GetArrayLength(env, array);  // argv elements, not counting argv[0].
    int argc = 0;
    char **argv = NULL;

    size_t total_alloc_len = (SDL_strlen(argv0) + 1) + ((len + 2) * sizeof (char *));  // len+2 to allocate an array that also holds argv0 and a NULL terminator.
    for (int i = 0; i < len; ++i) {
        total_alloc_len++;  // null terminator.
        jstring string = (*env)->GetObjectArrayElement(env, array, i);
        if (string) {
            const char *utf = (*env)->GetStringUTFChars(env, string, 0);
            if (utf) {
                total_alloc_len += SDL_strlen(utf) + 1;
                (*env)->ReleaseStringUTFChars(env, string, utf);
            }
            (*env)->DeleteLocalRef(env, string);
        }
    }

    void *args = malloc(total_alloc_len);  // This should NOT be SDL_malloc()
    if (args) {
        size_t remain = total_alloc_len - (sizeof (char *) * (len + 2));
        argv = (char **) args;
        char *ptr = (char *) &argv[len + 2];
        size_t cpy = SDL_strlcpy(ptr, argv0, remain) + 1;
        argv[argc++] = ptr;
        SDL_assert(cpy <= remain); remain -= cpy; ptr += cpy;
        for (int i = 0; i < len; ++i) {
            jstring string = (*env)->GetObjectArrayElement(env, array, i);
            const char *utf = string ? (*env)->GetStringUTFChars(env, string, 0) : NULL;
            cpy = SDL_strlcpy(ptr, utf ? utf : "", remain) + 1;
            if (cpy < remain) {
                argv[argc++] = ptr;
                remain -= cpy;
                ptr += cpy;
            }
            if (utf) {
                (*env)->ReleaseStringUTFChars(env, string, utf);
            }
            if (string) {
                (*env)->DeleteLocalRef(env, string);
            }
        }
        argv[argc] = NULL;
    }

    *args_out = args;
    *argc_out = argc;
    *argv_out = argv;
}

static int run_count = 0;
static bool allow_recreate_activity;
static bool allow_recreate_activity_set;

JNIEXPORT int JNICALL SDL_JAVA_INTERFACE(nativeCheckSDLThreadCounter)(
    JNIEnv *env, jclass jcls)
{
    int tmp = run_count;
    run_count += 1;
    return tmp;
}


JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeAllowRecreateActivity)(
    JNIEnv *env, jclass jcls)
{
    return allow_recreate_activity;
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeInitMainThread)(
    JNIEnv *env, jclass jcls)
{
    LOGI("nativeInitSDLThread() %d time", run_count);
    run_count += 1;

    // Save JNIEnv of SDLThread
    Android_JNI_SetEnv(env);
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeCleanupMainThread)(
    JNIEnv *env, jclass jcls)
{
    /* This is a Java thread, it doesn't need to be Detached from the JVM.
     * Set to mThreadKey value to NULL not to call pthread_create destructor 'Android_JNI_ThreadDestroyed' */
    Android_JNI_SetEnv(NULL);
}

// Start up the SDL app
JNIEXPORT int JNICALL SDL_JAVA_INTERFACE(nativeRunMain)(JNIEnv *env, jclass cls, jstring library, jstring function, jobject array)
{
    int status = -1;
    SDL_main_func sdlmain = NULL;
    void *library_handle = NULL;

    extern int main(int argc, char **argv) __attribute__((weak));

    // try to get sdlmain from static linking
    sdlmain = (SDL_main_func) main;

    // load the main function from user shared library
    if (!sdlmain) {
        const char *library_file = (*env)->GetStringUTFChars(env, library, NULL);
        library_handle = dlopen(library_file, RTLD_GLOBAL);

        if (library_handle == NULL) {
            /* When deploying android app bundle format uncompressed native libs may not extract from apk to filesystem.
               In this case we should use lib name without path. https://bugzilla.libsdl.org/show_bug.cgi?id=4739 */
            const char *library_name = SDL_strrchr(library_file, '/');
            if (library_name && *library_name) {
                library_name += 1;
                library_handle = dlopen(library_name, RTLD_GLOBAL);
            }
        }

        if (library_handle) {
            const char *function_name = (*env)->GetStringUTFChars(env, function, NULL);
            sdlmain = (SDL_main_func)dlsym(library_handle, function_name);
            if (!sdlmain) {
                __android_log_print(ANDROID_LOG_ERROR, "SDL", "nativeRunMain(): Couldn't find function %s in library %s", function_name, library_file);
            }
            (*env)->ReleaseStringUTFChars(env, function, function_name);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, "SDL", "nativeRunMain(): Couldn't load library %s", library_file);
        }
        (*env)->ReleaseStringUTFChars(env, library, library_file);
    }

    if (sdlmain) {
        // Use the name "app_process" for argv[0] so PHYSFS_platformCalcBaseDir() works.
        //   https://github.com/love2d/love-android/issues/24
        // (note that PhysicsFS hasn't used argv on Android in a long time, but we'll keep this for compat at least for SDL3's lifetime.  --ryan.)
        const char *argv0 = "app_process";
        void *args = NULL;
        int argc = 0;
        char **argv = NULL;

        parse_args(env, array, argv0, &args, &argc, &argv);
        if (args) {
            // Run the application.
            status = SDL_RunApp(argc, argv, sdlmain, NULL);

            // Release the arguments.
            free(args);  // This should NOT be SDL_free()
        } else {
            __android_log_print(ANDROID_LOG_ERROR, "SDL", "nativeRunMain(): Out of memory parsing command line!");
        }
    } else {
        __android_log_print(ANDROID_LOG_ERROR, "SDL", "nativeRunMain(): no SDL_main()");
    }

    if (library_handle) {
        dlclose(library_handle);
    }

    // Do not issue an exit or the whole application will terminate instead of just the SDL thread
    // exit(status);

    // Signal semaphores so that SDLActivity thread is not blocked
    SDL_SignalSemaphore(Android_PauseSem);
    SDL_SignalSemaphore(Android_ResumeSem);

    return status;
}

#ifndef SDL_VIDEO_DISABLED
// Drop file

typedef struct {
    char *filename;
} RPC_data_onNativeDropFile_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeDropFile)(
    JNIEnv *env, jclass jcls,
    jstring filename)
{
    RPC_Prepare(onNativeDropFile);
    RPC_AddString(filename);
    RPC_Send;
}

// Set screen resolution
typedef struct {
    int surfaceWidth;
    int surfaceHeight;
    int deviceWidth;
    int deviceHeight;
    float density;
    float rate;
} RPC_data_nativeSetScreenResolution_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetScreenResolution)(
    JNIEnv *env, jclass jcls,
    jint surfaceWidth, jint surfaceHeight,
    jint deviceWidth, jint deviceHeight, jfloat density, jfloat rate)
{
    RPC_Prepare(nativeSetScreenResolution);
    RPC_Add(surfaceWidth);
    RPC_Add(surfaceHeight);
    RPC_Add(deviceWidth);
    RPC_Add(deviceHeight);
    RPC_Add(density);
    RPC_Add(rate);
    RPC_Send;
}

// Set screen HDR headroom
typedef struct {
    float headroom;
} RPC_data_nativeSetScreenHDRHeadroom_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetScreenHDRHeadroom)(
    JNIEnv *env, jclass jcls,
    jfloat headroom)
{
    RPC_Prepare(nativeSetScreenHDRHeadroom);
    RPC_Add(headroom);
    RPC_Send;
}

// Resize
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeResize)(
    JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativeResize);
}

typedef struct {
    int rotation;
} RPC_data_onNativeRotationChanged_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeRotationChanged)(
    JNIEnv *env, jclass jcls,
    jint rotation)
{
    RPC_Prepare(onNativeRotationChanged);
    RPC_Add(rotation);
    RPC_Send;
}


typedef struct {
    int left;
    int right;
    int top;
    int bottom;
} RPC_data_onNativeInsetsChanged_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeInsetsChanged)(
    JNIEnv *env, jclass jcls,
    jint left, jint right, jint top, jint bottom)
{
    RPC_Prepare(onNativeInsetsChanged);
    RPC_Add(left);
    RPC_Add(right);
    RPC_Add(top);
    RPC_Add(bottom);
    RPC_Send;
}

typedef struct {
    int touchId;
    char *name;
} RPC_data_nativeAddTouch_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeAddTouch)(
    JNIEnv *env, jclass cls,
    jint touchId, jstring name)
{
    RPC_Prepare(nativeAddTouch);
    RPC_Add(touchId);
    RPC_AddString(name);
    RPC_Send;
}
#endif // !SDL_VIDEO_DISABLED

#ifndef SDL_AUDIO_DISABLED

typedef struct {
    bool recording;
    char *name;
    int device_id;
} RPC_data_nativeAddAudioDevice_t;

JNIEXPORT void JNICALL
SDL_JAVA_AUDIO_INTERFACE(nativeAddAudioDevice)(JNIEnv *env, jclass jcls, jboolean recording,
                                         jstring name, jint device_id)
{
#if ALLOW_MULTIPLE_ANDROID_AUDIO_DEVICES
    RPC_Prepare(nativeAddAudioDevice);
    RPC_Add(recording);
    RPC_AddString(name);
    RPC_Add(device_id);
    RPC_Send;
#endif
}

typedef struct {
    bool recording;
    int device_id;
} RPC_data_nativeRemoveAudioDevice_t;

JNIEXPORT void JNICALL
SDL_JAVA_AUDIO_INTERFACE(nativeRemoveAudioDevice)(JNIEnv *env, jclass jcls, jboolean recording,
                                            jint device_id)
{
#if ALLOW_MULTIPLE_ANDROID_AUDIO_DEVICES
    RPC_Prepare(nativeRemoveAudioDevice);
    RPC_Add(recording);
    RPC_Add(device_id);
    RPC_Send;
#endif
}
#endif // !SDL_AUDIO_DISABLED

#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
// Button
typedef struct {
    int device_id;
    int keycode;
    int scancode;
    bool down;
} RPC_data_onNativeButton_t;
JNIEXPORT jboolean JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeButton)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint keycode, jint scancode, jboolean down)
{
#ifdef SDL_JOYSTICK_ANDROID
    int button = Android_keycode_to_SDL(keycode);
    if (button < 0) {
        button = Android_scancode_to_SDL(scancode);
    }
    if (button >= 0) {
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
        RPC_Prepare(onNativeButton);
        RPC_Add(device_id);
        RPC_Add(keycode);
        RPC_Add(scancode);
        RPC_Add(down);
        RPC_Send;
#else
        Android_OnJoyButton(device_id, keycode, scancode, down);
#endif
        return true;
    }
    return false;
#else
    return false;
#endif // SDL_JOYSTICK_ANDROID
}

// Axis
typedef struct {
    int device_id;
    int axis;
    float value;
} RPC_data_onNativeAxis_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeAxis)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint axis, jfloat value)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(onNativeAxis);
    RPC_Add(device_id);
    RPC_Add(axis);
    RPC_Add(value);
    RPC_Send;
#else
    Android_OnJoyAxis(device_id, axis, value);
#endif
#endif
}

// POV Hat
typedef struct {
    int device_id;
    int hat_id;
    int x;
    int y;
} RPC_data_onNativeHat_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeHat)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint hat_id, jint x, jint y)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(onNativeHat);
    RPC_Add(device_id);
    RPC_Add(hat_id);
    RPC_Add(x);
    RPC_Add(y);
    RPC_Send;
#else
    Android_OnJoyHat(device_id, hat_id, x, y);
#endif
#endif
}

typedef struct {
    int device_id;
    int sensor_type;
    Uint64 sensor_timestamp;
    float x;
    float y;
    float z;
} RPC_data_onNativeSensor_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativeSensor)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint sensor_type, jlong sensor_timestamp, jfloat x, jfloat y, jfloat z)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(onNativeSensor);
    RPC_Add(device_id);
    RPC_Add(sensor_type);
    RPC_Add(sensor_timestamp);
    RPC_Add(x);
    RPC_Add(y);
    RPC_Add(z);
    RPC_Send;
#else
    // In Java there's no Uint64 type, so pass Sint64 as if it was Uint64.
    Android_OnJoySensor(device_id, sensor_type, sensor_timestamp, x, y, z);
#endif
#endif // SDL_JOYSTICK_ANDROID
}

typedef struct {
    int device_id;
    int state;
    int percent;
} RPC_data_onNativePowerInfo_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(onNativePowerInfo)(
    JNIEnv *env, jclass jcls,
    jint device_id, jint state, jint percent)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(onNativePowerInfo);
    RPC_Add(device_id);
    RPC_Add(state);
    RPC_Add(percent);
    RPC_Send;
#else
    Android_OnJoyPowerInfo(device_id, state, percent);
#endif
#endif // SDL_JOYSTICK_ANDROID
}

typedef struct {
    int device_id;
    char *device_name;
    char *device_desc;
    int vendor_id;
    int product_id;
    int button_mask;
    int naxes;
    int axis_mask;
    int nhats;
    bool can_rumble;
    bool has_rgb_led;
    bool has_accelerometer;
    bool has_gyroscope;
    bool is_usb;
} RPC_data_nativeAddJoystick_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeAddJoystick)(
    JNIEnv *env, jclass jcls,
    jint device_id, jstring device_name, jstring device_desc,
    jint vendor_id, jint product_id,
    jint button_mask, jint naxes, jint axis_mask, jint nhats, jboolean can_rumble, jboolean has_rgb_led,
    jboolean has_accelerometer, jboolean has_gyroscope, jboolean is_usb)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(nativeAddJoystick);
    RPC_Add(device_id);
    RPC_AddString(device_name);
    RPC_AddString(device_desc);
    RPC_Add(vendor_id);
    RPC_Add(product_id);
    RPC_Add(button_mask);
    RPC_Add(naxes);
    RPC_Add(axis_mask);
    RPC_Add(nhats);
    RPC_Add(can_rumble);
    RPC_Add(has_rgb_led);
    RPC_Add(has_accelerometer);
    RPC_Add(has_gyroscope);
    RPC_Add(is_usb);
    RPC_Send;
#else
    const char *name = (*env)->GetStringUTFChars(env, device_name, NULL);
    const char *desc = (*env)->GetStringUTFChars(env, device_desc, NULL);

    Android_AddJoystick(device_id, name, desc, vendor_id, product_id, button_mask, naxes, axis_mask, nhats,
        can_rumble, has_rgb_led, has_accelerometer, has_gyroscope, is_usb);

    (*env)->ReleaseStringUTFChars(env, device_name, name);
    (*env)->ReleaseStringUTFChars(env, device_desc, desc);
#endif
#endif
}

typedef struct {
    int device_id;
} RPC_data_nativeRemoveJoystick_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveJoystick)(
    JNIEnv *env, jclass jcls,
    jint device_id)
{
#ifdef SDL_JOYSTICK_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(nativeRemoveJoystick);
    RPC_Add(device_id);
    RPC_Send;
#else
    Android_RemoveJoystick(device_id);
#endif
#endif
}

#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER


#ifndef SDL_HAPTIC_DISABLED
typedef struct {
    int device_id;
    char *device_name;
} RPC_data_nativeAddHaptic_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeAddHaptic)(
    JNIEnv *env, jclass jcls, jint device_id, jstring device_name)
{
#ifdef SDL_HAPTIC_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(nativeAddHaptic);
    RPC_Add(device_id);
    RPC_AddString(device_name);
    RPC_Send;
#else
    const char *name = (*env)->GetStringUTFChars(env, device_name, NULL);
    Android_AddHaptic(device_id, name);
    (*env)->ReleaseStringUTFChars(env, device_name, name);
#endif
#endif
}

typedef struct {
    int device_id;
} RPC_data_nativeRemoveHaptic_t;

JNIEXPORT void JNICALL SDL_JAVA_CONTROLLER_INTERFACE(nativeRemoveHaptic)(
    JNIEnv *env, jclass jcls, jint device_id)
{
#ifdef SDL_HAPTIC_ANDROID
#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
    RPC_Prepare(nativeRemoveHaptic);
    RPC_Add(device_id);
    RPC_Send;
#else
    Android_RemoveHaptic(device_id);
#endif
#endif
}
#endif // !SDL_HAPTIC_DISABLED

#ifndef SDL_VIDEO_DISABLED
// Called from surfaceCreated()
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceCreated)(JNIEnv *env, jclass jcls)
{
    LOGI("onNativeSurfaceCreated");

    RPC_SendWithoutData(onNativeSurfaceCreated);
}

// Called from surfaceChanged()
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceChanged)(JNIEnv *env, jclass jcls)
{
    LOGI("onNativeSurfaceChanged");

    RPC_SendWithoutData(onNativeSurfaceChanged);
}

// Called from surfaceDestroyed()
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeSurfaceDestroyed)(JNIEnv *env, jclass jcls)
{
    LOGI("onNativeSurfaceDestroyed");

    RPC_SendWithoutData(onNativeSurfaceDestroyed);
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeScreenKeyboardShown)(JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativeScreenKeyboardShown);
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeScreenKeyboardHidden)(JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativeScreenKeyboardHidden);
}

// Keydown
typedef struct {
    int keycode;
} RPC_data_onNativeKeyDown_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyDown)(
    JNIEnv *env, jclass jcls,
    jint keycode)
{
    RPC_Prepare(onNativeKeyDown);
    RPC_Add(keycode);
    RPC_Send;
}

// Keyup
typedef struct {
    int keycode;
} RPC_data_onNativeKeyUp_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyUp)(
    JNIEnv *env, jclass jcls,
    jint keycode)
{
    RPC_Prepare(onNativeKeyUp);
    RPC_Add(keycode);
    RPC_Send;
}

// Virtual keyboard return key might stop text input
JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(onNativeSoftReturnKey)(
    JNIEnv *env, jclass jcls)
{
    if (SDL_GetHintBoolean(SDL_HINT_RETURN_KEY_HIDES_IME, false)) {
        RPC_SendWithoutData(onNativeSoftReturnKey);
        return JNI_TRUE;
    }
    return JNI_FALSE;
}

// Keyboard Focus Lost
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeKeyboardFocusLost)(
    JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativeKeyboardFocusLost);
}

// Touch
typedef struct {
    int touch_device_id_in;
    int pointer_finger_id_in;
    int action;
    float x;
    float y;
    float p;
} RPC_data_onNativeTouch_t;

#ifdef MEASURE_LATENCY
static Uint64 g_touch_prev[1024];
static int id_send = 0;
static int id_receive = 0;
#endif

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeTouch)(
    JNIEnv *env, jclass jcls,
    jint touch_device_id_in, jint pointer_finger_id_in,
    jint action, jfloat x, jfloat y, jfloat p)
{
#ifdef MEASURE_LATENCY
    g_touch_prev[id_send & 1023] = SDL_GetTicksNS();
    id_send++;
#endif
    RPC_Prepare(onNativeTouch);
    RPC_Add(touch_device_id_in);
    RPC_Add(pointer_finger_id_in);
    RPC_Add(action);
    RPC_Add(x);
    RPC_Add(y);
    RPC_Add(p);
    RPC_Send;
}

typedef struct {
    float span_x;
    float span_y;
    float focus_x;
    float focus_y;
} RPC_data_onNativePinchStart_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchStart)(
    JNIEnv *env, jclass jcls, jfloat span_x, jfloat span_y, jfloat focus_x, jfloat focus_y)
{
    RPC_Prepare(onNativePinchStart);
    RPC_Add(span_x);
    RPC_Add(span_y);
    RPC_Add(focus_x);
    RPC_Add(focus_y);
    RPC_Send;
}

typedef struct {
    float scale;
    float span_x;
    float span_y;
    float focus_x;
    float focus_y;
} RPC_data_onNativePinchUpdate_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchUpdate)(
    JNIEnv *env, jclass jcls, jfloat scale, jfloat span_x, jfloat span_y, jfloat focus_x, jfloat focus_y)
{
    RPC_Prepare(onNativePinchUpdate);
    RPC_Add(scale);
    RPC_Add(span_x);
    RPC_Add(span_y);
    RPC_Add(focus_x);
    RPC_Add(focus_y);
    RPC_Send;
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePinchEnd)(
    JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativePinchEnd);
}

// Mouse
typedef struct {
    int button;
    int action;
    float x;
    float y;
    bool relative;
} RPC_data_onNativeMouse_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeMouse)(
    JNIEnv *env, jclass jcls,
    jint button, jint action, jfloat x, jfloat y, jboolean relative)
{
    RPC_Prepare(onNativeMouse);
    RPC_Add(button);
    RPC_Add(action);
    RPC_Add(x);
    RPC_Add(y);
    RPC_Add(relative);
    RPC_Send;
}

// Pen
typedef struct {
    int pen_id_in;
    int device_type;
    int button;
    int action;
    float x;
    float y;
    float p;
} RPC_data_onNativePen_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativePen)(
    JNIEnv *env, jclass jcls,
    jint pen_id_in, jint device_type, jint button, jint action, jfloat x, jfloat y, jfloat p)
{
    RPC_Prepare(onNativePen);
    RPC_Add(pen_id_in);
    RPC_Add(device_type);
    RPC_Add(button);
    RPC_Add(action);
    RPC_Add(x);
    RPC_Add(y);
    RPC_Add(p);
    RPC_Send;
}

// Clipboard
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeClipboardChanged)(
    JNIEnv *env, jclass jcls)
{
    RPC_SendWithoutData(onNativeClipboardChanged);
}
#endif // !SDL_VIDEO_DISABLED

// Low memory
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeLowMemory)(
    JNIEnv *env, jclass cls)
{
    RPC_SendWithoutData(nativeLowMemory);
}

/* Locale
 * requires android:configChanges="layoutDirection|locale" in AndroidManifest.xml */
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeLocaleChanged)(
    JNIEnv *env, jclass cls)
{
    RPC_SendWithoutData(onNativeLocaleChanged);
}

// Dark mode
typedef struct {
    bool enabled;
} RPC_data_onNativeDarkModeChanged_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeDarkModeChanged)(
    JNIEnv *env, jclass cls, jboolean enabled)
{
#ifndef SDL_VIDEO_DISABLED
    RPC_Prepare(onNativeDarkModeChanged);
    RPC_Add(enabled);
    RPC_Send;
#else
    (void)enabled;
#endif
}

// Send Quit event to "SDLThread" thread
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSendQuit)(
    JNIEnv *env, jclass cls)
{
    RPC_SendWithoutData(nativeSendQuit);

    // Un-block main C thread. Can be needed
    SDL_SignalSemaphore(Android_BlockOnPauseSem);
}

// Activity ends
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeQuit)(
    JNIEnv *env, jclass cls)
{
    const char *str;

#define DESTROY_SEM(foo)                                    \
    if (foo) {                                              \
        SDL_DestroySemaphore(foo);                          \
        foo = NULL;                                         \
    }                                                       \

    DESTROY_SEM(Android_PauseSem);
    DESTROY_SEM(Android_ResumeSem);
    DESTROY_SEM(Android_BlockOnPauseSem);

#undef DESTROY_SEM

    Internal_Android_Destroy_AssetManager();

    str = SDL_GetError();
    if (str && str[0]) {
        LOGE("SDLActivity thread ends (error=%s)", str);
    } else {
        LOGI("SDLActivity thread ends");
    }
}

// Pause
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativePause)(
    JNIEnv *env, jclass cls)
{
    LOGI("nativePause()");

    bool ret = RPC_SendWithPriorityWithoutData(nativePause);

    // Wait for completion
    if (ret) {
        if (!SDL_WaitSemaphoreTimeoutNS(Android_PauseSem, SDL_MS_TO_NS(500))) {
            LOGE("nativePause timeout expired");
            RPC_SendWithPriorityWithoutData(nativePause_CancelSem);
        }
    }
}

// Resume
JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeResume)(
    JNIEnv *env, jclass cls)
{
    LOGI("nativeResume()");

    // First: send the resume CMD.

    bool ret = RPC_SendWithPriorityWithoutData(nativeResume);

    // Un-block main C thread.
    SDL_SignalSemaphore(Android_BlockOnPauseSem);

    // It will consume the Resume CMD and get out of the PAUSE

    // Wait for completion
    if (ret) {
        if (!SDL_WaitSemaphoreTimeoutNS(Android_ResumeSem, SDL_MS_TO_NS(500))) {
            LOGE("nativeResume timeout expired");
            RPC_SendWithPriorityWithoutData(nativeResume_CancelSem);
        }
    }
    LOGI("nativeResume() done");
}

void Android_WaitForResume(void)
{
    SDL_WaitSemaphoreTimeoutNS(Android_BlockOnPauseSem, -1);
}

void Android_WakeUp(void)
{
    // TODO: Android doesn't need to wake up event
    // RPC_SendWithoutData(WakeUp);
}

typedef struct {
    bool hasFocus;
} RPC_data_nativeFocusChanged_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeFocusChanged)(
    JNIEnv *env, jclass cls, jboolean hasFocus)
{
#ifndef SDL_VIDEO_DISABLED
    RPC_Prepare(nativeFocusChanged);
    RPC_Add(hasFocus);
    RPC_Send;
#else
    (void)hasFocus;
#endif
}


typedef struct {
    char *text;
    int newCursorPosition;
} RPC_data_nativeCommitText_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeCommitText)(
    JNIEnv *env, jclass cls,
    jstring text, jint newCursorPosition)
{
    RPC_Prepare(nativeCommitText);
    RPC_AddString(text);
    RPC_Add(newCursorPosition);
    RPC_Send;
}


typedef struct {
    char chUnicode;
} RPC_data_nativeGenerateScancodeForUnichar_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE_INPUT_CONNECTION(nativeGenerateScancodeForUnichar)(
    JNIEnv *env, jclass cls,
    jchar chUnicode)
{
    RPC_Prepare(nativeGenerateScancodeForUnichar);
    RPC_Add(chUnicode);
    RPC_Send;
}

JNIEXPORT jstring JNICALL SDL_JAVA_INTERFACE(nativeGetHint)(
    JNIEnv *env, jclass cls,
    jstring name)
{
    const char *utfname = (*env)->GetStringUTFChars(env, name, NULL);
    const char *hint = SDL_GetHint(utfname);

    jstring result = (*env)->NewStringUTF(env, hint);
    (*env)->ReleaseStringUTFChars(env, name, utfname);

    return result;
}

JNIEXPORT jboolean JNICALL SDL_JAVA_INTERFACE(nativeGetHintBoolean)(
    JNIEnv *env, jclass cls,
    jstring name, jboolean default_value)
{
    jboolean result;

    const char *utfname = (*env)->GetStringUTFChars(env, name, NULL);
    result = SDL_GetHintBoolean(utfname, default_value);
    (*env)->ReleaseStringUTFChars(env, name, utfname);

    return result;
}

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativeSetenv)(
    JNIEnv *env, jclass cls,
    jstring name, jstring value)
{
    const char *utfname = (*env)->GetStringUTFChars(env, name, NULL);
    const char *utfvalue = (*env)->GetStringUTFChars(env, value, NULL);

    // This is only called at startup, to initialize the environment
    // Note that we call setenv() directly to avoid affecting SDL environments
    setenv(utfname, utfvalue, 1); // This should NOT be SDL_setenv()

    if (SDL_strcmp(utfname, SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY) == 0) {
        // Special handling for this hint, which needs to persist outside the normal application flow
        // Only set this the first time we run, in case it's been set by the application via SDL_SetHint()
        if (!allow_recreate_activity_set) {
            Android_SetAllowRecreateActivity(SDL_GetStringBoolean(utfvalue, false));
        }
    }

    (*env)->ReleaseStringUTFChars(env, name, utfname);
    (*env)->ReleaseStringUTFChars(env, value, utfvalue);
}

/*******************************************************************************
             Functions called by SDL into Java
*******************************************************************************/

static SDL_AtomicInt s_active;
struct LocalReferenceHolder
{
    JNIEnv *m_env;
    const char *m_func;
};

static struct LocalReferenceHolder LocalReferenceHolder_Setup(const char *func)
{
    struct LocalReferenceHolder refholder;
    refholder.m_env = NULL;
    refholder.m_func = func;
#ifdef DEBUG_JNI
    SDL_Log("Entering function %s", func);
#endif
    return refholder;
}

static bool LocalReferenceHolder_Init(struct LocalReferenceHolder *refholder, JNIEnv *env)
{
    const int capacity = 16;
    if ((*env)->PushLocalFrame(env, capacity) < 0) {
        SDL_SetError("Failed to allocate enough JVM local references");
        return false;
    }
    SDL_AtomicIncRef(&s_active);
    refholder->m_env = env;
    return true;
}

static void LocalReferenceHolder_Cleanup(struct LocalReferenceHolder *refholder)
{
#ifdef DEBUG_JNI
    SDL_Log("Leaving function %s", refholder->m_func);
#endif
    if (refholder->m_env) {
        JNIEnv *env = refholder->m_env;
        (*env)->PopLocalFrame(env, NULL);
        SDL_AtomicDecRef(&s_active);
    }
}

#ifdef SDL_VIDEO_DISABLED
bool Android_JNI_ShouldMinimizeOnFocusLoss(void)
{
    return false;
}
#endif // SDL_VIDEO_DISABLED

void SDL_SendAndroidBackButton(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midManualBackButton);
}

// Test for an exception and call SDL_SetError with its detail if one occurs
// If the parameter silent is truthy then SDL_SetError() will not be called.
static bool Android_JNI_ExceptionOccurred(bool silent)
{
    JNIEnv *env = Android_JNI_GetEnv();
    jthrowable exception;

    // Detect mismatch LocalReferenceHolder_Init/Cleanup
    SDL_assert(SDL_GetAtomicInt(&s_active) > 0);

    exception = (*env)->ExceptionOccurred(env);
    if (exception != NULL) {
        jmethodID mid;

        // Until this happens most JNI operations have undefined behaviour
        (*env)->ExceptionClear(env);

        if (!silent) {
            jclass exceptionClass = (*env)->GetObjectClass(env, exception);
            jclass classClass = (*env)->FindClass(env, "java/lang/Class");
            jstring exceptionName;
            const char *exceptionNameUTF8;
            jstring exceptionMessage;

            mid = (*env)->GetMethodID(env, classClass, "getName", "()Ljava/lang/String;");
            exceptionName = (jstring)(*env)->CallObjectMethod(env, exceptionClass, mid);
            exceptionNameUTF8 = (*env)->GetStringUTFChars(env, exceptionName, 0);

            (*env)->DeleteLocalRef(env, classClass);

            mid = (*env)->GetMethodID(env, exceptionClass, "getMessage", "()Ljava/lang/String;");
            exceptionMessage = (jstring)(*env)->CallObjectMethod(env, exception, mid);

            (*env)->DeleteLocalRef(env, exceptionClass);

            if (exceptionMessage != NULL) {
                const char *exceptionMessageUTF8 = (*env)->GetStringUTFChars(env, exceptionMessage, 0);
                SDL_SetError("%s: %s", exceptionNameUTF8, exceptionMessageUTF8);
                (*env)->ReleaseStringUTFChars(env, exceptionMessage, exceptionMessageUTF8);
                (*env)->DeleteLocalRef(env, exceptionMessage);
            } else {
                SDL_SetError("%s", exceptionNameUTF8);
            }

            (*env)->ReleaseStringUTFChars(env, exceptionName, exceptionNameUTF8);
            (*env)->DeleteLocalRef(env, exceptionName);
        }

        return true;
    }

    return false;
}


// APK file tree discovery...

// APK files are just .zip files, so try to find parse out the file tree from it. We'll still
// use Android's system APIs to actually access data, but those APIs aren't reliable for
// enumerating the tree for various reasons.

// we only care about the directories; Android's AAssetManager can enumerate all files in any
// known directory, but it won't enumerate subdirectories, so we track that by ourselves.
typedef struct APKNode
{
    char *name;
    SDL_PathInfo info;
    struct APKNode *parent;
    struct APKNode *children;
    struct APKNode *children_tail;
    struct APKNode *next_sibling;
} APKNode;

static APKNode *APKRootNode = NULL;

static void FreeAPKNode(APKNode *node)
{
    if (node) {
        FreeAPKNode(node->next_sibling);
        FreeAPKNode(node->children);
        SDL_free(node->name);
        SDL_free(node);
    }
}

static APKNode *FindAPKChildNode(APKNode *parent, const char *child)
{
    if ((child[0] == '.') && (child[1] == '\0')) {  // "." paths just return the current dir.
        return parent;
    } else if ((child[0] == '.') && (child[1] == '.') && (child[2] == '\0')) {  // ".." paths return the parent dir (or the current dir if at the root).
        return parent->parent ? parent->parent : parent;
    }

    for (APKNode *node = parent->children; node != NULL; node = node->next_sibling) {
        if (SDL_strcmp(child, node->name) == 0) {
            return node;
        }
    }
    return NULL;
}

static const APKNode *FindAPKNode(const char *constpath)
{
    //SDL_Log("FindAPKNode('%s') ...", constpath);

    if (SDL_strncmp(constpath, "assets://", 9) == 0) {
        constpath += 9;
    }

    APKNode *parent = APKRootNode;
    if (!parent) {
        return NULL;
    } else if (*constpath == '\0') {
        return parent;
    }

    const size_t pathlen = SDL_strlen(constpath);
    bool isstack = false;
    char *alloc_path = SDL_small_alloc(char, pathlen + 1, &isstack);
    if (!alloc_path) {
        return NULL;
    }
    char *path = alloc_path;
    SDL_strlcpy(path, constpath, pathlen + 1);

    while (parent) {
        while (*path == '/') {
            path++;  // just in case there are absolute paths or double-slashes, drop them.
        }

        if (*path == '\0') {  // ended with a '/'? We're done.
            break;
        }

        char *ptr = SDL_strchr(path, '/');
        if (ptr) {
            *ptr = '\0';  // terminate on the end of this subdir's name.
        }

        APKNode *node = FindAPKChildNode(parent, path);
        if (!node) {
            SDL_SetError("No such file or directory");
            parent = NULL;
        } else if ((node->info.type == SDL_PATHTYPE_FILE) && ptr) {  // file where we want a directory?
            SDL_SetError("%s is not a directory", alloc_path);
            parent = NULL;
        } else {
            parent = node;
            if (!ptr) {
                break;
            }
            *ptr = '/';
            path = ptr + 1;
        }
    }

    SDL_small_free(alloc_path, isstack);
    return parent;
}

static APKNode *AddAPKChildNode(APKNode *parent, const char *child)
{
    APKNode *node = FindAPKChildNode(parent, child);
    if (!node) {  // don't have this one yet, make a new node.
        node = (APKNode *) SDL_calloc(1, sizeof (*node));
        if (!node) {
            return NULL;  // uhoh.
        }

        node->name = SDL_strdup(child);
        if (!node->name) {
            SDL_free(node);
            return NULL;  // uhoh.
        }

        SDL_copyp(&node->info, &parent->info);  // you probably need to update this afterwards.

        node->parent = parent;
        if (parent->children_tail) {  // APKs tend to be sorted alphabetically, so insert new nodes at the end of the list to maintain this order.
            parent->children_tail->next_sibling = node;
        } else {
            parent->children = node;
        }
        parent->children_tail = node;
    }
    return node;
}

static APKNode *AddAPKDirs(char *path, APKNode *parent)
{
    // zip files specify explicit directories by just having a path that ends with a dir separator,
    // which works nicely for our needs here; if the last segment of the path doesn't end with a
    // '/', it's a file and we can drop it, or we filled in the final subdirectory and the '/' at
    // the end will put us at an empty string to be dropped.
    //
    // directories do not need to be explicitly specified if something uses some deeper path, they
    // may need to be inferred from those references, so we build out the tree by looking at all
    // files and filling in nodes they mention.

    SDL_assert(parent->info.type == SDL_PATHTYPE_DIRECTORY);
    SDL_assert(parent->info.size == 0);

    while (true) {  // while still subdirectories to handle...
        while (*path == '/') {
            path++;  // just in case there are absolute paths or double-slashes, drop them.
        }

        char *ptr = SDL_strchr(path, '/');
        if (!ptr) {
            break;  // last thing is either an empty string (we ended with a '/'), or an actual file's name, so drop it.
        }

        if ((path[0] == '.') && ((path[1] == '\0') || ((path[1] == '.') ||(path[2] == '\0')))) {
            // whoa, there's a "." or ".." subdir in a zip entry's path? Fail!
            SDL_SetError("bogus file path in APK file entry");
            return NULL;
        }

        *ptr = '\0';  // terminate on the end of this subdir's name.
        APKNode *node = AddAPKChildNode(parent, path);
        *ptr = '/';

        if (!node) {
            return NULL;  // uhoh.
        }

        parent = node;
        path = ptr + 1;  // point to start of next section.
    }

    return parent;
}


static SDL_Time ZipDosTimeToSDLTime(Uint32 dostime)
{
    // Note that DOS-style datetimes in a zip don't have timezone info, etc,
    // so these are treated as UTC for lack of a better option. Also, they have
    // 2-second precision and the year bits are going to roll over in 2108.
    // There are possibly better timestamps in extended fields (!!! FIXME: add
    // support for those), but this field is guaranteed to exist with all its
    // flaws and is probably Good Enough anyhow.
    const Uint32 dosdate = (Uint32) ((dostime >> 16) & 0xFFFF);
    const Uint32 dostime16 = dostime & 0xFFFF;

    const int m = (int) ((dosdate >> 5) & 0x0F);
    const int d = (int) ((dosdate >> 0) & 0x1F) + 1;
    const int y = (int) (((dosdate >> 9) & 0x7F) + 1980) - (m <= 2 ? 1 : 0);
    const int hour   = (int) ((dostime16 >> 11) & 0x1F);
    const int minute = (int) ((dostime16 >>  5) & 0x3F);
    const int sec    = (int) ((dostime16 <<  1) & 0x3E);

    // days since 1/1/1970: https://howardhinnant.github.io/date_algorithms.html#days_from_civil
    const int era = ((y >= 0) ? y : (y - 399)) / 400;
    const unsigned int yoe = (unsigned int) (y - era * 400);      // [0, 399]
    const unsigned int doy = (((153 * ((m > 2) ? (m - 3) : (m + 9))) + 2) / 5) + (d - 1);  // [0, 365]
    const unsigned int doe = (yoe * 365) + (yoe / 4) - (yoe / 100) + doy;         // [0, 146096]
    const int days = (era * 146097) + ((int) doe) - 719468;
    const int seconds = (hour * (60 * 60)) + (minute * 60) + (sec);
    return (SDL_Time) (((Sint64) days) * 86400) + seconds;
}



#define ZIP_CENTRAL_DIR_SIG                         0x02014b50
#define ZIP_END_OF_CENTRAL_DIR_SIG                  0x06054b50
#define ZIP64_END_OF_CENTRAL_DIR_SIG                0x06064b50
#define ZIP64_END_OF_CENTRAL_DIRECTORY_LOCATOR_SIG  0x07064b50
#define ZIP64_EXTENDED_INFO_EXTRA_FIELD_SIG         0x0001

static bool ProcessZip(SDL_IOStream *io, APKNode *root)
{
    // There is a record at the end of a .zip file we can use to find the central directory;
    // unfortunately it's before the variable-length comment field, so we might need to read
    // from the end of the file until we see a magic signature. For now, we assume APKs don't
    // have a comment, so we don't have to search backwards for the signature and it's always
    // 22 bytes from EOF.
    const Sint64 eocd = SDL_GetIOSize(io) - 22;
    if (eocd < 0) {
        SDL_Log("ANDROID: Couldn't find End Of Central Directory in APK (%s). Filesystem enumeration will fail.", SDL_GetError());
        return false;
    }

    bool zip64 = false;
    Sint64 centraldir = -1;
    Uint64 num_entries = 0;
    Uint16 val16 = 0;
    Uint32 val32 = 0;
    Uint64 val64 = 0;

    // First, check if this is actually zip64 format instead. The zip64 magic is 20 bytes back.
    if (eocd < 20) {  // presumably we always _are_ > 20, but let's be defensive here.
        goto corrupterr;
    } else if (SDL_SeekIO(io, eocd - 20, SDL_IO_SEEK_SET) < 0) {
        goto ioerr;
    } else if (!SDL_ReadU32LE(io, &val32)) {
        goto ioerr;
    } else if (val32 == ZIP64_END_OF_CENTRAL_DIRECTORY_LOCATOR_SIG) {  // this is a zip64 archive?
        if (!SDL_ReadU32LE(io, &val32)) {  // disk number with start of central directory.
            goto ioerr;
        } else if (val32 != 0) {
            goto corrupterr;
        } else if (!SDL_ReadU64LE(io, &val64)) {  // file offset of zip64 end-of-central-dir record
            goto ioerr;

        // note that this gets significantly more complex if there is data prepended to the .zip file
        //  (like a self-extracting .exe, etc), but until that happens, we're keeping this as simple
        //  as possible and assuming the file offset in val64 is correct.

        } else if (SDL_SeekIO(io, (Sint64) val64, SDL_IO_SEEK_SET) < 0) {
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // zip64 end-of-central-dir signature.
            goto ioerr;
        } else if (val32 != ZIP64_END_OF_CENTRAL_DIR_SIG) {
            goto corrupterr;
        } else if (SDL_SeekIO(io, 28, SDL_IO_SEEK_CUR) < 0) {  // we don't care about several of the fields, skip over them.
            goto ioerr;
        } else if (!SDL_ReadU64LE(io, &num_entries)) {  // total entries in the central dir.
            goto ioerr;
        } else if (!SDL_ReadU64LE(io, &val64)) {  // size of the central dir.
            goto ioerr;
        } else if (!SDL_ReadU64LE(io, &val64)) {  // offset of the central dir.
            goto ioerr;
        }

        zip64 = true;
        centraldir = (Sint64) val64;
    } else if (SDL_SeekIO(io, eocd + 4 + 6, SDL_IO_SEEK_SET) < 0) {  // skip back to where we were, plus skip some fields we don't care about.
        goto ioerr;
    } else if (!SDL_ReadU16LE(io, &val16)) {
        goto ioerr;
    } else if (!SDL_ReadU32LE(io, &val32)) {  // size of the central dir.
        goto ioerr;
    } else if (!SDL_ReadU32LE(io, &val32)) {  // offset of the central dir.
        goto ioerr;
    } else {
        num_entries = (Uint64) val16;
        centraldir = (Sint64) val32;
    }

    // okay, we know where the central dir is now, go there and start reading entries.
    SDL_assert(centraldir > 0);  // negative means we failed, zero is impossible since there should be something else there.

    for (Uint64 i = 0; i < num_entries; i++) {
        Uint16 fnamelen = 0;
        Uint16 extralen = 0;
        Uint16 commentlen = 0;
        Uint32 dosmodtime = 0;
        Uint32 uncompressed32 = 0;
        Uint64 uncompressed64 = 0;

        // we don't care about most of this information, just parse through it to get what we need.
        if (SDL_SeekIO(io, centraldir, SDL_IO_SEEK_SET) < 0) {
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // central dir item signature.
            goto ioerr;
        } else if (val32 != ZIP_CENTRAL_DIR_SIG) {
            goto corrupterr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // version made by
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // version needed
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // general bits
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // compression method
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &dosmodtime)) {  // last mod date/time
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // CRC-32
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // compressed size
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &uncompressed32)) {  // uncompressed size
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &fnamelen)) {  // filename length
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &extralen)) {  // extra length
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &commentlen)) {  // comment length
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // disk number start
            goto ioerr;
        } else if (!SDL_ReadU16LE(io, &val16)) {  // internal file attributes
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // external file attributes
            goto ioerr;
        } else if (!SDL_ReadU32LE(io, &val32)) {  // relative offset of local header
            goto ioerr;
        }

        char fnamebuf[0xFFFF+1];  // just eat 64k of stack like a boss until someone complains.
        if (SDL_ReadIO(io, fnamebuf, (size_t) fnamelen) != ((size_t) fnamelen)) {
            goto ioerr;
        }

        // technically zip files might have '\\' dir separators, but these were mostly old DOS files and not Android APKs, I think. Revisit if necessary.

        fnamebuf[fnamelen] = '\0';  // make sure the string is null-terminated.

        //SDL_Log("ANDROID: Saw ZIP entry '%s'", fnamebuf);

        uncompressed64 = (Uint64) uncompressed32;
        if (zip64 && (uncompressed32 == 0xFFFFFFFF)) {  // file is larger than 4gig, find the zip64 extended info field in the extra section.
            bool found = false;
            Uint16 remaining = extralen;
            while (remaining > 4) {  // Two 16-bit values at a minimum, tag and len.
                Uint16 tag, len;
                if (!SDL_ReadU16LE(io, &tag) || !SDL_ReadU16LE(io, &len)) {
                    goto ioerr;
                } else if (remaining < (len + 4)) {
                    goto corrupterr;
                } else if (tag != ZIP64_EXTENDED_INFO_EXTRA_FIELD_SIG) {  // not the field we need, skip over it.
                    if (SDL_SeekIO(io, (Sint64) len, SDL_IO_SEEK_CUR) < 0) {
                        goto ioerr;
                    }
                } else if (len < 8) {
                    goto corrupterr;
                } else if ((uncompressed32 == 0xFFFFFFFF) && !SDL_ReadU64LE(io, &uncompressed64)) {
                    goto ioerr;

                // there are other values in here, but we don't care about them and we're done, so don't try to skip over them.

                } else {
                    found = true;
                    break;  // got what we need, drop out.
                }
                remaining -= len + 4;
            }

            if (!found) {
                goto corrupterr;
            }
        }

        char *ptr = fnamebuf;
        while (*ptr == '/') {  // drop absolute paths.
            ptr++;
        }

        if (SDL_strncmp(ptr, "assets/", 7) == 0) {  //  we only care about things under 'assets' for now. Drop everything else.
            ptr += 6;  // keep the '/' so strrchr never returns NULL.
            APKNode *node = AddAPKDirs(ptr, root);  // this builds out any missing subdirs, returns parent dir's node.
            if (!node) {
                goto ioerr;  // (probably out of memory.)
            }

            const SDL_Time modtime = ZipDosTimeToSDLTime(dosmodtime);
            ptr = SDL_strrchr(ptr, '/');
            SDL_assert(ptr != NULL);
            if (*(++ptr) == '\0') {  // explicit directory entry paths end with '/' ...`node` is the new node.
                node->info.type = SDL_PATHTYPE_DIRECTORY;
                node->info.size = 0;
            } else {
                node = AddAPKChildNode(node, ptr);
                if (!node) {
                    goto ioerr;  // (probably out of memory.)
                }
                node->info.type = SDL_PATHTYPE_FILE;
                node->info.size = uncompressed64;
            }
            node->info.create_time = node->info.modify_time = node->info.access_time = modtime;
        }

        centraldir += (Sint64) (46 + fnamelen + extralen + commentlen);  // will seek to next file entry.
    }

    return true;

corrupterr:
    SDL_Log("ANDROID: Unexpected or corrupt data in APK. Filesystem enumeration will fail.");
    return false;

ioerr:
    SDL_Log("ANDROID: i/o error in APK (%s). Filesystem enumeration will fail.", SDL_GetError());
    return false;
}

static bool CreateAPKNodes(const char *path)
{
    //SDL_Log("ANDROID: Parsing APK file '%s' ...", path);

    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (!io) {
        SDL_Log("ANDROID: Can't open APK '%s' for reading (%s). Filesystem enumeration will fail.", path, SDL_GetError());
    } else {
        ProcessZip(io, APKRootNode);
        SDL_CloseIO(io);
    }
    return true;
}

static bool PrepareAPK(void)
{
    // the assetmanager isn't useful for enumerating directories, so parse the APK directly for that info upfront.
    bool retval = (APKRootNode != NULL);
    if (!retval) {
        // allocate this upfront, so if there's a failure, we'll not try again and just have an empty file tree.
        APKRootNode = (APKNode *) SDL_calloc(1, sizeof (*APKRootNode));
        if (!APKRootNode) {
            return false;  // oh well.
        }
        APKRootNode->info.type = SDL_PATHTYPE_DIRECTORY;

        struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
        JNIEnv *env = Android_JNI_GetEnv();
        if (LocalReferenceHolder_Init(&refs, env)) {
            jobject context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);
            jmethodID mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context), "getPackageResourcePath", "()Ljava/lang/String;");
            jstring jstr = (jstring)(*env)->CallObjectMethod(env, context, mid);
            jthrowable jexception = (*env)->ExceptionOccurred(env);
            if (jexception != NULL) {
                (*env)->ExceptionClear(env);  // oh well
            } else {
                const char *apkpath = (*env)->GetStringUTFChars(env, jstr, NULL);
                SDL_PathInfo apkinfo;
                SDL_assert(apkpath[0] == '/');  // So SDL_GetPathInfo goes through the `stat` path and doesn't try to dig into the APK.
                if (SDL_GetPathInfo(apkpath, &apkinfo)) {   // we just want the file times here, so oh well if it fails.
                    APKRootNode->info.create_time = apkinfo.create_time;
                    APKRootNode->info.modify_time = apkinfo.modify_time;
                    APKRootNode->info.access_time = apkinfo.access_time;
                }
                CreateAPKNodes(apkpath);
                (*env)->ReleaseStringUTFChars(env, jstr, apkpath);
                retval = true;
            }
        }
        LocalReferenceHolder_Cleanup(&refs);
    }
    return retval;  // even on failure, leave an empty root node so we have zero files and don't try to load the .zip again.
}

static void Internal_Android_Create_AssetManager(void)
{
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    JNIEnv *env = Android_JNI_GetEnv();
    jmethodID mid;
    jobject context;
    jobject javaAssetManager;

    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return;
    }

    // context = SDLActivity.getContext();
    context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);

    // javaAssetManager = context.getAssets();
    mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context),
                              "getAssets", "()Landroid/content/res/AssetManager;");
    javaAssetManager = (*env)->CallObjectMethod(env, context, mid);

    /**
     * Given a Dalvik AssetManager object, obtain the corresponding native AAssetManager
     * object.  Note that the caller is responsible for obtaining and holding a VM reference
     * to the jobject to prevent its being garbage collected while the native object is
     * in use.
     */
    javaAssetManagerRef = (*env)->NewGlobalRef(env, javaAssetManager);
    asset_manager = AAssetManager_fromJava(env, javaAssetManagerRef);

    if (!asset_manager) {
        (*env)->DeleteGlobalRef(env, javaAssetManagerRef);
        Android_JNI_ExceptionOccurred(true);
    }

    LocalReferenceHolder_Cleanup(&refs);
}

static void Internal_Android_Destroy_AssetManager(void)
{
    JNIEnv *env = Android_JNI_GetEnv();

    if (asset_manager) {
        (*env)->DeleteGlobalRef(env, javaAssetManagerRef);
        asset_manager = NULL;
    }

    if (APKRootNode) {
        FreeAPKNode(APKRootNode);
        APKRootNode = NULL;
    }
}

static const char *GetAssetPath(const char *path)
{
    if (!path) {
        return NULL;
    }

    if (path[0] == '.' && ((path[1] == '/') || (path[1] == '\0'))) {
        path++;
    } else if (SDL_strncmp(path, "assets://", 9) == 0) {
        path += 9;
    }

    while (*path == '/') {
        ++path;
    }

    return path;
}

// See SDLActivity.java for constants.
#define COMMAND_SET_KEEP_SCREEN_ON 5

bool SDL_SendAndroidMessage(Uint32 command, int param)
{
    CHECK_PARAM(command < 0x8000) {
        return SDL_InvalidParamError("command");
    }
    return Android_JNI_SendMessage(command, param);
}


/*
//////////////////////////////////////////////////////////////////////////////
//
// Functions exposed to SDL applications in SDL_system.h
//////////////////////////////////////////////////////////////////////////////
*/

void *SDL_GetAndroidJNIEnv(void)
{
    return Android_JNI_GetEnv();
}

void *SDL_GetAndroidActivity(void)
{
    // See SDL_system.h for caveats on using this function.

    JNIEnv *env = Android_JNI_GetEnv();
    if (!env) {
        return NULL;
    }

    // return SDLActivity.getContext();
    return (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);
}

bool SDL_IsChromebook(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midIsChromebook);
}

bool SDL_IsDeXMode(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midIsDeXMode);
}

bool SDL_IsGooglePlayOnPC(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midIsGooglePlayOnPC);
}

static char *GetAndroidAppContextPath(const char *method)
{
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    jmethodID mid;
    jobject context;
    jobject fileObject;
    jstring pathString;
    const char *path;

    JNIEnv *env = Android_JNI_GetEnv();
    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    // context = SDLActivity.getContext();
    context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);
    if (!context) {
        SDL_SetError("Couldn't get Android context!");
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    // fileObj = context.getFilesDir() or whatever;
    mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context), method, "()Ljava/io/File;");
    fileObject = (*env)->CallObjectMethod(env, context, mid);
    if (!fileObject) {
        SDL_SetError("Couldn't get internal directory");
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    // path = fileObject.getCanonicalPath();
    mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, fileObject), "getCanonicalPath", "()Ljava/lang/String;");
    pathString = (jstring)(*env)->CallObjectMethod(env, fileObject, mid);
    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    path = (*env)->GetStringUTFChars(env, pathString, NULL);
    char *retval = SDL_strdup(path);
    (*env)->ReleaseStringUTFChars(env, pathString, path);

    LocalReferenceHolder_Cleanup(&refs);

    return retval;
}

const char *SDL_GetAndroidInternalStoragePath(void)
{
    static char *s_AndroidInternalFilesPath = NULL;
    if (!s_AndroidInternalFilesPath) {
        s_AndroidInternalFilesPath = GetAndroidAppContextPath("getFilesDir");
    }
    return s_AndroidInternalFilesPath;
}

const char *SDL_GetAndroidInternalCachePath(void)
{
    static char *s_AndroidInternalCachePath = NULL;
    if (!s_AndroidInternalCachePath) {
        s_AndroidInternalCachePath = GetAndroidAppContextPath("getCacheDir");
    }
    return s_AndroidInternalCachePath;
}

Uint32 SDL_GetAndroidExternalStorageState(void)
{
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    jmethodID mid;
    jclass cls;
    jstring stateString;
    const char *state_string;
    Uint32 stateFlags;

    JNIEnv *env = Android_JNI_GetEnv();
    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return 0;
    }

    cls = (*env)->FindClass(env, "android/os/Environment");
    mid = (*env)->GetStaticMethodID(env, cls,
                                    "getExternalStorageState", "()Ljava/lang/String;");
    stateString = (jstring)(*env)->CallStaticObjectMethod(env, cls, mid);

    state_string = (*env)->GetStringUTFChars(env, stateString, NULL);

    // Print an info message so people debugging know the storage state
    SDL_Log("external storage state: %s", state_string);

    if (SDL_strcmp(state_string, "mounted") == 0) {
        stateFlags = SDL_ANDROID_EXTERNAL_STORAGE_READ |
                     SDL_ANDROID_EXTERNAL_STORAGE_WRITE;
    } else if (SDL_strcmp(state_string, "mounted_ro") == 0) {
        stateFlags = SDL_ANDROID_EXTERNAL_STORAGE_READ;
    } else {
        stateFlags = 0;
    }
    (*env)->ReleaseStringUTFChars(env, stateString, state_string);

    LocalReferenceHolder_Cleanup(&refs);

    return stateFlags;
}

const char *SDL_GetAndroidExternalStoragePath(void)
{
    static char *s_AndroidExternalFilesPath = NULL;

    if (!s_AndroidExternalFilesPath) {
        struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
        jmethodID mid;
        jobject context;
        jobject fileObject;
        jstring pathString;
        const char *path;

        JNIEnv *env = Android_JNI_GetEnv();
        if (!LocalReferenceHolder_Init(&refs, env)) {
            LocalReferenceHolder_Cleanup(&refs);
            return NULL;
        }

        // context = SDLActivity.getContext();
        context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);

        // fileObj = context.getExternalFilesDir();
        mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context),
                                  "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;");
        fileObject = (*env)->CallObjectMethod(env, context, mid, NULL);
        if (!fileObject) {
            SDL_SetError("Couldn't get external directory");
            LocalReferenceHolder_Cleanup(&refs);
            return NULL;
        }

        // path = fileObject.getAbsolutePath();
        mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, fileObject),
                                  "getAbsolutePath", "()Ljava/lang/String;");
        pathString = (jstring)(*env)->CallObjectMethod(env, fileObject, mid);

        path = (*env)->GetStringUTFChars(env, pathString, NULL);
        s_AndroidExternalFilesPath = SDL_strdup(path);
        (*env)->ReleaseStringUTFChars(env, pathString, path);

        LocalReferenceHolder_Cleanup(&refs);
    }
    return s_AndroidExternalFilesPath;
}

const char *SDL_GetAndroidCachePath(void)
{
    // !!! FIXME: lots of duplication with SDL_GetAndroidExternalStoragePath and SDL_GetAndroidInternalStoragePath; consolidate these functions!
    static char *s_AndroidCachePath = NULL;

    if (!s_AndroidCachePath) {
        struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
        jmethodID mid;
        jobject context;
        jobject fileObject;
        jstring pathString;
        const char *path;

        JNIEnv *env = Android_JNI_GetEnv();
        if (!LocalReferenceHolder_Init(&refs, env)) {
            LocalReferenceHolder_Cleanup(&refs);
            return NULL;
        }

        // context = SDLActivity.getContext();
        context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);

        // fileObj = context.getExternalFilesDir();
        mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context),
                                  "getCacheDir", "()Ljava/io/File;");
        fileObject = (*env)->CallObjectMethod(env, context, mid);
        if (!fileObject) {
            SDL_SetError("Couldn't get cache directory");
            LocalReferenceHolder_Cleanup(&refs);
            return NULL;
        }

        // path = fileObject.getAbsolutePath();
        mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, fileObject),
                                  "getAbsolutePath", "()Ljava/lang/String;");
        pathString = (jstring)(*env)->CallObjectMethod(env, fileObject, mid);

        path = (*env)->GetStringUTFChars(env, pathString, NULL);
        s_AndroidCachePath = SDL_strdup(path);
        (*env)->ReleaseStringUTFChars(env, pathString, path);

        LocalReferenceHolder_Cleanup(&refs);
    }
    return s_AndroidCachePath;
}

bool SDL_ShowAndroidToast(const char *message, int duration, int gravity, int xOffset, int yOffset)
{
    return Android_JNI_ShowToast(message, duration, gravity, xOffset, yOffset);
}


typedef struct NativePermissionRequestInfo
{
    int request_code;
    char *permission;
    SDL_RequestAndroidPermissionCallback callback;
    void *userdata;
    struct NativePermissionRequestInfo *next;
} NativePermissionRequestInfo;

static NativePermissionRequestInfo pending_permissions;

typedef struct {
    int requestCode;
    bool result;
} RPC_data_nativePermissionResult_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(nativePermissionResult)(
    JNIEnv *env, jclass cls,
    jint requestCode, jboolean result)
{
    RPC_Prepare(nativePermissionResult);
    RPC_Add(requestCode);
    RPC_Add(result);
    RPC_Send;
}

bool SDL_RequestAndroidPermission(const char *permission, SDL_RequestAndroidPermissionCallback cb, void *userdata)
{
    if (!permission) {
        return SDL_InvalidParamError("permission");
    }

    NativePermissionRequestInfo *info = (NativePermissionRequestInfo *) SDL_calloc(1, sizeof (NativePermissionRequestInfo));
    if (!info) {
        return false;
    }

    info->permission = SDL_strdup(permission);
    if (!info->permission) {
        SDL_free(info);
        return false;
    }

    static SDL_AtomicInt next_request_code;
    info->request_code = SDL_AddAtomicInt(&next_request_code, 1);

    info->callback = cb;
    info->userdata = userdata;

    info->next = pending_permissions.next;
    pending_permissions.next = info;

    JNIEnv *env = Android_JNI_GetEnv();
    jstring jpermission = (*env)->NewStringUTF(env, permission);
    (*env)->CallStaticVoidMethod(env, mActivityClass, midRequestPermission, jpermission, info->request_code);
    (*env)->DeleteLocalRef(env, jpermission);

    return true;
}

#ifndef SDL_DIALOG_DISABLED
static struct AndroidFileDialog
{
    int request_code;
    SDL_DialogFileCallback callback;
    void *userdata;
} mAndroidFileDialogData;

typedef struct {
    int requestCode;
    int filter;
    char **charFileList;
    size_t count;
} RPC_data_onNativeFileDialog_t;

JNIEXPORT void JNICALL SDL_JAVA_INTERFACE(onNativeFileDialog)(
    JNIEnv *env, jclass jcls,
    jint requestCode, jobjectArray fileList, jint filter)
{
    size_t count = 0;
    char **charFileList = NULL;

    if (fileList) {
        count = (*env)->GetArrayLength(env, fileList);
        charFileList = SDL_calloc(count + 1, sizeof(char *));

        if (charFileList) {
            // Convert to UTF-8
            // TODO: Fix modified UTF-8 to classic UTF-8
            for (int i = 0; i < count; i++) {
                jstring string = (*env)->GetObjectArrayElement(env, fileList, i);
                if (!string) {
                    continue;
                }

                const char *utf8string = (*env)->GetStringUTFChars(env, string, NULL);
                if (!utf8string) {
                    (*env)->DeleteLocalRef(env, string);
                    continue;
                }

                char *newFile = SDL_strdup(utf8string);
                charFileList[i] = newFile;
                (*env)->ReleaseStringUTFChars(env, string, utf8string);
                (*env)->DeleteLocalRef(env, string);
            }
        }
    } else {
        SDL_SetError("Unspecified error in JNI");
    }

    RPC_Prepare(onNativeFileDialog);
    RPC_Add(requestCode);
    RPC_Add(filter);
    RPC_Add(count);
    RPC_Add(charFileList);
    RPC_Send;
}
#endif // !SDL_DIALOG_DISABLED

/*******************************************************************************
                 Interface functions (declared in SDL_android.h)
 Ordered to match SDL_android.h.
*******************************************************************************/

#ifndef SDL_AUDIO_DISABLED
// Audio support
void Android_StartAudioHotplug(SDL_AudioDevice **default_playback, SDL_AudioDevice **default_recording)
{
    JNIEnv *env = Android_JNI_GetEnv();
    // this will fire the callback for each existing device right away (which will eventually SDL_AddAudioDevice), and again later when things change.
    (*env)->CallStaticVoidMethod(env, mAudioManagerClass, midRegisterAudioDeviceCallback);
    *default_playback = *default_recording = NULL;  // !!! FIXME: how do you decide the default device id?
}

void Android_StopAudioHotplug(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mAudioManagerClass, midUnregisterAudioDeviceCallback);
}

void Android_AudioThreadInit(SDL_AudioDevice *device)
{
    Android_JNI_AudioSetThreadPriority((int) device->recording, (int)device->instance_id);
}
#endif // !SDL_AUDIO_DISABLED

void Android_SetAllowRecreateActivity(bool enabled)
{
    allow_recreate_activity = enabled;
    allow_recreate_activity_set = true;
}

#ifndef SDL_VIDEO_DISABLED
// Interface from the SDL library into the Android Java activity
void Android_JNI_SetActivityTitle(const char *title)
{
    JNIEnv *env = Android_JNI_GetEnv();

    jstring jtitle = (*env)->NewStringUTF(env, title);
    (*env)->CallStaticBooleanMethod(env, mActivityClass, midSetActivityTitle, jtitle);
    (*env)->DeleteLocalRef(env, jtitle);
}

void Android_JNI_SetWindowStyle(bool fullscreen)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midSetWindowStyle, fullscreen ? 1 : 0);
}

void Android_JNI_SetOrientation(int w, int h, int resizable, const char *hint)
{
    JNIEnv *env = Android_JNI_GetEnv();

    jstring jhint = (*env)->NewStringUTF(env, (hint ? hint : ""));
    (*env)->CallStaticVoidMethod(env, mActivityClass, midSetOrientation, w, h, (resizable ? 1 : 0), jhint);
    (*env)->DeleteLocalRef(env, jhint);
}

void Android_JNI_SetDesiredHDRHeadroom(float headroom)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midSetDesiredHDRHeadroom, headroom);
}

void Android_JNI_MinimizeWindow(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midMinimizeWindow);
}

bool Android_JNI_ShouldMinimizeOnFocusLoss(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midShouldMinimizeOnFocusLoss);
}

void Android_JNI_ShowScreenKeyboard(int input_type, SDL_Rect *inputRect)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticBooleanMethod(env, mActivityClass, midShowTextInput,
                                    input_type,
                                    inputRect->x,
                                    inputRect->y,
                                    inputRect->w,
                                    inputRect->h);
}

void Android_JNI_HideScreenKeyboard(void)
{
    // has to match Activity constant
    const int COMMAND_TEXTEDIT_HIDE = 3;
    Android_JNI_SendMessage(COMMAND_TEXTEDIT_HIDE, 0);
}

bool Android_JNI_SuspendScreenSaver(bool suspend)
{
    return Android_JNI_SendMessage(COMMAND_SET_KEEP_SCREEN_ON, (suspend == false) ? 0 : 1);
}

ANativeWindow *Android_JNI_GetNativeWindow(void)
{
    ANativeWindow *anw = NULL;
    jobject s;
    JNIEnv *env = Android_JNI_GetEnv();

    s = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetNativeSurface);
    if (s) {
        anw = ANativeWindow_fromSurface(env, s);
        (*env)->DeleteLocalRef(env, s);
    }

    return anw;
}

// Clipboard support
bool Android_JNI_SetClipboardText(const char *text)
{
    JNIEnv *env = Android_JNI_GetEnv();
    jstring string = (*env)->NewStringUTF(env, text);
    (*env)->CallStaticVoidMethod(env, mActivityClass, midClipboardSetText, string);
    (*env)->DeleteLocalRef(env, string);
    return true;
}

char *Android_JNI_GetClipboardText(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    char *text = NULL;
    jstring string;

    string = (*env)->CallStaticObjectMethod(env, mActivityClass, midClipboardGetText);
    if (string) {
        const char *utf = (*env)->GetStringUTFChars(env, string, 0);
        if (utf) {
            text = SDL_strdup(utf);
            (*env)->ReleaseStringUTFChars(env, string, utf);
        }
        (*env)->DeleteLocalRef(env, string);
    }

    return (!text) ? SDL_strdup("") : text;
}

bool Android_JNI_HasClipboardText(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midClipboardHasText);
}

// Touch support
void Android_JNI_InitTouch(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midInitTouch);
}

// Cursor support
int Android_JNI_CreateCustomCursor(SDL_Surface *surface, int hot_x, int hot_y)
{
    JNIEnv *env = Android_JNI_GetEnv();
    int custom_cursor = 0;
    jintArray pixels;
    pixels = (*env)->NewIntArray(env, surface->w * surface->h);
    if (pixels) {
        (*env)->SetIntArrayRegion(env, pixels, 0, surface->w * surface->h, (int *)surface->pixels);
        custom_cursor = (*env)->CallStaticIntMethod(env, mActivityClass, midCreateCustomCursor, pixels, surface->w, surface->h, hot_x, hot_y);
        (*env)->DeleteLocalRef(env, pixels);
    } else {
        SDL_OutOfMemory();
    }
    return custom_cursor;
}

void Android_JNI_DestroyCustomCursor(int cursorID)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midDestroyCustomCursor, cursorID);
}

bool Android_JNI_SetCustomCursor(int cursorID)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midSetCustomCursor, cursorID);
}

bool Android_JNI_SetSystemCursor(int cursorID)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midSetSystemCursor, cursorID);
}

// Relative mouse support
bool Android_JNI_SupportsRelativeMouse(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midSupportsRelativeMouse);
}

bool Android_JNI_SetRelativeMouseEnabled(bool enabled)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midSetRelativeMouseEnabled, (enabled == 1));
}

// MessageBox
bool Android_JNI_ShowMessageBox(const SDL_MessageBoxData *messageboxdata, int *buttonID)
{
    JNIEnv *env;
    jclass clazz;
    jmethodID mid;
    jobject context;
    jstring title;
    jstring message;
    jintArray button_flags;
    jintArray button_ids;
    jobjectArray button_texts;
    jintArray colors;
    jobject text;
    jint temp;
    int i;

    env = Android_JNI_GetEnv();

    // convert parameters

    clazz = (*env)->FindClass(env, "java/lang/String");

    title = (*env)->NewStringUTF(env, messageboxdata->title);
    message = (*env)->NewStringUTF(env, messageboxdata->message);

    button_flags = (*env)->NewIntArray(env, messageboxdata->numbuttons);
    button_ids = (*env)->NewIntArray(env, messageboxdata->numbuttons);
    button_texts = (*env)->NewObjectArray(env, messageboxdata->numbuttons,
                                          clazz, NULL);
    for (i = 0; i < messageboxdata->numbuttons; ++i) {
        const SDL_MessageBoxButtonData *sdlButton;

        if (messageboxdata->flags & SDL_MESSAGEBOX_BUTTONS_RIGHT_TO_LEFT) {
            sdlButton = &messageboxdata->buttons[messageboxdata->numbuttons - 1 - i];
        } else {
            sdlButton = &messageboxdata->buttons[i];
        }

        temp = sdlButton->flags;
        (*env)->SetIntArrayRegion(env, button_flags, i, 1, &temp);
        temp = sdlButton->buttonID;
        (*env)->SetIntArrayRegion(env, button_ids, i, 1, &temp);
        text = (*env)->NewStringUTF(env, sdlButton->text);
        (*env)->SetObjectArrayElement(env, button_texts, i, text);
        (*env)->DeleteLocalRef(env, text);
    }

    if (messageboxdata->colorScheme) {
        colors = (*env)->NewIntArray(env, SDL_MESSAGEBOX_COLOR_COUNT);
        for (i = 0; i < SDL_MESSAGEBOX_COLOR_COUNT; ++i) {
            temp = (0xFFU << 24) |
                   (messageboxdata->colorScheme->colors[i].r << 16) |
                   (messageboxdata->colorScheme->colors[i].g << 8) |
                   (messageboxdata->colorScheme->colors[i].b << 0);
            (*env)->SetIntArrayRegion(env, colors, i, 1, &temp);
        }
    } else {
        colors = NULL;
    }

    (*env)->DeleteLocalRef(env, clazz);

    // context = SDLActivity.getContext();
    context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);

    clazz = (*env)->GetObjectClass(env, context);

    mid = (*env)->GetMethodID(env, clazz,
                              "messageboxShowMessageBox", "(ILjava/lang/String;Ljava/lang/String;[I[I[Ljava/lang/String;[I)I");
    *buttonID = (*env)->CallIntMethod(env, context, mid,
                                      (jint)messageboxdata->flags,
                                      title,
                                      message,
                                      button_flags,
                                      button_ids,
                                      button_texts,
                                      colors);

    (*env)->DeleteLocalRef(env, context);
    (*env)->DeleteLocalRef(env, clazz);

    // delete parameters

    (*env)->DeleteLocalRef(env, title);
    (*env)->DeleteLocalRef(env, message);
    (*env)->DeleteLocalRef(env, button_flags);
    (*env)->DeleteLocalRef(env, button_ids);
    (*env)->DeleteLocalRef(env, button_texts);
    (*env)->DeleteLocalRef(env, colors);

    return true;
}
#endif // !SDL_VIDEO_DISABLED

bool Android_JNI_FileOpen(void **puserdata, const char *fileName, const char *mode)
{
    SDL_assert(puserdata != NULL);

    AAsset *asset = NULL;
    *puserdata = NULL;

    if (!asset_manager) {
        Internal_Android_Create_AssetManager();
        if (!asset_manager) {
            return SDL_SetError("Couldn't create asset manager");
        }
    }

    fileName = GetAssetPath(fileName);

    asset = AAssetManager_open(asset_manager, fileName, AASSET_MODE_RANDOM);
    if (!asset) {
        return SDL_SetError("Couldn't open asset '%s'", fileName);
    }

    *puserdata = (void *)asset;
    return true;
}

Sint64 Android_JNI_FileSize(void *userdata)
{
    return (Sint64) AAsset_getLength64((AAsset *)userdata);
}

Sint64 Android_JNI_FileSeek(void *userdata, Sint64 offset, SDL_IOWhence whence)
{
    return (Sint64) AAsset_seek64((AAsset *)userdata, offset, (int)whence);
}

size_t Android_JNI_FileRead(void *userdata, void *buffer, size_t size, SDL_IOStatus *status)
{
    const int bytes = AAsset_read((AAsset *)userdata, buffer, size);
    if (bytes < 0) {
        SDL_SetError("AAsset_read() failed");
        *status = SDL_IO_STATUS_ERROR;
        return 0;
    } else if (bytes < size) {
        *status = SDL_IO_STATUS_EOF;
    }
    return (size_t)bytes;
}

size_t Android_JNI_FileWrite(void *userdata, const void *buffer, size_t size, SDL_IOStatus *status)
{
    SDL_SetError("Cannot write to Android package filesystem");
    *status = SDL_IO_STATUS_ERROR;
    return 0;
}

bool Android_JNI_FileClose(void *userdata)
{
    AAsset_close((AAsset *)userdata);
    return true;
}

bool Android_JNI_EnumerateAssetDirectory(const char *path, SDL_EnumerateDirectoryCallback cb, void *userdata)
{
    SDL_assert(path != NULL);

    if (!PrepareAPK()) {
        return false;
    }

    SDL_EnumerationResult result = SDL_ENUM_CONTINUE;
    const char *asset_path = GetAssetPath(path);

    const APKNode *apknode = FindAPKNode(asset_path);
    if (!apknode) {
        return SDL_SetError("No such directory");
    } else if (apknode->info.type != SDL_PATHTYPE_DIRECTORY) {
        return SDL_SetError("Not a directory");
    } else {
        for (const APKNode *node = apknode->children; node && (result == SDL_ENUM_CONTINUE); node = node->next_sibling) {
            result = cb(userdata, path, node->name);
        }
    }

    return (result != SDL_ENUM_FAILURE);
}

bool Android_JNI_GetAssetPathInfo(const char *path, SDL_PathInfo *info)
{
    SDL_assert(path != NULL);

    if (!PrepareAPK()) {
        return false;
    }

    path = GetAssetPath(path);
    const APKNode *apknode = FindAPKNode(path);
    if (!apknode) {
        return SDL_SetError("No such file or directory");
    }
    SDL_copyp(info, &apknode->info);
    return true;
}

static char *GetURIWithNormalizedPath(const char *uri, bool should_append_slash)
{
    if (!uri) {
        return NULL;
    }

    const char *uri_cursor = SDL_strchr(uri, '#');

    // Don't try to normalize real URI's or empty paths
    if (!uri_cursor || !uri_cursor[1]) {
        char *normalized = SDL_strdup(uri);
        if (!normalized) {
            SDL_SetError("Out of memory");
        }
        return normalized;
    }

    uri_cursor++;

    // Final size needs to account for a slash at the end and a null char after it
    char *normalized = SDL_malloc(SDL_strlen(uri) + should_append_slash + 1);
    if (!normalized) {
        SDL_SetError("Out of memory");
        return NULL;
    }

    // Copy "content://<tree>#" to the normalized string
    SDL_strlcpy(normalized, uri, uri_cursor - uri + 1);
    char *path = SDL_strchr(normalized, '#') + 1;
    char *path_cursor = path;

    while (*uri_cursor) {
        // Skip empty path segments (double slashes)
        if (*uri_cursor == '/' || *uri_cursor == '\\') {
            uri_cursor++;
            continue;
        }
        // Single dot path segment, skip
        if (uri_cursor[0] == '.' &&
            (uri_cursor[1] == '\0' || uri_cursor[1] == '/' || uri_cursor[1] == '\\')) {
            uri_cursor++;
            continue;
        }
        // Double dot path segment, remove the previous segment from the normalized path or
        // fail if there is no previous segment to remove (attempting to traverse over the root path)
        if (uri_cursor[0] == '.' && uri_cursor[1] == '.' &&
            (uri_cursor[2] == '\0' || uri_cursor[2] == '/' || uri_cursor[2] == '\\')) {
            if (path_cursor == path) {
                SDL_SetError("Traversing over the root path is not allowed. Path: %s",
                             SDL_strchr(uri, '#') + 1);
                SDL_free(normalized);
                return NULL;
            }
            path_cursor--;
            // Move the path cursor back to the previous path segment,
            // effectively removing the last segment from the normalized path
            while (path_cursor != path && *(path_cursor - 1) != '/') {
                *path_cursor = 0;
                path_cursor--;
            }
            uri_cursor += 2;
            continue;
        }
        // Copy the current path segment from the URI to the normalized path until the next slash or end of string
        while (*uri_cursor && *uri_cursor != '/' && *uri_cursor != '\\') {
            *path_cursor++ = *uri_cursor++;
        }
        // Append a slash to the normalized path if we already have a path segment
        if (path_cursor != path) {
            *path_cursor++ = '/';
        }
    }
    // Remove the trailing slash if it was not requested
    if (!should_append_slash && *(path_cursor -1) == '/') {
        path_cursor--;
    }
    *path_cursor = '\0';

    return normalized;
}

static bool CreateSAFDocumentClass(JNIEnv *env, jobject jSAFDocument)
{
    if (mSAFDocumentClass && fidIsDirectory && fidLastModified && fidSize && midGetUri) {
        return true;
    }

    if (!env || !jSAFDocument) {
        return false;
    }

    if (!mSAFDocumentClass) {
        jclass jLocalSAFDocumentClass = (*env)->GetObjectClass(env, jSAFDocument);
        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }

        mSAFDocumentClass = (*env)->NewGlobalRef(env, jLocalSAFDocumentClass);
        (*env)->DeleteLocalRef(env, jLocalSAFDocumentClass);

        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }
    }

    if (!fidIsDirectory) {
        fidIsDirectory = (*env)->GetFieldID(env, mSAFDocumentClass, "isDirectory", "Z");
        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }
    }

    if (!fidLastModified) {
        fidLastModified = (*env)->GetFieldID(env, mSAFDocumentClass, "lastModified", "J");
        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }
    }

    if (!fidSize) {
        fidSize = (*env)->GetFieldID(env, mSAFDocumentClass, "size", "J");
        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }
    }

    if (!midGetUri) {
        midGetUri = (*env)->GetMethodID(env, mSAFDocumentClass, "getUri", "()Ljava/lang/String;");
        if (Android_JNI_ExceptionOccurred(false)) {
            return false;
        }
    }

    return true;
}

static char *GetDocumentURIFromTreeURI(JNIEnv *env, const char *uri)
{
    // Set "uri" parameter for JNI call
    jstring juri = (*env)->NewStringUTF(env, uri);

    if (Android_JNI_ExceptionOccurred(false)) {
        return NULL;
    }

    // Invoke JNI
    jobject jSAFDocument = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetSAFDocument, juri);

    (*env)->DeleteLocalRef(env, juri);

    if (Android_JNI_ExceptionOccurred(false)) {
        return NULL;
    }

    if (!CreateSAFDocumentClass(env, jSAFDocument)) {
        return NULL;
    }

    // Get the uri from the SAFDocument
    jstring jdocument_uri = (*env)->CallObjectMethod(env, jSAFDocument, midGetUri);
    if (Android_JNI_ExceptionOccurred(false)) {
        return NULL;
    }

    const char *document_uri = (*env)->GetStringUTFChars(env, jdocument_uri, NULL);
    if (Android_JNI_ExceptionOccurred(false)) {
        return NULL;
    }

    // Add an encoded separator ("%2F") at the end
    char *final_uri = NULL;
    SDL_asprintf(&final_uri, "%s%%2F", document_uri);

    (*env)->ReleaseStringUTFChars(env, jdocument_uri, document_uri);
    (*env)->DeleteLocalRef(env, jdocument_uri);
    (*env)->DeleteLocalRef(env, jSAFDocument);

    return final_uri;
}

bool Android_JNI_EnumerateContentDirectory(const char *uri, SDL_EnumerateDirectoryCallback cb, void *userdata)
{
    SDL_assert(uri != NULL);
    SDL_assert(SDL_strncmp(uri, "content://", 10) == 0);

    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    JNIEnv *env = Android_JNI_GetEnv();

    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    char *dirname = NULL;
    char *normalized = NULL;

    // If we are traversing a genuine tree URI and not an SDL generated one, the "dirname"
    // parameter on the enumeration callback must provide the document URI, not the tree URI.
    // Because of that, if we're using a tree URI, we need to fetch the document URI from Java.
    if (!SDL_strchr(uri, '#')) {
        dirname = GetDocumentURIFromTreeURI(env, uri);
    } else {
        // Like the other platforms, dirname is the path as the caller passed it with a single
        // trailing separator, so SDL_GlobDirectory() and apps can strip the base path off it.
        normalized = GetURIWithNormalizedPath(uri, true);
        if (normalized) {
            size_t len = SDL_strlen(uri);
            while (len > 0 && (uri[len - 1] == '/' || uri[len - 1] == '\\')) {
                --len;
            }
            SDL_asprintf(&dirname, "%.*s/", (int)len, uri);
        }
    }

    if (!dirname) {
        SDL_free(normalized);
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Set "uri" parameter for JNI call
    jstring juri = (*env)->NewStringUTF(env, normalized ? normalized : dirname);
    SDL_free(normalized);
    if (Android_JNI_ExceptionOccurred(false)) {
        SDL_free(dirname);
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Invoke JNI
    jobjectArray jFileNamesArray = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetDocumentChildrenNames, juri);

    if (Android_JNI_ExceptionOccurred(false)) {
        SDL_free(dirname);
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    jsize length = (*env)->GetArrayLength(env, jFileNamesArray);
    bool success = true;

    for (int i = 0; i < length; ++i) {
        jstring jFileName = (*env)->GetObjectArrayElement(env, jFileNamesArray, i);

        if (Android_JNI_ExceptionOccurred(false)) {
            success = false;
            break;
        }

        const char *filename = (*env)->GetStringUTFChars(env, jFileName, NULL);

        if (Android_JNI_ExceptionOccurred(false)) {
            success = false;
            break;
        }

        SDL_EnumerationResult result = cb(userdata, dirname, filename);

        (*env)->ReleaseStringUTFChars(env, jFileName, filename);
        (*env)->DeleteLocalRef(env, jFileName);

        if (result != SDL_ENUM_CONTINUE) {
            success = result == SDL_ENUM_SUCCESS;
            break;
        }
    }

    SDL_free(dirname);
    LocalReferenceHolder_Cleanup(&refs);

    return success;
}

bool Android_JNI_GetContentInfo(const char *uri, SDL_PathInfo *info)
{
    SDL_assert(uri != NULL);
    SDL_assert(SDL_strncmp(uri, "content://", 10) == 0);

    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    JNIEnv *env = Android_JNI_GetEnv();

    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    char *normalizedUri = GetURIWithNormalizedPath(uri, false);
    if (!normalizedUri) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Set "uri" parameter for JNI call
    jstring juri = (*env)->NewStringUTF(env, normalizedUri);
    SDL_free(normalizedUri);

    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Invoke JNI
    jobject jSAFDocument = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetSAFDocument, juri);

    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    if (!CreateSAFDocumentClass(env, jSAFDocument)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Get the fields from the SAFDocument object
    bool is_directory = (*env)->GetBooleanField(env, jSAFDocument, fidIsDirectory);
    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    jlong last_modified = (*env)->GetLongField(env, jSAFDocument, fidLastModified);
    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    jlong size = (*env)->GetLongField(env, jSAFDocument, fidSize);
    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return false;
    }

    // Populate the SDL_PathInfo structure
    info->type = is_directory ? SDL_PATHTYPE_DIRECTORY : SDL_PATHTYPE_FILE;
    info->modify_time = (SDL_Time)(last_modified / 1000); // Convert milliseconds to seconds
    info->size = (Uint64)size;

    // Android doesn't provide separate create and access times, so we use modify time for those as well.
    info->create_time = info->modify_time;
    info->access_time = info->modify_time;

    LocalReferenceHolder_Cleanup(&refs);

    return true;
}

// Environment support
void Android_JNI_GetManifestEnvironmentVariables(void)
{
    if (!mActivityClass || !midGetManifestEnvironmentVariables) {
        LOGE("Request to get environment variables before JNI is ready");
        return;
    }

    if (!bHasEnvironmentVariables) {
        JNIEnv *env = Android_JNI_GetEnv();
        bool ret = (*env)->CallStaticBooleanMethod(env, mActivityClass, midGetManifestEnvironmentVariables);
        if (ret) {
            bHasEnvironmentVariables = true;
        }
    }
}

int Android_JNI_OpenFileDescriptor(const char *uri, const char *mode)
{
    // Get fopen-style modes
    int moderead = 0, modewrite = 0, modeappend = 0, modeupdate = 0;
    jboolean no_overwrite = JNI_FALSE;

    for (const char *cmode = mode; *cmode; cmode++) {
        switch (*cmode) {
            case 'a':
                modeappend = 1;
                break;
            case 'r':
                moderead = 1;
                break;
            case 'w':
                modewrite = 1;
                break;
            case '+':
                modeupdate = 1;
                break;
            case 'x':
                no_overwrite = JNI_TRUE;
                break;
            default:
                break;
        }
    }

    // Translate fopen-style modes to ContentResolver modes.
    // Android only allows "r", "w", "wt", "wa", "rw" or "rwt".
    const char *contentResolverMode = "r";

    if (moderead) {
        if (modewrite) {
            contentResolverMode = "rwt";
        } else {
            contentResolverMode = modeupdate ? "rw" : "r";
        }
    } else if (modewrite) {
        contentResolverMode = modeupdate ? "rwt" : "wt";
    } else if (modeappend) {
        contentResolverMode = modeupdate ? "rw" : "wa";
    }

    char *normalizedUri = GetURIWithNormalizedPath(uri, false);
    if (!normalizedUri) {
        return -1;
    }

    JNIEnv *env = Android_JNI_GetEnv();
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    if (!LocalReferenceHolder_Init(&refs, env)) {
        SDL_free(normalizedUri);
        LocalReferenceHolder_Cleanup(&refs);
        return -1;
    }

    jstring jstringUri = (*env)->NewStringUTF(env, normalizedUri);
    jstring jstringMode = (*env)->NewStringUTF(env, contentResolverMode);
    jint fd = (*env)->CallStaticIntMethod(env, mActivityClass, midOpenFileDescriptor, jstringUri, jstringMode, no_overwrite);

    SDL_free(normalizedUri);

    if (Android_JNI_ExceptionOccurred(false)) {
        fd = -1;
    } else if (fd == -1) {
        SDL_SetError("Unspecified error in JNI");
    }

    LocalReferenceHolder_Cleanup(&refs);
    return fd;
}

#ifndef SDL_POWER_DISABLED
/* returns 0 on success or -1 on error (others undefined then)
 * returns truthy or falsy value in plugged, charged and battery
 * returns the value in seconds and percent or -1 if not available
 */
int Android_JNI_GetPowerInfo(int *plugged, int *charged, int *battery, int *seconds, int *percent)
{
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);
    JNIEnv *env = Android_JNI_GetEnv();
    jmethodID mid;
    jobject context;
    jstring action;
    jclass cls;
    jobject filter;
    jobject intent;
    jstring iname;
    jmethodID imid;
    jstring bname;
    jmethodID bmid;
    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return -1;
    }

    // context = SDLActivity.getContext();
    context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);

    action = (*env)->NewStringUTF(env, "android.intent.action.BATTERY_CHANGED");

    cls = (*env)->FindClass(env, "android/content/IntentFilter");

    mid = (*env)->GetMethodID(env, cls, "<init>", "(Ljava/lang/String;)V");
    filter = (*env)->NewObject(env, cls, mid, action);

    (*env)->DeleteLocalRef(env, action);

    mid = (*env)->GetMethodID(env, mActivityClass, "registerReceiver", "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;");
    intent = (*env)->CallObjectMethod(env, context, mid, NULL, filter);

    (*env)->DeleteLocalRef(env, filter);

    cls = (*env)->GetObjectClass(env, intent);

    imid = (*env)->GetMethodID(env, cls, "getIntExtra", "(Ljava/lang/String;I)I");

    // Watch out for C89 scoping rules because of the macro
#define GET_INT_EXTRA(var, key)                                  \
    int var;                                                     \
    iname = (*env)->NewStringUTF(env, key);                      \
    (var) = (*env)->CallIntMethod(env, intent, imid, iname, -1); \
    (*env)->DeleteLocalRef(env, iname);

    bmid = (*env)->GetMethodID(env, cls, "getBooleanExtra", "(Ljava/lang/String;Z)Z");

    // Watch out for C89 scoping rules because of the macro
#define GET_BOOL_EXTRA(var, key)                                            \
    int var;                                                                \
    bname = (*env)->NewStringUTF(env, key);                                 \
    (var) = (*env)->CallBooleanMethod(env, intent, bmid, bname, JNI_FALSE); \
    (*env)->DeleteLocalRef(env, bname);

    if (plugged) {
        // Watch out for C89 scoping rules because of the macro
        GET_INT_EXTRA(plug, "plugged") // == BatteryManager.EXTRA_PLUGGED (API 5)
        if (plug == -1) {
            LocalReferenceHolder_Cleanup(&refs);
            return -1;
        }
        // 1 == BatteryManager.BATTERY_PLUGGED_AC
        // 2 == BatteryManager.BATTERY_PLUGGED_USB
        *plugged = (0 < plug) ? 1 : 0;
    }

    if (charged) {
        // Watch out for C89 scoping rules because of the macro
        GET_INT_EXTRA(status, "status") // == BatteryManager.EXTRA_STATUS (API 5)
        if (status == -1) {
            LocalReferenceHolder_Cleanup(&refs);
            return -1;
        }
        // 5 == BatteryManager.BATTERY_STATUS_FULL
        *charged = (status == 5) ? 1 : 0;
    }

    if (battery) {
        GET_BOOL_EXTRA(present, "present") // == BatteryManager.EXTRA_PRESENT (API 5)
        *battery = present ? 1 : 0;
    }

    if (seconds) {
        *seconds = -1; // not possible
    }

    if (percent) {
        int level;
        int scale;

        // Watch out for C89 scoping rules because of the macro
        {
            GET_INT_EXTRA(level_temp, "level") // == BatteryManager.EXTRA_LEVEL (API 5)
            level = level_temp;
        }
        // Watch out for C89 scoping rules because of the macro
        {
            GET_INT_EXTRA(scale_temp, "scale") // == BatteryManager.EXTRA_SCALE (API 5)
            scale = scale_temp;
        }

        if ((level == -1) || (scale == -1)) {
            LocalReferenceHolder_Cleanup(&refs);
            return -1;
        }
        *percent = level * 100 / scale;
    }

    (*env)->DeleteLocalRef(env, intent);

    LocalReferenceHolder_Cleanup(&refs);
    return 0;
}
#endif // !SDL_POWER_DISABLED

#ifndef SDL_JOYSTICK_DISABLED
void Android_JNI_DetectDevices(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midDetectDevices);
}

void Android_JNI_JoystickSetLED(int device_id, int red, int green, int blue)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midJoystickSetLED, device_id, red, green, blue);
}

void Android_JNI_JoystickSetSensorsEnabled(int device_id, bool enabled)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midJoystickSetSensorsEnabled, device_id, (enabled == 1));
}

void Android_JNI_JoystickSendPowerInfo(int device_id)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midJoystickSendPowerInfo, device_id);
}
#endif // !SDL_JOYSTICK_DISABLED

#ifndef SDL_HAPTIC_DISABLED
void Android_JNI_DetectHapticDevices(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midDetectHapticDevices);
}

void Android_JNI_HapticRun(int device_id, float intensity, int length)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midHapticRun, device_id, intensity, length);
}

void Android_JNI_HapticRumble(int device_id, float low_frequency_intensity, float high_frequency_intensity, int length)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midHapticRumble, device_id, low_frequency_intensity, high_frequency_intensity, length);
}

void Android_JNI_HapticStop(int device_id)
{
    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mControllerManagerClass, midHapticStop, device_id);
}
#endif // !SDL_HAPTIC_DISABLED

// Threads
// Get local storage value
JNIEnv *Android_JNI_GetEnv(void)
{
    // Get JNIEnv from the Thread local storage
    JNIEnv *env = (JNIEnv *)pthread_getspecific(mThreadKey);
    if (!env) {
        // If it fails, try to attach ! (e.g the thread isn't created with SDL_CreateThread()
        int status;

        // There should be a JVM
        if (!mJavaVM) {
            LOGE("Failed, there is no JavaVM");
            return NULL;
        }

        /* Attach the current thread to the JVM and get a JNIEnv.
         * It will be detached by pthread_create destructor 'Android_JNI_ThreadDestroyed' */
        status = (*mJavaVM)->AttachCurrentThread(mJavaVM, &env, NULL);
        if (status < 0) {
            LOGE("Failed to attach current thread (err=%d)", status);
            return NULL;
        }

        // Save JNIEnv into the Thread local storage
        if (!Android_JNI_SetEnv(env)) {
            return NULL;
        }
    }

    return env;
}

// Set up an external thread for using JNI with Android_JNI_GetEnv()
bool Android_JNI_SetupThread(void)
{
    JNIEnv *env;
    int status;

    // There should be a JVM
    if (!mJavaVM) {
        LOGE("Failed, there is no JavaVM");
        return false;
    }

    /* Attach the current thread to the JVM and get a JNIEnv.
     * It will be detached by pthread_create destructor 'Android_JNI_ThreadDestroyed' */
    status = (*mJavaVM)->AttachCurrentThread(mJavaVM, &env, NULL);
    if (status < 0) {
        LOGE("Failed to attach current thread (err=%d)", status);
        return false;
    }

    // Save JNIEnv into the Thread local storage
    if (!Android_JNI_SetEnv(env)) {
        return false;
    }

    return true;
}

// Locale
bool Android_JNI_GetLocale(char *buf, size_t buflen)
{
    bool result = false;
    if (buf && buflen > 0) {
        *buf = '\0';
        JNIEnv *env = Android_JNI_GetEnv();
        jstring string = (jstring)(*env)->CallStaticObjectMethod(env, mActivityClass, midGetPreferredLocales);
        if (string) {
            const char *utf8string = (*env)->GetStringUTFChars(env, string, NULL);
            if (utf8string) {
                result = true;
                SDL_strlcpy(buf, utf8string, buflen);
                (*env)->ReleaseStringUTFChars(env, string, utf8string);
            }
            (*env)->DeleteLocalRef(env, string);
        }
    }
    return result;
}

// Generic messages
// sends message to be handled on the UI event dispatch thread
bool Android_JNI_SendMessage(int command, int param)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midSendMessage, command, param);
}

// Show toast notification
bool Android_JNI_ShowToast(const char *message, int duration, int gravity, int xOffset, int yOffset)
{
    bool result;
    JNIEnv *env = Android_JNI_GetEnv();
    jstring jmessage = (*env)->NewStringUTF(env, message);
    result = (*env)->CallStaticBooleanMethod(env, mActivityClass, midShowToast, jmessage, duration, gravity, xOffset, yOffset);
    (*env)->DeleteLocalRef(env, jmessage);
    return result;
}

bool Android_JNI_OpenURL(const char *url)
{
    bool result;
    JNIEnv *env = Android_JNI_GetEnv();
    jstring jurl = (*env)->NewStringUTF(env, url);
    result = (*env)->CallStaticBooleanMethod(env, mActivityClass, midOpenURL, jurl);
    (*env)->DeleteLocalRef(env, jurl);
    return result;
}

int SDL_GetAndroidSDKVersion(void)
{
    static int sdk_version;
    if (!sdk_version) {
        char sdk[PROP_VALUE_MAX] = { 0 };
        if (__system_property_get("ro.build.version.sdk", sdk) != 0) {
            sdk_version = SDL_atoi(sdk);
        }
    }
    return sdk_version;
}

bool SDL_IsAndroidTablet(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midIsTablet);
}

bool SDL_IsAndroidTV(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    return (*env)->CallStaticBooleanMethod(env, mActivityClass, midIsAndroidTV);
}

SDL_FormFactor SDL_GetAndroidDeviceFormFactor(void)
{
    JNIEnv *env = Android_JNI_GetEnv();
    SDL_FormFactor form_factor = SDL_FORMFACTOR_UNKNOWN;
    jstring string;

    string = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetDeviceFormFactor);
    if (string) {
        const char *utf = (*env)->GetStringUTFChars(env, string, 0);
        if (utf) {
            if (SDL_strcmp(utf, "desktop") == 0) {
                form_factor = SDL_FORMFACTOR_DESKTOP;
            } else if (SDL_strcmp(utf, "tv") == 0) {
                form_factor = SDL_FORMFACTOR_TV;
            } else if (SDL_strcmp(utf, "tablet") == 0) {
                form_factor = SDL_FORMFACTOR_TABLET;
            } else if (SDL_strcmp(utf, "phone") == 0) {
                form_factor = SDL_FORMFACTOR_PHONE;
            } else if (SDL_strcmp(utf, "car") == 0) {
                form_factor = SDL_FORMFACTOR_CAR;
            } else if (SDL_strcmp(utf, "headset") == 0) {
                form_factor = SDL_FORMFACTOR_HEADSET;
            } else if (SDL_strcmp(utf, "watch") == 0) {
                form_factor = SDL_FORMFACTOR_WATCH;
            } else {
                form_factor = SDL_FORMFACTOR_UNKNOWN;
            }
            (*env)->ReleaseStringUTFChars(env, string, utf);
        }
        (*env)->DeleteLocalRef(env, string);
    }

    return form_factor;
}

char *SDL_GetAndroidPackageName(void)
{
    // this doesn't currently cache this, because it's only used by SDL_GetExeName, which _does_ cache it.
    struct LocalReferenceHolder refs = LocalReferenceHolder_Setup(SDL_FUNCTION);

    JNIEnv *env = Android_JNI_GetEnv();
    if (!LocalReferenceHolder_Init(&refs, env)) {
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    // context = SDLActivity.getContext();
    jobject context = (*env)->CallStaticObjectMethod(env, mActivityClass, midGetContext);
    if (!context) {
        SDL_SetError("Couldn't get Android context!");
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    // fileObj = context.getFilesDir();
    jmethodID mid = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, context), "getPackageName", "()Ljava/lang/String;");
    jstring jstr = (jstring)(*env)->CallObjectMethod(env, context, mid);
    if (Android_JNI_ExceptionOccurred(false)) {
        LocalReferenceHolder_Cleanup(&refs);
        return NULL;
    }

    const char *cstr = (*env)->GetStringUTFChars(env, jstr, NULL);
    char *retval = cstr ? SDL_strdup(cstr) : NULL;
    (*env)->ReleaseStringUTFChars(env, jstr, cstr);

    LocalReferenceHolder_Cleanup(&refs);

    return retval;
}

#ifndef SDL_DIALOG_DISABLED
bool Android_JNI_ShowFileDialog(
    SDL_DialogFileCallback callback, void *userdata,
    const SDL_DialogFileFilter *filters, int nfilters, SDL_FileDialogType type,
    bool multiple, const char *initialPath)
{
    if (mAndroidFileDialogData.callback != NULL) {
        SDL_SetError("Only one file dialog can be run at a time.");
        return false;
    }

    // Setup type
    int dialogType = 0;

    switch (type) {
    case SDL_FILEDIALOG_OPENFILE:
        dialogType = 0;
        break;
    case SDL_FILEDIALOG_SAVEFILE:
        multiple = false;
        dialogType = 1;
        break;
    case SDL_FILEDIALOG_OPENFOLDER:
        multiple = false;
        dialogType = 2;
        break;
    default:
        SDL_SetError("Invalid file dialog type");
        return false;
    }

    JNIEnv *env = Android_JNI_GetEnv();

    // Setup filters
    jobjectArray filtersArray = NULL;
    if (filters) {
        jclass stringClass = (*env)->FindClass(env, "java/lang/String");
        filtersArray = (*env)->NewObjectArray(env, nfilters, stringClass, NULL);
        (*env)->DeleteLocalRef(env, stringClass);

        // Convert to string
        for (int i = 0; i < nfilters; i++) {
            jstring str = (*env)->NewStringUTF(env, filters[i].pattern);
            (*env)->SetObjectArrayElement(env, filtersArray, i, str);
            (*env)->DeleteLocalRef(env, str);
        }
    }

    // Setup initial path
    jstring initialPathString = NULL;
    char *normalizedInitialPath = GetURIWithNormalizedPath(initialPath, false);
    if (normalizedInitialPath && *normalizedInitialPath) {
        initialPathString = (*env)->NewStringUTF(env, normalizedInitialPath);
    }
    SDL_free(normalizedInitialPath);

    // Setup data
    static SDL_AtomicInt next_request_code;
    mAndroidFileDialogData.request_code = SDL_AddAtomicInt(&next_request_code, 1);
    mAndroidFileDialogData.userdata = userdata;
    mAndroidFileDialogData.callback = callback;

    // Invoke JNI
    jboolean success = (*env)->CallStaticBooleanMethod(env, mActivityClass,
        midShowFileDialog, filtersArray, (jboolean) multiple,
        dialogType, initialPathString, mAndroidFileDialogData.request_code);
    (*env)->DeleteLocalRef(env, filtersArray);
    (*env)->DeleteLocalRef(env, initialPathString);
    if (!success) {
        mAndroidFileDialogData.callback = NULL;
        SDL_AddAtomicInt(&next_request_code, -1);
        SDL_SetError("Unspecified error in JNI");

        return false;
    }

    return true;
}
#endif // !SDL_DIALOG_DISABLED

void Android_JNI_SetBackButtonTrapActive(bool enabled)
{
    if (!midSetBackButtonTrapEnabled) {
        return;
    }

    JNIEnv *env = Android_JNI_GetEnv();
    (*env)->CallStaticVoidMethod(env, mActivityClass, midSetBackButtonTrapEnabled, enabled);
}

#define RPC_PAGE_SIZE (1024 * 10)
// more size reserved for commands that should not be dropped
#define RPC_PAGE_SIZE_RESERVED (1024 * 1)
static char RPC_cmd_buffer_0[RPC_PAGE_SIZE + RPC_PAGE_SIZE_RESERVED];
static char RPC_cmd_buffer_1[RPC_PAGE_SIZE + RPC_PAGE_SIZE_RESERVED];

static char *RPC_cmd_buffer = NULL;  // RPC_cmd_buffer_0 or RPC_cmd_buffer_1
static int  RPC_cur_cmd_buffer = 0;  // 0 or 1
static int  RPC_cur_size = 0;        // used size
static int  RPC_cur_nb_cmd = 0;      // nb of cmds

static SDL_Mutex *RPC_Mutex = NULL;


static void RPC_Init(void)
{
    RPC_cmd_buffer = RPC_cmd_buffer_0;
    RPC_cur_cmd_buffer = 0;
    RPC_cur_size =  0;
    RPC_cur_nb_cmd = 0;

    if (!RPC_Mutex) {
        RPC_Mutex = SDL_CreateMutex();
    }

    if (!RPC_Mutex) {
        LOGE("failed to create RPC_Mutex mutex");
    }

}

static bool RPC_Send__(RPC_header_t *header, void *data, int data_len, bool priority)
{
    bool ret = true;

    SDL_LockMutex(RPC_Mutex);

    int max_size = (priority ? RPC_PAGE_SIZE + RPC_PAGE_SIZE_RESERVED : RPC_PAGE_SIZE);
    int len = data_len + sizeof (RPC_header_t);

    if (RPC_cur_size + len < max_size) {
        SDL_memcpy(RPC_cmd_buffer + RPC_cur_size, header, sizeof (RPC_header_t));
        RPC_cur_size += sizeof (RPC_header_t);

        if (data) {
            SDL_memcpy(RPC_cmd_buffer + RPC_cur_size, data, data_len);
            RPC_cur_size += data_len;
        }

        RPC_cur_nb_cmd += 1;
#ifdef DEBUG_RPC
        LOGE("send RPC of len %d, cmd=%s", len, cmd2Str(header->cmd));
#endif
    } else {
#ifdef DEBUG_RPC
        LOGE("cannot add RPC of len %d, cmd=%s", len, cmd2Str(header->cmd));
#else
        LOGE("cannot add RPC of len %d, cmd=%u", len, header->cmd);
#endif
        ret = false;
    }

    SDL_UnlockMutex(RPC_Mutex);

    Android_Wake_SDLThread();
    return ret;
}

void Android_LockActivityState(void)
{
    SDL_LockMutex(RPC_Mutex);
}

void Android_UnlockActivityState(void)
{
    SDL_UnlockMutex(RPC_Mutex);
}

void Android_PumpRPC(SDL_Window *window)
{
    int nb_cmd = 0;
    char *cmd_buffer = NULL;

    SDL_LockMutex(RPC_Mutex);

    if (RPC_cur_nb_cmd) {
        cmd_buffer = RPC_cmd_buffer;
        nb_cmd = RPC_cur_nb_cmd;

        // Toggle cmd buffer
        RPC_cur_size = 0;
        RPC_cur_nb_cmd = 0;

        if (RPC_cur_cmd_buffer == 0) {
            RPC_cur_cmd_buffer = 1;
            RPC_cmd_buffer = RPC_cmd_buffer_1;
        } else {
            RPC_cur_cmd_buffer = 0;
            RPC_cmd_buffer = RPC_cmd_buffer_0;
        }
    }

    SDL_UnlockMutex(RPC_Mutex);


#define RPC_Get(foo)                        \
    RPC_data_##foo##_t data;                \
    len = sizeof (data);                    \
    SDL_memcpy(&data, cmd_buffer, len);     \

#define RPC_GetNoData               \
    len = 0;                        \

#ifdef DEBUG_RPC
    if (nb_cmd) {
        SDL_Log("------------New set of RPC cmds, nb: %d", nb_cmd);
    }
#endif

    while (nb_cmd--) {
        RPC_header_t header;
        int len; // don't initialize so that it can trigger some warning with `-Wsometimes-uninitialized` if RPC_Get*() has be forgotten
        SDL_memcpy(&header, cmd_buffer, sizeof (header));
        cmd_buffer += sizeof (header);

#ifdef DEBUG_RPC
        SDL_Log("RPC cmd: %s", cmd2Str(header.cmd));
#endif

        switch (header.cmd) {

                // ------------------------------
                // SDLActivity_tab
                // ------------------------------
#ifndef SDL_VIDEO_DISABLED
            case RPC_cmd_onNativeDropFile:
                {
                    RPC_Get(onNativeDropFile);
                    SDL_SendDropFile(NULL, NULL, data.filename);
                    SDL_SendDropComplete(NULL);
                    SDL_free(data.filename);
                }
                break;

            case RPC_cmd_nativeSetScreenResolution:
                {
                    RPC_Get(nativeSetScreenResolution);
                    Android_SetScreenResolution(data.surfaceWidth, data.surfaceHeight, data.deviceWidth, data.deviceHeight, data.density, data.rate);
                }
                break;

            case RPC_cmd_nativeSetScreenHDRHeadroom:
                {
                    RPC_Get(nativeSetScreenHDRHeadroom);
                    Android_SetScreenHDRHeadroom(data.headroom);
                }
                break;

            case RPC_cmd_onNativeResize:
                {
                    RPC_GetNoData;
                    Android_SendResize(window);
                }
                break;

            case RPC_cmd_onNativeSurfaceCreated:
                {
                    RPC_GetNoData;
                    Android_NativeSurfaceCreated(window);
                }
                break;

            case RPC_cmd_onNativeSurfaceChanged:
                {
                    RPC_GetNoData;
                    Android_NativeSurfaceChanged(window);

                    Android_RestoreScreenKeyboard(SDL_GetVideoDevice(), window);
                }
                break;

            case RPC_cmd_onNativeSurfaceDestroyed:
                {
                    RPC_GetNoData;

                    // onNativeSurfaceDestroyed comes always after nativePause
                    // (see SDLActivity.java), so Paused has already been notified

                    Android_NativeSurfaceDestroyed(window);
                }
                break;
#endif // !SDL_VIDEO_DISABLED

            case RPC_cmd_nativeSendQuit:
                {
                    RPC_GetNoData;
                    Android_OnDestroy();
                }
                break;

            case RPC_cmd_nativePause:
                {
                    RPC_GetNoData;
                    Android_OnPause(window);

                    SDL_SignalSemaphore(Android_PauseSem);
                }
                break;

                // Cancel semaphore if timeout expired
            case RPC_cmd_nativePause_CancelSem:
                {
                    RPC_GetNoData;

                    SDL_TryWaitSemaphore(Android_PauseSem);
                }
                break;

            case RPC_cmd_nativeResume:
                {
                    RPC_GetNoData;
                    Android_OnResume(window);

                    SDL_SignalSemaphore(Android_ResumeSem);
                }
                break;

                // Cancel semaphore if timeout expired
            case RPC_cmd_nativeResume_CancelSem:
                {
                    RPC_GetNoData;

                    SDL_TryWaitSemaphore(Android_ResumeSem);
                }
                break;


            case RPC_cmd_WakeUp:
                {
                    RPC_GetNoData;

                    // TODO: something here ? what's the use case ? clear blocOnPause ?
                    //
                    // this is not sent by SDLActivity.

                    // Finish handling events quickly if we're not paused
                }
                break;

            case RPC_cmd_onNativeScreenKeyboardShown:
                {
                    RPC_GetNoData;
                    SDL_SendScreenKeyboardShown();
                }
                break;

            case RPC_cmd_onNativeScreenKeyboardHidden:
                {
                    RPC_GetNoData;
                    SDL_SendScreenKeyboardHidden();
                }
                break;

#ifndef SDL_VIDEO_DISABLED
            case RPC_cmd_onNativeKeyDown:
                {
                    RPC_Get(onNativeKeyDown);
                    Android_OnKeyDown(data.keycode);
                }
                break;

            case RPC_cmd_onNativeKeyUp:
                {
                    RPC_Get(onNativeKeyUp);
                    Android_OnKeyUp(data.keycode);
                }
                break;

            case RPC_cmd_onNativeSoftReturnKey:
                {
                    RPC_GetNoData;
                    SDL_StopTextInput(window);
                }
                break;

            case RPC_cmd_onNativeKeyboardFocusLost:
                {
                    RPC_GetNoData;

                    // Calling SDL_StopTextInput will take care of hiding the keyboard and cleaning up the DummyText widget
                    SDL_StopTextInput(window);
                }
                break;

            case RPC_cmd_onNativeTouch:
                {
                    RPC_Get(onNativeTouch);
#ifdef MEASURE_LATENCY
                    Uint64 t = SDL_GetTicksNS();
                    SDL_Log("TOUCH[%d] Receive  delta %.2f ms", id_receive, (double)(t - g_touch_prev[id_receive & 1023]) / (double)SDL_NS_PER_MS);
                    id_receive++;
#endif
                    Android_OnTouch(window, data.touch_device_id_in, data.pointer_finger_id_in, data.action, data.x, data.y, data.p);
                }
                break;

            case RPC_cmd_onNativePinchStart:
                {
                    RPC_Get(onNativePinchStart);
                    SDL_SendPinch(SDL_EVENT_PINCH_BEGIN, 0, window, 0, data.span_x, data.span_y, data.focus_x, data.focus_y);
                }
                break;

            case RPC_cmd_onNativePinchUpdate:
                {
                    RPC_Get(onNativePinchUpdate);
                    SDL_SendPinch(SDL_EVENT_PINCH_UPDATE, 0, window, data.scale, data.span_x, data.span_y, data.focus_x, data.focus_y);
                }
                break;

            case RPC_cmd_onNativePinchEnd:
                {
                    RPC_GetNoData;
                    SDL_SendPinch(SDL_EVENT_PINCH_END, 0, window, 0, -1.0f, -1.0f, -1.0f, -1.0f);
                }
                break;

            case RPC_cmd_onNativeMouse:
                {
                    RPC_Get(onNativeMouse);
                    Android_OnMouse(window, data.button, data.action, data.x, data.y, data.relative);
                }
                break;

            case RPC_cmd_onNativePen:
                {
                    RPC_Get(onNativePen);
                    Android_OnPen(window, data.pen_id_in, (SDL_PenDeviceType)data.device_type, data.button, data.action, data.x, data.y, data.p);
                }
                break;

            case RPC_cmd_onNativeClipboardChanged:
                {
                    RPC_GetNoData;

                    // TODO: compute new mime types
                    SDL_SendClipboardUpdate(false, NULL, 0);
                }
                break;
#endif // !SDL_VIDEO_DISABLED

            case RPC_cmd_nativeLowMemory:
                {
                    RPC_GetNoData;

                    // SDLActivity always sent this event when going to pause.
                    // Prevent user to do anything if rendering is not available.
                    if (Android_RenderingAvailable()) {
                        SDL_SendAppEvent(SDL_EVENT_LOW_MEMORY);
                    }
                }
                break;

            case RPC_cmd_onNativeLocaleChanged:
                {
                    RPC_GetNoData;
                    SDL_SendAppEvent(SDL_EVENT_LOCALE_CHANGED);
                }
                break;

#ifndef SDL_VIDEO_DISABLED
            case RPC_cmd_onNativeDarkModeChanged:
                {
                    RPC_Get(onNativeDarkModeChanged);
                    Android_SetDarkMode(data.enabled);
                }
                break;
#endif // !SDL_VIDEO_DISABLED

            case RPC_cmd_nativeFocusChanged:
                {
                    RPC_Get(nativeFocusChanged);
                    SDL_Log("nativeFocusChanged()");
                    SDL_SendWindowEvent(window, (data.hasFocus ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST), 0, 0);
                }
                break;

#ifndef SDL_VIDEO_DISABLED
            case RPC_cmd_onNativeRotationChanged:
                {
                    RPC_Get(onNativeRotationChanged);
                    Android_SetRotation(data.rotation);
                }
                break;

            case RPC_cmd_onNativeInsetsChanged:
                {
                    RPC_Get(onNativeInsetsChanged);
                    Android_SetWindowSafeAreaInsets(window, data.left, data.right, data.top, data.bottom);
                }
                break;

                // This command is sent both from SDLActivity
                // and from SDLThread, through Android_InitTouch() -> Android_JNI_InitTouch() -> initTouch() (java)
            case RPC_cmd_nativeAddTouch:
                {
                    RPC_Get(nativeAddTouch);
                    SDL_AddTouch(Android_ConvertJavaTouchID(data.touchId), SDL_TOUCH_DEVICE_DIRECT, data.name);
                    SDL_free(data.name);
                }
                break;
#endif // !SDL_VIDEO_DISABLED

            case RPC_cmd_nativePermissionResult:
                {
                    RPC_Get(nativePermissionResult);

                    NativePermissionRequestInfo *prev = &pending_permissions;
                    for (NativePermissionRequestInfo *info = prev->next; info != NULL; info = info->next) {
                        if (info->request_code == (int) data.requestCode) {
                            prev->next = info->next;
                            if (info->callback) {
                                info->callback(info->userdata, info->permission, data.result ? true : false);
                            }
                            SDL_free(info->permission);
                            SDL_free(info);

                            /* done */
                            break;
                        }
                        prev = info;
                    }

                }
                break;

#ifndef SDL_DIALOG_DISABLED
            case RPC_cmd_onNativeFileDialog:
                {
                    RPC_Get(onNativeFileDialog);

                    if (mAndroidFileDialogData.callback != NULL && mAndroidFileDialogData.request_code == data.requestCode) {

                        // Handle some error ...
                        if (!data.charFileList) {
                            mAndroidFileDialogData.callback(mAndroidFileDialogData.userdata, NULL, -1);
                            mAndroidFileDialogData.callback = NULL;
                            goto onNativeFileDialog_end;
                        } else {
                            for (int i = 0; i < data.count; i++) {
                                if (!data.charFileList[i]) {
                                    mAndroidFileDialogData.callback(mAndroidFileDialogData.userdata, NULL, -1);
                                    mAndroidFileDialogData.callback = NULL;
                                    goto onNativeFileDialog_end;
                                }
                            }
                        }

                        // Call user-provided callback
                        SDL_ClearError();
                        mAndroidFileDialogData.callback(mAndroidFileDialogData.userdata, (const char *const *) data.charFileList, data.filter);
                        mAndroidFileDialogData.callback = NULL;
                    }

onNativeFileDialog_end:

                    // Cleanup memory
                    for (int i = 0; i < data.count; i++) {
                        SDL_free(data.charFileList[i]);
                    }
                    SDL_free(data.charFileList);
                }
                break;
#endif // !SDL_DIALOG_DISABLED

                // ------------------------------
                // SDLInputConnection_tab
                // ------------------------------
            case RPC_cmd_nativeCommitText:
                {
                    RPC_Get(nativeCommitText);
                    SDL_SendKeyboardText(data.text);
                    SDL_free(data.text);
                }
                break;

            case RPC_cmd_nativeGenerateScancodeForUnichar:
                {
                    RPC_Get(nativeGenerateScancodeForUnichar);
                    SDL_SendKeyboardUnicodeKey(0, data.chUnicode);
                }
                break;


                // ------------------------------
                // SDLAudioManager_tab
                // ------------------------------
#ifndef SDL_AUDIO_DISABLED
            case RPC_cmd_nativeAddAudioDevice:
                {
                    RPC_Get(nativeAddAudioDevice);
#if ALLOW_MULTIPLE_ANDROID_AUDIO_DEVICES
                    if (SDL_GetCurrentAudioDriver() != NULL) {
                        void *handle = (void *)((size_t)data.device_id);
                        if (!SDL_FindPhysicalAudioDeviceByHandle(handle)) {
                            SDL_AddAudioDevice(data.recording, data.name, NULL, NULL, NULL, handle);
                        }
                    }
#endif
                    SDL_free(data.name);
                }

                break;

            case RPC_cmd_nativeRemoveAudioDevice:
                {
                    RPC_Get(nativeRemoveAudioDevice);
#if ALLOW_MULTIPLE_ANDROID_AUDIO_DEVICES
                    if (SDL_GetCurrentAudioDriver() != NULL) {
                        SDL_Log("Removing device with handle %d, recording %d", data.device_id, data.recording);
                        SDL_AudioDeviceDisconnected(SDL_FindPhysicalAudioDeviceByHandle((void *)((size_t)data.device_id)));
                    }
#endif
                }
                break;
#endif // !SDL_AUDIO_DISABLED

#ifdef SDL_ANDROID_GAMEPAD_AS_RPC
                // ------------------------------
                // SDLControllerManager_tab
                // ------------------------------
#ifdef SDL_ANDROID_NEED_CONTROLLER_MANAGER
            case RPC_cmd_onNativeButton:
                {
                    RPC_Get(onNativeButton);
#ifdef SDL_JOYSTICK_ANDROID
                    Android_OnJoyButton(data.device_id, data.keycode, data.scancode, data.down);
#endif
                }
                break;

            case RPC_cmd_onNativeAxis:
                {
                    RPC_Get(onNativeAxis);
#ifdef SDL_JOYSTICK_ANDROID
                    Android_OnJoyAxis(data.device_id, data.axis, data.value);
#endif
                }
                break;

            case RPC_cmd_onNativeHat:
                {
                    RPC_Get(onNativeHat);
#ifdef SDL_JOYSTICK_ANDROID
                    Android_OnJoyHat(data.device_id, data.hat_id, data.x, data.y);
#endif
                }
                break;

            case RPC_cmd_onNativeSensor:
                {
                    RPC_Get(onNativeSensor);
#ifdef SDL_JOYSTICK_ANDROID
                    // In Java there's no Uint64 type, so pass Sint64 as if it was Uint64.
                    Android_OnJoySensor(data.device_id, data.sensor_type, data.sensor_timestamp, data.x, data.y, data.z);
#endif
                }
                break;

            case RPC_cmd_onNativePowerInfo:
                {
                    RPC_Get(onNativePowerInfo);
#ifdef SDL_JOYSTICK_ANDROID
                    Android_OnJoyPowerInfo(data.device_id, data.state, data.percent);
#endif
                }
                break;

            case RPC_cmd_nativeAddJoystick:
                {
                    RPC_Get(nativeAddJoystick);
#ifdef SDL_JOYSTICK_ANDROID
                    Android_AddJoystick(data.device_id, data.device_name, data.device_desc,
                            data.vendor_id, data.product_id, data.button_mask, data.naxes,
                            data.axis_mask, data.nhats, data.can_rumble, data.has_rgb_led,
                            data.has_accelerometer, data.has_gyroscope, data.is_usb);
#endif
                    SDL_free(data.device_name);
                    SDL_free(data.device_desc);

                }
                break;

            case RPC_cmd_nativeRemoveJoystick:
                {
                    RPC_Get(nativeRemoveJoystick);

#ifdef SDL_JOYSTICK_ANDROID
                    Android_RemoveJoystick(data.device_id);
#endif

                }
                break;
#endif // SDL_ANDROID_NEED_CONTROLLER_MANAGER

            case RPC_cmd_nativeAddHaptic:
                {
                    RPC_Get(nativeAddHaptic);

#ifdef SDL_HAPTIC_ANDROID
                    Android_AddHaptic(data.device_id, data.device_name);
#endif
                    SDL_free(data.device_name);

                }
                break;

            case RPC_cmd_nativeRemoveHaptic:
                {
                    RPC_Get(nativeRemoveHaptic);
#ifdef SDL_HAPTIC_ANDROID
                    Android_RemoveHaptic(data.device_id);
#endif

                }
                break;
#endif


                // ------------------------------
                // HIDDeviceManager_tab
                // ------------------------------

            default:
                len = 0;
                SDL_Log("Error unknown RPC cmd %u", header.cmd);

        }

        cmd_buffer += len;
    }
}

bool Android_JNI_ReadInt(const char *name, int *val)
{
    JNIEnv *env = Android_JNI_GetEnv();
    jclass clazz;
    jfieldID fieldID;

    if (!name || !env) {
        return false;
    }

    clazz = (*env)->FindClass(env, "org/libsdl/app/SDLActivity");
    if (!val || !clazz) {
        goto error;
    }

    fieldID = (*env)->GetStaticFieldID(env, clazz, name, "I");
    if (!fieldID) {
        goto error;
    }

    *val = (*env)->GetStaticIntField(env, clazz, fieldID);
    return true;

error:
    SDL_Log("Failed to find 'int' parameter '%s'", name);
    return false;
}

bool Android_JNI_ReadFloat(const char *name, float *val)
{
    JNIEnv *env = Android_JNI_GetEnv();
    jclass clazz;
    jfieldID fieldID;

    if (!name || !env) {
        return false;
    }

    clazz = (*env)->FindClass(env, "org/libsdl/app/SDLActivity");
    if (!val || !clazz) {
        goto error;
    }

    fieldID = (*env)->GetStaticFieldID(env, clazz, name, "F");
    if (!fieldID) {
        goto error;
    }

    *val = (*env)->GetStaticFloatField(env, clazz, fieldID);
    return true;

error:
    SDL_Log("Failed to find 'float' parameter '%s'", name);
    return false;
}

bool Android_JNI_ReadBoolean(const char *name, bool *val)
{
    JNIEnv *env = Android_JNI_GetEnv();
    jclass clazz;
    jfieldID fieldID;

    if (!name || !env) {
        return false;
    }

    clazz = (*env)->FindClass(env, "org/libsdl/app/SDLActivity");
    if (!val || !clazz) {
        goto error;
    }

    fieldID = (*env)->GetStaticFieldID(env, clazz, name, "Z");
    if (!fieldID) {
        goto error;
    }

    *val = (*env)->GetStaticBooleanField(env, clazz, fieldID);
    return true;

error:
    SDL_Log("Failed to find 'bool' parameter '%s'", name);
    return false;
}

#endif // SDL_PLATFORM_ANDROID
