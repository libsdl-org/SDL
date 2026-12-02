package org.libsdl.app;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

import android.annotation.SuppressLint;
import android.content.Context;
import android.hardware.BatteryState;
import android.hardware.input.InputManager;
import android.hardware.input.InputManager.InputDeviceListener;
import android.hardware.lights.Light;
import android.hardware.lights.LightsRequest;
import android.hardware.lights.LightsManager;
import android.hardware.lights.LightState;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.graphics.Color;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;


public class SDLControllerManager
{
    // These match SDL_PowerState
    static final int SDL_POWERSTATE_UNKNOWN = 0;
    static final int SDL_POWERSTATE_ON_BATTERY = 1;
    static final int SDL_POWERSTATE_NO_BATTERY = 2;
    static final int SDL_POWERSTATE_CHARGING = 3;
    static final int SDL_POWERSTATE_CHARGED = 4;

    static native void nativeSetupJNI();

    static native void nativeAddJoystick(int device_id, String name, String desc,
                                                int vendor_id, int product_id,
                                                int button_mask,
                                                int naxes, int axis_mask, int nhats, boolean can_rumble, boolean has_rgb_led,
                                                boolean has_accelerometer, boolean has_gyroscope,
                                                boolean is_usb, boolean has_touchpad);
    static native void nativeRemoveJoystick(int device_id);
    static native void nativeAddHaptic(int device_id, String name);
    static native void nativeRemoveHaptic(int device_id);
    static public native boolean onNativePadDown(int device_id, int keycode, int scancode);
    static public native boolean onNativePadUp(int device_id, int keycode, int scancode);
    static native void onNativeJoy(int device_id, int axis,
                                          float value);
    static native void onNativeHat(int device_id, int hat_id,
                                          int x, int y);
    static native void onNativeJoySensor(int device_id, int sensor_type, long sensor_timestamp, float x, float y, float z);
    static native void onNativePowerInfo(int device_id, int state, int percent);
    static native void onNativeJoyTouchpadPress(int device_id, boolean pressed);

    protected static SDLJoystickHandler mJoystickHandler;
    protected static SDLHapticHandler mHapticHandler;
    protected static SDLDeviceListener mDeviceListener;

    private static final String TAG = "SDLControllerManager";

    static void initialize() {
        if (mJoystickHandler == null) {
            mJoystickHandler = new SDLJoystickHandler();
        }

        if (mHapticHandler == null && SDL.isSubsystemCompiled(SDL.SDL_INIT_HAPTIC)) {
            if (Build.VERSION.SDK_INT >= 31 /* Android 12.0 (S) */) {
                mHapticHandler = new SDLHapticHandler_API31();
            } else if (Build.VERSION.SDK_INT >= 26 /* Android 8.0 (O) */) {
                mHapticHandler = new SDLHapticHandler_API26();
            } else {
                mHapticHandler = new SDLHapticHandler();
            }
        }
    }

    static public void initializeDeviceListener() {
        if (mDeviceListener == null) {
            mDeviceListener = new SDLDeviceListener();

            InputManager im = (InputManager) SDL.getContext().getSystemService(Context.INPUT_SERVICE);
            im.registerInputDeviceListener(mDeviceListener, null);
        }
    }

    static public void shutdownDeviceListener() {
        if (mDeviceListener != null) {
            InputManager im = (InputManager) SDL.getContext().getSystemService(Context.INPUT_SERVICE);
            im.unregisterInputDeviceListener(mDeviceListener);
            mDeviceListener = null;
        }
    }

    // Joystick glue code, just a series of stubs that redirect to the SDLJoystickHandler instance
    static public boolean handleJoystickMotionEvent(MotionEvent event) {
        return mJoystickHandler != null && mJoystickHandler.handleMotionEvent(event);
    }

    static public boolean handleJoystickTouchMotionEvent(MotionEvent event) {
        return mJoystickHandler != null && mJoystickHandler.handleTouchMotionEvent(event);
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void detectDevices() {
        mJoystickHandler.detectDevices();
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void joystickSetLED(int device_id, int red, int green, int blue) {
        mJoystickHandler.setLED(device_id, red, green, blue);
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void joystickSetSensorsEnabled(int device_id, boolean enabled) {
        mJoystickHandler.setSensorsEnabled(device_id, enabled);
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void joystickSendPowerInfo(int device_id) {
        mJoystickHandler.sendPowerInfo(device_id);
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void detectHapticDevices() {
        if (mHapticHandler != null) {
            mHapticHandler.detectHapticDevices();
        }
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void hapticRun(int device_id, float intensity, int length) {
        if (mHapticHandler != null) {
            mHapticHandler.run(device_id, intensity, length);
        }
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void hapticRumble(int device_id, float low_frequency_intensity, float high_frequency_intensity, int length) {
        if (mHapticHandler != null) {
            mHapticHandler.rumble(device_id, low_frequency_intensity, high_frequency_intensity, length);
        }
    }

    /**
     * This method is called by SDL using JNI.
     */
    static void hapticStop(int device_id)
    {
        if (mHapticHandler != null) {
            mHapticHandler.stop(device_id);
        }
    }

    // Check if a given device is considered a possible SDL joystick
    static public boolean isDeviceSDLJoystick(InputDevice device) {
        // No virtual device (eg nonnegative deviceId. VIRTUAL_KEYBOARD equals -1)
        if (device == null || device.isVirtual()) {
            return false;
        }
        int sources = device.getSources();

        /* This is called for every button press, so let's not spam the logs */
        /*
        if ((sources & InputDevice.SOURCE_CLASS_JOYSTICK) != 0) {
            Log.v(TAG, "Input device " + device.getName() + " has class joystick.");
        }
        if ((sources & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) {
            Log.v(TAG, "Input device " + device.getName() + " is a dpad.");
        }
        if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
            Log.v(TAG, "Input device " + device.getName() + " is a gamepad.");
        }
        */

        return ((sources & InputDevice.SOURCE_CLASS_JOYSTICK) != 0 ||
                ((sources & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD) ||
                ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD)
        );
    }

    static public boolean isDeviceSDLJoystick(int deviceId) {
        return isDeviceSDLJoystick(InputDevice.getDevice(deviceId));
    }
}


class SDLDeviceListener implements InputDeviceListener
{
    @Override
    public void onInputDeviceAdded(int deviceId) {
        SDLControllerManager.mJoystickHandler.deviceChanged(deviceId);
    }

    @Override
    public void onInputDeviceChanged(int deviceId) {
        // The controller might not have had joystick sources previously
        SDLControllerManager.mJoystickHandler.deviceChanged(deviceId);
    }

    @Override
    public void onInputDeviceRemoved(int deviceId) {
        // InputDevice.getDevice(deviceId) returns NULL. so we cannot check device type
        SDLControllerManager.mJoystickHandler.deviceRemoved(deviceId);
    }
}


/* Actual joystick functionality available for API >= 19 devices */
class SDLJoystickHandler {

    static class SDLJoystick {
        int device_id;
        String name;
        String desc;
        ArrayList<InputDevice.MotionRange> axes;
        ArrayList<InputDevice.MotionRange> hats;
        ArrayList<Light> lights;
        LightsManager.LightsSession lightsSession;
        SensorManager sensorManager;
        SDLJoySensorListener sensorListener;
        Sensor accelerometerSensor;
        Sensor gyroscopeSensor;
        volatile boolean sensorsRequested;
        boolean sensorsEnabled;
        boolean gyroscopeRegistered;
    }
    static class RangeComparator implements Comparator<InputDevice.MotionRange> {
        @Override
        public int compare(InputDevice.MotionRange arg0, InputDevice.MotionRange arg1) {
            // Some controllers, like the Moga Pro 2, return AXIS_GAS (22) for right trigger and AXIS_BRAKE (23) for left trigger - swap them so they're sorted in the right order for SDL
            int arg0Axis = arg0.getAxis();
            int arg1Axis = arg1.getAxis();
            if (arg0Axis == MotionEvent.AXIS_GAS) {
                arg0Axis = MotionEvent.AXIS_BRAKE;
            } else if (arg0Axis == MotionEvent.AXIS_BRAKE) {
                arg0Axis = MotionEvent.AXIS_GAS;
            }
            if (arg1Axis == MotionEvent.AXIS_GAS) {
                arg1Axis = MotionEvent.AXIS_BRAKE;
            } else if (arg1Axis == MotionEvent.AXIS_BRAKE) {
                arg1Axis = MotionEvent.AXIS_GAS;
            }

            // Make sure the AXIS_Z is sorted between AXIS_RY and AXIS_RZ.
            // This is because the usual pairing are:
            // - AXIS_X + AXIS_Y (left stick).
            // - AXIS_RX, AXIS_RY (sometimes the right stick, sometimes triggers).
            // - AXIS_Z, AXIS_RZ (sometimes the right stick, sometimes triggers).
            // This sorts the axes in the above order, which tends to be correct
            // for Xbox-ish game pads that have the right stick on RX/RY and the
            // triggers on Z/RZ.
            //
            // Gamepads that don't have AXIS_Z/AXIS_RZ but use
            // AXIS_LTRIGGER/AXIS_RTRIGGER are unaffected by this.
            //
            // References:
            // - https://developer.android.com/develop/ui/views/touch-and-input/game-controllers/controller-input
            // - https://www.kernel.org/doc/html/latest/input/gamepad.html
            if (arg0Axis == MotionEvent.AXIS_Z) {
                arg0Axis = MotionEvent.AXIS_RZ - 1;
            } else if (arg0Axis > MotionEvent.AXIS_Z && arg0Axis < MotionEvent.AXIS_RZ) {
                --arg0Axis;
            }
            if (arg1Axis == MotionEvent.AXIS_Z) {
                arg1Axis = MotionEvent.AXIS_RZ - 1;
            } else if (arg1Axis > MotionEvent.AXIS_Z && arg1Axis < MotionEvent.AXIS_RZ) {
                --arg1Axis;
            }

            return arg0Axis - arg1Axis;
        }
    }

    private final ArrayList<SDLJoystick> mJoysticks;

    // Android builds controllers from several kernel devices, e.g. adding the motion sensors after the
    // gamepad, so we wait for input devices to settle before adding a joystick. Android can also
    // deadlock if a sensor listener is registered while an input device change is being processed,
    // so we wait for input devices to settle before changing sensor registration.
    private static final long INPUT_DEVICE_SETTLE_TIME_MS = 200;
    private volatile long mLastInputDeviceChangeTime;
    private final Handler mHandler;

    SDLJoystickHandler() {

        mJoysticks = new ArrayList<SDLJoystick>();
        mHandler = new Handler(Looper.getMainLooper());
    }

    private void postWhenInputDevicesSettle(final Runnable action) {
        mHandler.post(new Runnable() {
            @Override
            public void run() {
                long delay = mLastInputDeviceChangeTime + INPUT_DEVICE_SETTLE_TIME_MS - SystemClock.uptimeMillis();
                if (delay > 0) {
                    // Input devices are still changing, try again once they settle
                    mHandler.postDelayed(this, delay);
                    return;
                }
                action.run();
            }
        });
    }

    void deviceChanged(final int device_id) {
        mLastInputDeviceChangeTime = SystemClock.uptimeMillis();
        postWhenInputDevicesSettle(new Runnable() {
            @Override
            public void run() {
                if (SDLControllerManager.isDeviceSDLJoystick(device_id)) {
                    deviceAdded(device_id);
                }
            }
        });
    }

    /**
     * Handles adding and removing of input devices.
     */
    synchronized void detectDevices() {
        int[] deviceIds = InputDevice.getDeviceIds();
        for (int device_id : deviceIds) {
            if (SDLControllerManager.isDeviceSDLJoystick(device_id)) {
                deviceAdded(device_id);
            }
        }
    }

    boolean deviceIsUnnamedQuestController(InputDevice joystickDevice) {
        return Build.VERSION.SDK_INT >= 29 && 
            Build.MANUFACTURER.equals("Oculus") && Build.MODEL.startsWith("Quest") && 
            joystickDevice.getName().startsWith("Device 0x");
    }

    void deviceAdded(int device_id) {
        InputDevice joystickDevice = InputDevice.getDevice(device_id);
        if (joystickDevice == null ) {
            return;
        }

        SDLJoystick joystick = getJoystick(device_id);
        if (joystick == null) {

            if (deviceIsUnnamedQuestController(joystickDevice)) {
                if (!joystickDevice.isExternal() && (joystickDevice.getSources() & InputDevice.SOURCE_GAMEPAD) == 0) {
                    // This is the Quest's dummy controller, which we want to ignore.
                    return;
                }
            }

            joystick = new SDLJoystick();
            joystick.device_id = device_id;
            joystick.name = getJoystickName(joystickDevice);
            joystick.desc = getJoystickDescriptor(joystickDevice);
            joystick.axes = new ArrayList<InputDevice.MotionRange>();
            joystick.hats = new ArrayList<InputDevice.MotionRange>();
            java.util.Set<Integer> axisStrsSet = new java.util.HashSet<Integer>();
            joystick.lights = new ArrayList<Light>();

            List<InputDevice.MotionRange> ranges = joystickDevice.getMotionRanges();
            Collections.sort(ranges, new RangeComparator());

            // TV remotes can have generic axes for their extra buttons, which makes them look like
            // joysticks. Leave those axes out so the remote is just a D-pad and buttons, which lets
            // SDL_HINT_TV_REMOTE_AS_JOYSTICK recognize it.
            boolean isTVRemote = deviceIsTVRemote(joystickDevice, ranges);

            for (InputDevice.MotionRange range : ranges) {
                if (isTVRemote && isGenericAxis(range.getAxis())) {
                    continue;
                }
                if (((range.getSource() & InputDevice.SOURCE_CLASS_JOYSTICK) != 0) && axisStrsSet.add(range.getAxis())) {
                    if (range.getAxis() == MotionEvent.AXIS_HAT_X || range.getAxis() == MotionEvent.AXIS_HAT_Y) {
                        joystick.hats.add(range);
                    } else {
                        joystick.axes.add(range);
                    }
                }
            }

            if (Build.VERSION.SDK_INT >= 31 /* Android 12.0 (S) */) {
                LightsManager lightsManager = joystickDevice.getLightsManager();
                List<Light> lights = lightsManager.getLights();
                for (Light light : lights) {
                    if (light.hasRgbControl()) {
                        joystick.lights.add(light);
                    }
                }
                if (!joystick.lights.isEmpty()) {
                    joystick.lightsSession = lightsManager.openSession();
                }
                SensorManager sensorManager = joystickDevice.getSensorManager();
                if (sensorManager != null) {
                    joystick.sensorManager = sensorManager;
                    joystick.sensorListener = new SDLJoySensorListener(joystick.device_id);
                    joystick.accelerometerSensor = sensorManager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
                    joystick.gyroscopeSensor = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
                }
            }

            mJoysticks.add(joystick);
        }

        boolean can_rumble = false;
        boolean has_rgb_led = false;
        boolean has_accelerometer = false;
        boolean has_gyroscope = false;
        boolean has_touchpad = false;
        if (Build.VERSION.SDK_INT >= 31 /* Android 12.0 (S) */) {
            VibratorManager vibratorManager = joystickDevice.getVibratorManager();
            int[] vibrators = vibratorManager.getVibratorIds();
            if (vibrators.length > 0) {
                can_rumble = true;
            }
            if (!joystick.lights.isEmpty()) {
                has_rgb_led = true;
            }
            if (joystick.accelerometerSensor != null) {
                has_accelerometer = true;
            }
            if (joystick.gyroscopeSensor != null) {
                has_gyroscope = true;
            }
        }

        SDLControllerManager.nativeAddJoystick(joystick.device_id, joystick.name, joystick.desc,
                getVendorId(joystickDevice), getProductId(joystickDevice),
                getButtonMask(joystickDevice), joystick.axes.size(), getAxisMask(joystick.axes), joystick.hats.size()/2, can_rumble, has_rgb_led,
                has_accelerometer, has_gyroscope, isUSBDevice(joystickDevice), has_touchpad);

        // The device has settled, so let SDL know whether it has a battery
        sendPowerInfo(joystick.device_id);
    }

    void deviceRemoved(int device_id) {
        mLastInputDeviceChangeTime = SystemClock.uptimeMillis();
        for (int i = 0; i < mJoysticks.size(); i++) {
            if (mJoysticks.get(i).device_id == device_id) {

                SDLControllerManager.nativeRemoveJoystick(device_id);

                if (Build.VERSION.SDK_INT >= 31 /* Android 12.0 (S) */) {
                    if (mJoysticks.get(i).lightsSession != null) {
                        try {
                            mJoysticks.get(i).lightsSession.close();
                        } catch (Exception e) {
                            // Session may already be unregistered when device disconnects
                        }
                        mJoysticks.get(i).lightsSession = null;
                    }
                }
                mJoysticks.remove(i);
                break;
            }
        }
    }

    synchronized protected SDLJoystick getJoystick(int device_id) {
        for (SDLJoystick joystick : mJoysticks) {
            if (joystick.device_id == device_id) {
                return joystick;
            }
        }
        return null;
    }

    /**
     * Handles given MotionEvent.
     * @param event the event to be handled.
     * @return if given event was processed.
     */
    boolean handleMotionEvent(MotionEvent event) {
        int actionPointerIndex = event.getActionIndex();
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_MOVE) {
            SDLJoystick joystick = getJoystick(event.getDeviceId());
            if (joystick != null) {
                for (int i = 0; i < joystick.axes.size(); i++) {
                    InputDevice.MotionRange range = joystick.axes.get(i);
                    /* Normalize the value to -1...1 */
                    float value = (event.getAxisValue(range.getAxis(), actionPointerIndex) - range.getMin()) / range.getRange() * 2.0f - 1.0f;
                    SDLControllerManager.onNativeJoy(joystick.device_id, i, value);
                }
                for (int i = 0; i < joystick.hats.size() / 2; i++) {
                    int hatX = Math.round(event.getAxisValue(joystick.hats.get(2 * i).getAxis(), actionPointerIndex));
                    int hatY = Math.round(event.getAxisValue(joystick.hats.get(2 * i + 1).getAxis(), actionPointerIndex));
                    SDLControllerManager.onNativeHat(joystick.device_id, i, hatX, hatY);
                }
            }
        }
        return true;
    }

    boolean handleTouchMotionEvent(MotionEvent event) {
        int actionPointerIndex = event.getActionIndex();
        int action = event.getActionMasked();
        if (event.getToolType(actionPointerIndex) == MotionEvent.TOOL_TYPE_FINGER) {
            SDLJoystick joystick = getJoystick(event.getDeviceId());
            if (joystick != null) {
                if (action == MotionEvent.ACTION_DOWN) {
                    SDLControllerManager.onNativeJoyTouchpadPress(joystick.device_id, true);
                } else if (action == MotionEvent.ACTION_UP) {
                    SDLControllerManager.onNativeJoyTouchpadPress(joystick.device_id, false);
                }
                return true;
            }
        }
        return false;
    }

    // Linux splits HID devices with several top level collections into separate input devices, adding
    // a suffix to the name of each extra one, e.g. "PG-9083S Consumer Control". Android merges them
    // back into one input device, named after whichever was added first.
    private static final String[] HID_COLLECTION_SUFFIXES = {
        " Consumer Control",
        " System Control",
        " Keyboard",
        " Mouse",
        " Touchpad",
    };

    String getJoystickName(InputDevice joystickDevice) {
        String name = joystickDevice.getName();

        // Only rename gamepads, the suffixes identify devices that shouldn't be treated as gamepads
        if ((joystickDevice.getSources() & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
            for (String suffix : HID_COLLECTION_SUFFIXES) {
                if (name.endsWith(suffix) && name.length() > suffix.length()) {
                    return name.substring(0, name.length() - suffix.length());
                }
            }

            if (deviceIsUnnamedQuestController(joystickDevice)) {
                if (joystickDevice.isExternal()) {
                    return "Touch Controller Gamepad Mode";
                }
            }
        }
        return name;
    }

    String getJoystickDescriptor(InputDevice joystickDevice) {
        String desc = joystickDevice.getDescriptor();

        if (desc != null && !desc.isEmpty()) {
            return desc;
        }

        return joystickDevice.getName();
    }

    int getProductId(InputDevice joystickDevice) {
        return joystickDevice.getProductId();
    }

    int getVendorId(InputDevice joystickDevice) {
        return joystickDevice.getVendorId();
    }

    boolean isUSBDevice(InputDevice joystickDevice) {
        if (joystickDevice.isVirtual()) {
            return false;
        }

        if (Build.VERSION.SDK_INT >= 29 /* Android 10.0 (Q) */ && !joystickDevice.isExternal()) {
            return true;
        }

        int vendor_id = joystickDevice.getVendorId();
        int product_id = joystickDevice.getProductId();
        if (vendor_id == 0 && product_id == 0) {
            return false;
        }

        try {
            UsbManager usbManager = (UsbManager) SDL.getContext().getSystemService(Context.USB_SERVICE);
            if (usbManager != null) {
                for (UsbDevice usbDevice : usbManager.getDeviceList().values()) {
                    if (usbDevice.getVendorId() == vendor_id && usbDevice.getProductId() == product_id) {
                        return true;
                    }
                }
            }
        } catch (Exception e) {
            // We can't see USB devices
        }
        return false;
    }

    static boolean isGenericAxis(int axis) {
        return (axis >= MotionEvent.AXIS_GENERIC_1 && axis <= MotionEvent.AXIS_GENERIC_16);
    }

    // A TV remote has a D-pad but isn't a gamepad, and has no real joystick axes
    static boolean deviceIsTVRemote(InputDevice device, List<InputDevice.MotionRange> ranges) {
        int sources = device.getSources();
        if ((sources & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) {
            return false;
        }
        if ((sources & InputDevice.SOURCE_DPAD) != InputDevice.SOURCE_DPAD) {
            return false;
        }
        for (InputDevice.MotionRange range : ranges) {
            if ((range.getSource() & InputDevice.SOURCE_CLASS_JOYSTICK) != 0 && !isGenericAxis(range.getAxis())) {
                return false;
            }
        }
        return true;
    }

    void sendPowerInfo(int device_id) {
        if (Build.VERSION.SDK_INT < 31 /* Android 12.0 (S) */) {
            return;
        }

        InputDevice joystickDevice = InputDevice.getDevice(device_id);
        if (joystickDevice == null) {
            return;
        }

        BatteryState batteryState = joystickDevice.getBatteryState();
        int state = SDLControllerManager.SDL_POWERSTATE_NO_BATTERY;
        int percent = -1;
        if (batteryState.isPresent()) {
            switch (batteryState.getStatus()) {
                case BatteryState.STATUS_CHARGING:
                    state = SDLControllerManager.SDL_POWERSTATE_CHARGING;
                    break;
                case BatteryState.STATUS_DISCHARGING:
                    state = SDLControllerManager.SDL_POWERSTATE_ON_BATTERY;
                    break;
                case BatteryState.STATUS_NOT_CHARGING:
                    // Plugged in but not charging, same as the Linux power_supply "Not charging" case
                case BatteryState.STATUS_FULL:
                    state = SDLControllerManager.SDL_POWERSTATE_CHARGED;
                    break;
                default:
                    state = SDLControllerManager.SDL_POWERSTATE_UNKNOWN;
                    break;
            }

            float capacity = batteryState.getCapacity();
            if (!Float.isNaN(capacity)) {
                percent = Math.round(capacity * 100.0f);
            }
        }
        SDLControllerManager.onNativePowerInfo(device_id, state, percent);
    }

    int getAxisMask(List<InputDevice.MotionRange> ranges) {
        // For compatibility, keep computing the axis mask like before,
        // only really distinguishing 2, 4 and 6 axes.
        int axis_mask = 0;
        if (ranges.size() >= 2) {
            // ((1 << SDL_GAMEPAD_AXIS_LEFTX) | (1 << SDL_GAMEPAD_AXIS_LEFTY))
            axis_mask |= 0x0003;
        }
        if (ranges.size() >= 4) {
            // ((1 << SDL_GAMEPAD_AXIS_RIGHTX) | (1 << SDL_GAMEPAD_AXIS_RIGHTY))
            axis_mask |= 0x000c;
        }
        if (ranges.size() >= 6) {
            // ((1 << SDL_GAMEPAD_AXIS_LEFT_TRIGGER) | (1 << SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
            axis_mask |= 0x0030;
        }
        // Also add an indicator bit for whether the sorting order has changed.
        // This serves to disable outdated gamecontrollerdb.txt mappings.
        boolean have_z = false;
        boolean have_past_z_before_rz = false;
        for (InputDevice.MotionRange range : ranges) {
            int axis = range.getAxis();
            if (axis == MotionEvent.AXIS_Z) {
                have_z = true;
            } else if (axis > MotionEvent.AXIS_Z && axis < MotionEvent.AXIS_RZ) {
                have_past_z_before_rz = true;
            }
        }
        if (have_z && have_past_z_before_rz) {
            // If both these exist, the compare() function changed sorting order.
            // Set a bit to indicate this fact.
            axis_mask |= 0x8000;
        }
        return axis_mask;
    }

    int getButtonMask(InputDevice joystickDevice) {
        int button_mask = 0;
        int[] keys = new int[] {
            KeyEvent.KEYCODE_BUTTON_A,
            KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_BUTTON_X,
            KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_BACK,
            KeyEvent.KEYCODE_MENU,
            KeyEvent.KEYCODE_BUTTON_MODE,
            KeyEvent.KEYCODE_BUTTON_START,
            KeyEvent.KEYCODE_BUTTON_THUMBL,
            KeyEvent.KEYCODE_BUTTON_THUMBR,
            KeyEvent.KEYCODE_BUTTON_L1,
            KeyEvent.KEYCODE_BUTTON_R1,
            KeyEvent.KEYCODE_DPAD_UP,
            KeyEvent.KEYCODE_DPAD_DOWN,
            KeyEvent.KEYCODE_DPAD_LEFT,
            KeyEvent.KEYCODE_DPAD_RIGHT,
            KeyEvent.KEYCODE_BUTTON_SELECT,
            KeyEvent.KEYCODE_DPAD_CENTER,

            // These don't map into any SDL controller buttons directly
            KeyEvent.KEYCODE_BUTTON_L2,
            KeyEvent.KEYCODE_BUTTON_R2,
            KeyEvent.KEYCODE_BUTTON_C,
            KeyEvent.KEYCODE_BUTTON_Z,
            KeyEvent.KEYCODE_BUTTON_1,
            KeyEvent.KEYCODE_BUTTON_2,
            KeyEvent.KEYCODE_BUTTON_3,
            KeyEvent.KEYCODE_BUTTON_4,
            KeyEvent.KEYCODE_BUTTON_5,
            KeyEvent.KEYCODE_BUTTON_6,
            KeyEvent.KEYCODE_BUTTON_7,
            KeyEvent.KEYCODE_BUTTON_8,
            KeyEvent.KEYCODE_BUTTON_9,
            KeyEvent.KEYCODE_BUTTON_10,
            KeyEvent.KEYCODE_BUTTON_11,
            KeyEvent.KEYCODE_BUTTON_12,
            KeyEvent.KEYCODE_BUTTON_13,
            KeyEvent.KEYCODE_BUTTON_14,
            KeyEvent.KEYCODE_BUTTON_15,
            KeyEvent.KEYCODE_BUTTON_16,
        };
        int[] masks = new int[] {
            (1 << 0),   // A -> A
            (1 << 1),   // B -> B
            (1 << 2),   // X -> X
            (1 << 3),   // Y -> Y
            (1 << 4),   // BACK -> BACK
            (1 << 6),   // MENU -> START
            (1 << 5),   // MODE -> GUIDE
            (1 << 6),   // START -> START
            (1 << 7),   // THUMBL -> LEFTSTICK
            (1 << 8),   // THUMBR -> RIGHTSTICK
            (1 << 9),   // L1 -> LEFTSHOULDER
            (1 << 10),  // R1 -> RIGHTSHOULDER
            (1 << 11),  // DPAD_UP -> DPAD_UP
            (1 << 12),  // DPAD_DOWN -> DPAD_DOWN
            (1 << 13),  // DPAD_LEFT -> DPAD_LEFT
            (1 << 14),  // DPAD_RIGHT -> DPAD_RIGHT
            (1 << 4),   // SELECT -> BACK
            (1 << 0),   // DPAD_CENTER -> A
            (1 << 15),  // L2 -> ??
            (1 << 16),  // R2 -> ??
            (1 << 17),  // C -> ??
            (1 << 18),  // Z -> ??
            (1 << 20),  // 1 -> ??
            (1 << 21),  // 2 -> ??
            (1 << 22),  // 3 -> ??
            (1 << 23),  // 4 -> ??
            (1 << 24),  // 5 -> ??
            (1 << 25),  // 6 -> ??
            (1 << 26),  // 7 -> ??
            (1 << 27),  // 8 -> ??
            (1 << 28),  // 9 -> ??
            (1 << 29),  // 10 -> ??
            (1 << 30),  // 11 -> ??
            (1 << 31),  // 12 -> ??
            // We're out of room...
            0xFFFFFFFF,  // 13 -> ??
            0xFFFFFFFF,  // 14 -> ??
            0xFFFFFFFF,  // 15 -> ??
            0xFFFFFFFF,  // 16 -> ??
        };
        boolean[] has_keys = joystickDevice.hasKeys(keys);
        for (int i = 0; i < keys.length; ++i) {
            if (has_keys[i]) {
                button_mask |= masks[i];
            }
        }
        return button_mask;
    }

    void setLED(int device_id, int red, int green, int blue) {
        if (Build.VERSION.SDK_INT < 31 /* Android 12.0 (S) */) {
            return;
        }
        SDLJoystick joystick = getJoystick(device_id);
        if (joystick == null || joystick.lights.isEmpty()) {
            return;
        }
        LightsRequest.Builder lightsRequest = new LightsRequest.Builder();
        LightState lightState = new LightState.Builder().setColor(Color.rgb(red, green, blue)).build();
        for (Light light : joystick.lights) {
            if (light.hasRgbControl()) {
                lightsRequest.addLight(light, lightState);
            }
        }
        joystick.lightsSession.requestLights(lightsRequest.build());
    }

    void setSensorsEnabled(int device_id, boolean enabled) {
        if (Build.VERSION.SDK_INT < 31 /* Android 12.0 (S) */) {
            return;
        }
        SDLJoystick joystick = getJoystick(device_id);
        if (joystick == null || joystick.sensorManager == null) {
            return;
        }
        joystick.sensorsRequested = enabled;
        updateSensors(device_id);
    }

    private void updateSensors(final int device_id) {
        postWhenInputDevicesSettle(new Runnable() {
            @Override
            public void run() {
                SDLJoystick joystick = getJoystick(device_id);
                if (joystick == null || joystick.sensorsEnabled == joystick.sensorsRequested) {
                    return;
                }
                joystick.sensorsEnabled = joystick.sensorsRequested;

                if (joystick.sensorsEnabled) {
                    if (joystick.accelerometerSensor != null) {
                        SDLSensorManager.registerListener(joystick.sensorManager, joystick.sensorListener, joystick.accelerometerSensor, SensorManager.SENSOR_DELAY_GAME);
                    }
                    if (joystick.gyroscopeSensor != null) {
                        if (joystick.accelerometerSensor != null) {
                            // Enabling a sensor can change the input device on some devices, and if that change
                            // is delivered while we're registering another sensor, InputDeviceSensorManager
                            // deadlocks (its sensor lock and the InputManagerGlobal device lock are taken in
                            // opposite orders). Register the gyroscope separately, once input devices settle.
                            mHandler.postDelayed(new Runnable() {
                                @Override
                                public void run() {
                                    postWhenInputDevicesSettle(new Runnable() {
                                        @Override
                                        public void run() {
                                            registerGyroscope(device_id);
                                        }
                                    });
                                }
                            }, INPUT_DEVICE_SETTLE_TIME_MS);
                        } else {
                            registerGyroscope(device_id);
                        }
                    }
                } else {
                    if (joystick.accelerometerSensor != null) {
                        SDLSensorManager.unregisterListener(joystick.sensorManager, joystick.sensorListener, joystick.accelerometerSensor);
                    }
                    if (joystick.gyroscopeSensor != null && joystick.gyroscopeRegistered) {
                        SDLSensorManager.unregisterListener(joystick.sensorManager, joystick.sensorListener, joystick.gyroscopeSensor);
                        joystick.gyroscopeRegistered = false;
                    }
                }
            }
        });
    }

    private void registerGyroscope(int device_id) {
        SDLJoystick joystick = getJoystick(device_id);
        if (joystick == null || !joystick.sensorsEnabled || joystick.gyroscopeRegistered) {
            // The sensors were disabled or the joystick was removed in the meantime
            return;
        }
        SDLSensorManager.registerListener(joystick.sensorManager, joystick.sensorListener, joystick.gyroscopeSensor, SensorManager.SENSOR_DELAY_GAME);
        joystick.gyroscopeRegistered = true;
    }
}

class SDLHapticHandler_API31 extends SDLHapticHandler {
    @Override
    void run(int device_id, float intensity, int length) {
        SDLHaptic haptic = getHaptic(device_id);
        if (haptic != null) {
            vibrate(haptic.vib, intensity, length);
        }
    }

    @Override
    void rumble(int device_id, float low_frequency_intensity, float high_frequency_intensity, int length) {
        InputDevice device = InputDevice.getDevice(device_id);
        if (device == null) {
            return;
        }

        if (Build.VERSION.SDK_INT < 31 /* Android 12.0 (S) */) {
            /* Silence 'lint' warning */
            return;
        }

        VibratorManager manager = device.getVibratorManager();
        int[] vibrators = manager.getVibratorIds();
        if (vibrators.length >= 2) {
            vibrate(manager.getVibrator(vibrators[0]), low_frequency_intensity, length);
            vibrate(manager.getVibrator(vibrators[1]), high_frequency_intensity, length);
        } else if (vibrators.length == 1) {
            float intensity = (low_frequency_intensity * 0.6f) + (high_frequency_intensity * 0.4f);
            vibrate(manager.getVibrator(vibrators[0]), intensity, length);
        }
    }

    private void vibrate(Vibrator vibrator, float intensity, int length) {

        if (Build.VERSION.SDK_INT < 31 /* Android 12.0 (S) */) {
            /* Silence 'lint' warning */
            return;
        }

        if (intensity == 0.0f) {
            vibrator.cancel();
            return;
        }

        int value = Math.round(intensity * 255);
        if (value > 255) {
            value = 255;
        }
        if (value < 1) {
            vibrator.cancel();
            return;
        }
        try {
            vibrator.vibrate(VibrationEffect.createOneShot(length, value));
        }
        catch (Exception e) {
            // Fall back to the generic method, which uses DEFAULT_AMPLITUDE, but works even if
            // something went horribly wrong with the Android 8.0 APIs.
            vibrator.vibrate(length);
        }
    }
}

class SDLHapticHandler_API26 extends SDLHapticHandler {
    @Override
    void run(int device_id, float intensity, int length) {

        if (Build.VERSION.SDK_INT < 26 /* Android 8.0 (O) */) {
            /* Silence 'lint' warning */
            return;
        }

        SDLHaptic haptic = getHaptic(device_id);
        if (haptic != null) {
            if (intensity == 0.0f) {
                stop(device_id);
                return;
            }

            int vibeValue = Math.round(intensity * 255);

            if (vibeValue > 255) {
                vibeValue = 255;
            }
            if (vibeValue < 1) {
                stop(device_id);
                return;
            }
            try {
                haptic.vib.vibrate(VibrationEffect.createOneShot(length, vibeValue));
            }
            catch (Exception e) {
                // Fall back to the generic method, which uses DEFAULT_AMPLITUDE, but works even if
                // something went horribly wrong with the Android 8.0 APIs.
                haptic.vib.vibrate(length);
            }
        }
    }
}

class SDLHapticHandler {

    static class SDLHaptic {
        int device_id;
        String name;
        Vibrator vib;
    }

    private final ArrayList<SDLHaptic> mHaptics;

    SDLHapticHandler() {
        mHaptics = new ArrayList<SDLHaptic>();
    }

    void run(int device_id, float intensity, int length) {
        SDLHaptic haptic = getHaptic(device_id);
        if (haptic != null) {
            haptic.vib.vibrate(length);
        }
    }

    void rumble(int device_id, float low_frequency_intensity, float high_frequency_intensity, int length) {
        // Not supported in older APIs
    }

    void stop(int device_id) {
        SDLHaptic haptic = getHaptic(device_id);
        if (haptic != null) {
            haptic.vib.cancel();
        }
    }

    synchronized void detectHapticDevices() {

        final int deviceId_VIBRATOR_SERVICE = 999999;
        boolean hasVibratorService = false;

        /* Check VIBRATOR_SERVICE */
        Vibrator vib = (Vibrator) SDL.getContext().getSystemService(Context.VIBRATOR_SERVICE);
        if (vib != null) {
            hasVibratorService = vib.hasVibrator();

            if (hasVibratorService) {
                SDLHaptic haptic = getHaptic(deviceId_VIBRATOR_SERVICE);
                if (haptic == null) {
                    haptic = new SDLHaptic();
                    haptic.device_id = deviceId_VIBRATOR_SERVICE;
                    haptic.name = "VIBRATOR_SERVICE";
                    haptic.vib = vib;
                    mHaptics.add(haptic);
                    SDLControllerManager.nativeAddHaptic(haptic.device_id, haptic.name);
                }
            }
        }

        /* Check removed devices */
        ArrayList<Integer> removedDevices = null;
        for (SDLHaptic haptic : mHaptics) {
            int device_id = haptic.device_id;
            if (device_id != deviceId_VIBRATOR_SERVICE || !hasVibratorService) {
                if (removedDevices == null) {
                    removedDevices = new ArrayList<Integer>();
                }
                removedDevices.add(device_id);
            }  // else: don't remove the vibrator if it is still present
        }

        if (removedDevices != null) {
            for (int device_id : removedDevices) {
                SDLControllerManager.nativeRemoveHaptic(device_id);
                for (int i = 0; i < mHaptics.size(); i++) {
                    if (mHaptics.get(i).device_id == device_id) {
                        mHaptics.remove(i);
                        break;
                    }
                }
            }
        }
    }

    synchronized protected SDLHaptic getHaptic(int device_id) {
        for (SDLHaptic haptic : mHaptics) {
            if (haptic.device_id == device_id) {
                return haptic;
            }
        }
        return null;
    }
}

class SDLGenericMotionListener_API14 implements View.OnGenericMotionListener {
    protected static final int SDL_PEN_DEVICE_TYPE_UNKNOWN = 0;
    protected static final int SDL_PEN_DEVICE_TYPE_DIRECT = 1;
    protected static final int SDL_PEN_DEVICE_TYPE_INDIRECT = 2;

    // Generic Motion (mouse hover, joystick...) events go here
    @Override
    public boolean onGenericMotion(View v, MotionEvent event) {
        if (event.getSource() == InputDevice.SOURCE_JOYSTICK)
            return SDLControllerManager.handleJoystickMotionEvent(event);

        float x, y;
        int action = event.getActionMasked();
        int pointerCount = event.getPointerCount();
        boolean consumed = false;

        for (int i = 0; i < pointerCount; i++) {
            int toolType = event.getToolType(i);

            if (toolType == MotionEvent.TOOL_TYPE_MOUSE) {
                int buttonState = event.getButtonState();
                boolean isRelative = checkRelativeEvent(event);

                if (Build.VERSION.SDK_INT >= 26 /* Android 8.0 (O) */ && isRelative) {
                    // We'll be using the onCapturedPointer event handler instead, so
                    // just bounce.
                    return false;
                }

                switch (action) {
                    case MotionEvent.ACTION_SCROLL:
                        x = event.getAxisValue(MotionEvent.AXIS_HSCROLL, i);
                        y = event.getAxisValue(MotionEvent.AXIS_VSCROLL, i);
                        SDLActivity.onNativeMouse(buttonState, action, x, y, false);
                        consumed = true;
                        break;

                    case MotionEvent.ACTION_HOVER_MOVE:     // Absolute mode mouse movement
                    case MotionEvent.ACTION_MOVE:           // Relative mode mouse movement
                    case MotionEvent.ACTION_BUTTON_PRESS:
                    case MotionEvent.ACTION_BUTTON_RELEASE:
                    case MotionEvent.ACTION_CANCEL:         // Mouse drag ended (e.g. button released)
                    case MotionEvent.ACTION_HOVER_ENTER:
                    case MotionEvent.ACTION_HOVER_EXIT:
                        x = getEventX(event, i);
                        y = getEventY(event, i);

                        SDLActivity.onNativeMouse(buttonState, action, x, y, isRelative);
                        consumed = true;
                        break;

                    default:
                        break;
                }
            } else if (toolType == MotionEvent.TOOL_TYPE_STYLUS || toolType == MotionEvent.TOOL_TYPE_ERASER) {
                switch (action) {
                    case MotionEvent.ACTION_HOVER_ENTER:
                    case MotionEvent.ACTION_HOVER_MOVE:
                    case MotionEvent.ACTION_HOVER_EXIT:
                        x = event.getX(i);
                        y = event.getY(i);
                        float p = event.getPressure(i);
                        if (p > 1.0f) {
                            // may be larger than 1.0f on some devices
                            // see the documentation of getPressure(i)
                            p = 1.0f;
                        }

                        // BUTTON_STYLUS_PRIMARY is 2^5, so shift by 4, and apply SDL_PEN_INPUT_DOWN/SDL_PEN_INPUT_ERASER_TIP
                        int buttons = (event.getButtonState() >> 4) | (1 << (toolType == MotionEvent.TOOL_TYPE_STYLUS ? 0 : 30));
                        if ((event.getButtonState() & MotionEvent.BUTTON_TERTIARY) != 0) {
                            buttons |= 0x08;
                        }

                        SDLActivity.onNativePen(event.getPointerId(i), getPenDeviceType(event.getDevice()), buttons, action, x, y, p);
                        consumed = true;
                        break;
                }
            }
        }

        return consumed;
    }

    boolean supportsRelativeMouse() {
        return false;
    }

    boolean inRelativeMode() {
        return false;
    }

    boolean setRelativeMouseEnabled(boolean enabled) {
        return false;
    }

    void reclaimRelativeMouseModeIfNeeded() {

    }

    boolean checkRelativeEvent(MotionEvent event) {
        return inRelativeMode();
    }

    float getEventX(MotionEvent event, int pointerIndex) {
        return event.getX(pointerIndex);
    }

    float getEventY(MotionEvent event, int pointerIndex) {
        return event.getY(pointerIndex);
    }

    int getPenDeviceType(InputDevice penDevice) {
        return SDL_PEN_DEVICE_TYPE_UNKNOWN;
    }
}

class SDLGenericMotionListener_API24 extends SDLGenericMotionListener_API14 {
    // Generic Motion (mouse hover, joystick...) events go here

    private boolean mRelativeModeEnabled;

    @Override
    boolean supportsRelativeMouse() {
        return true;
    }

    @Override
    boolean inRelativeMode() {
        return mRelativeModeEnabled;
    }

    @Override
    boolean setRelativeMouseEnabled(boolean enabled) {
        mRelativeModeEnabled = enabled;
        return true;
    }

    @Override
    float getEventX(MotionEvent event, int pointerIndex) {
        if (Build.VERSION.SDK_INT < 24 /* Android 7.0 (N) */) {
            /* Silence 'lint' warning */
            return 0;
        }

        if (mRelativeModeEnabled && event.getToolType(pointerIndex) == MotionEvent.TOOL_TYPE_MOUSE) {
            return event.getAxisValue(MotionEvent.AXIS_RELATIVE_X, pointerIndex);
        } else {
            return event.getX(pointerIndex);
        }
    }

    @Override
    float getEventY(MotionEvent event, int pointerIndex) {
        if (Build.VERSION.SDK_INT < 24 /* Android 7.0 (N) */) {
            /* Silence 'lint' warning */
            return 0;
        }

        if (mRelativeModeEnabled && event.getToolType(pointerIndex) == MotionEvent.TOOL_TYPE_MOUSE) {
            return event.getAxisValue(MotionEvent.AXIS_RELATIVE_Y, pointerIndex);
        } else {
            return event.getY(pointerIndex);
        }
    }
}

@SuppressLint("NewApi") // prevent lint Error: Class requires API level 26 (current min is 21): android.view.View.OnCapturedPointerListener [NewApi]
class SDLGenericMotionListener_API26 extends SDLGenericMotionListener_API24 implements View.OnCapturedPointerListener {
    // Generic Motion (mouse hover, joystick...) events go here
    private boolean mRelativeModeEnabled;

    @Override
    boolean supportsRelativeMouse() {
        return (!SDLActivity.isDeXMode() || Build.VERSION.SDK_INT >= 27 /* Android 8.1 (O_MR1) */);
    }

    @Override
    boolean inRelativeMode() {
        return mRelativeModeEnabled;
    }

    @Override
    public boolean onCapturedPointer(View view, MotionEvent event) {

        // Captured Pointer events are *always* relative
        float x ,y;
        int buttonState = event.getButtonState();
        int action = event.getActionMasked();

        if (action == MotionEvent.ACTION_SCROLL) {
            x = event.getAxisValue(MotionEvent.AXIS_HSCROLL);
            y = event.getAxisValue(MotionEvent.AXIS_VSCROLL);
        } else {
            x = event.getX();
            y = event.getY();
        }

        SDLActivity.onNativeMouse(buttonState, action, x, y, true);
        return true;
    }

    @Override
    boolean setRelativeMouseEnabled(boolean enabled) {

        if (Build.VERSION.SDK_INT < 26 /* Android 8.0 (O) */) {
            /* Silence 'lint' warning */
            return false;
        }

        if (!SDLActivity.isDeXMode() || Build.VERSION.SDK_INT >= 27 /* Android 8.1 (O_MR1) */) {
            View contentView = SDLActivity.getContentView();
            if (contentView != null) {
                if (enabled) {
                    contentView.requestPointerCapture();
                } else {
                    contentView.releasePointerCapture();
                }
            }
            mRelativeModeEnabled = enabled;
            return true;
        } else {
            return false;
        }
    }

    @Override
    void reclaimRelativeMouseModeIfNeeded() {

        if (Build.VERSION.SDK_INT < 26 /* Android 8.0 (O) */) {
            /* Silence 'lint' warning */
            return;
        }

        if (mRelativeModeEnabled && !SDLActivity.isDeXMode()) {
            View contentView = SDLActivity.getContentView();
            if (contentView != null) {
                contentView.requestPointerCapture();
            }
        }
    }

    @Override
    boolean checkRelativeEvent(MotionEvent event) {
        if (Build.VERSION.SDK_INT < 26 /* Android 8.0 (O) */) {
            /* Silence 'lint' warning */
            return false;
        }
        return event.getSource() == InputDevice.SOURCE_MOUSE_RELATIVE;
    }

    @Override
    float getEventX(MotionEvent event, int pointerIndex) {
        // Relative mouse in capture mode will only have relative for X/Y
        return event.getX(pointerIndex);
    }

    @Override
    float getEventY(MotionEvent event, int pointerIndex) {
        // Relative mouse in capture mode will only have relative for X/Y
        return event.getY(pointerIndex);
    }
}

@SuppressLint("NewApi") // prevent lint Error: Call requires API level 29 (current min is 21): android.view.InputDevice#isExternal [NewApi]
class SDLGenericMotionListener_API29 extends SDLGenericMotionListener_API26 {
    @Override
    int getPenDeviceType(InputDevice penDevice)
    {
        if (penDevice == null) {
            return SDL_PEN_DEVICE_TYPE_UNKNOWN;
        }

        return penDevice.isExternal() ? SDL_PEN_DEVICE_TYPE_INDIRECT : SDL_PEN_DEVICE_TYPE_DIRECT;
    }
}

class SDLJoySensorListener implements SensorEventListener {
    int device_id;

    public SDLJoySensorListener(int device_id) {
        this.device_id = device_id;
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    @Override
    public void onSensorChanged(SensorEvent event) {
        SDLControllerManager.onNativeJoySensor(device_id, event.sensor.getType(), event.timestamp, event.values[0], event.values[1], event.values[2]);
    }
}
