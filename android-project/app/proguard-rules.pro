# Add project specific ProGuard rules here.
# You can change the rules that are applied by changing the proguardFiles
# directive in build.gradle.
#
# For more details, see
#   https://developer.android.com/build/shrink-code

# Add any project specific keep options here:

# If your project uses WebView with JS, uncomment the following
# and specify the fully qualified class name to the JavaScript interface
# class:
#-keepclassmembers class fqcn.of.javascript.interface.for.webview {
#   public *;
#}

-keep,allowoptimization class org.libsdl.app.SDLActivity$SAFDocument {
    java.lang.String getUri();
}

-keepclassmembers class org.libsdl.app.SDLActivity$SAFDocument {
    public final boolean isDirectory;
    public long lastModified;
    public long size;
}

-keep,includedescriptorclasses,allowoptimization class org.libsdl.app.SDLActivity {
    java.lang.String nativeGetHint(java.lang.String); # Java-side doesn't use this, so it gets minified, but C-side still tries to register it
    java.lang.String clipboardGetText();
    boolean clipboardHasText();
    void clipboardSetText(java.lang.String);
    int createCustomCursor(int[], int, int, int, int);
    void destroyCustomCursor(int);
    android.app.Activity getContext();
    java.lang.String getDeviceFormFactor();
    boolean getManifestEnvironmentVariables();
    android.view.Surface getNativeSurface();
    void initTouch();
    boolean isAndroidTV();
    boolean isChromebook();
    boolean isDeXMode();
    boolean isGooglePlayOnPC();
    boolean isTablet();
    void manualBackButton();
    int messageboxShowMessageBox(int, java.lang.String, java.lang.String, int[], int[], java.lang.String[], int[]);
    void minimizeWindow();
    boolean openURL(java.lang.String);
    void requestPermission(java.lang.String, int);
    boolean showToast(java.lang.String, int, int, int, int);
    boolean sendMessage(int, int);
    boolean setActivityTitle(java.lang.String);
    void setBackButtonTrapEnabled(boolean);
    boolean setCustomCursor(int);
    void setDesiredHDRHeadroom(float);
    void setOrientation(int, int, boolean, java.lang.String);
    boolean setRelativeMouseEnabled(boolean);
    boolean setSystemCursor(int);
    void setWindowStyle(boolean);
    boolean shouldMinimizeOnFocusLoss();
    boolean showTextInput(int, int, int, int, int);
    boolean supportsRelativeMouse();
    java.lang.String[] getSAFDocumentChildrenNames(java.lang.String);
    org.libsdl.app.SDLActivity$SAFDocument getSAFDocument(java.lang.String);
    int openFileDescriptor(java.lang.String, java.lang.String, boolean);
    boolean showFileDialog(java.lang.String[], boolean, int, java.lang.String, int);
    java.lang.String getPreferredLocales();
    java.lang.String formatLocale(java.util.Locale);
    # Keep initial values accessed by name from native code
    public static int mAndroid_SurfaceWidth;
    public static int mAndroid_SurfaceHeight;
    public static int mAndroid_DeviceWidth;
    public static int mAndroid_DeviceHeight;
    public static float mAndroid_ScreenDensity;
    public static float mAndroid_ScreenRate;
    public static float mInit_ScreenHeadroom;
    public static int mInit_CurrentRotation;
    public static int mInit_NaturalOrientation;
    public static boolean mInit_DarkModeEnabled;
}

-keep,includedescriptorclasses,allowoptimization class org.libsdl.app.HIDDeviceManager {
    void closeDevice(int);
    boolean initialize(boolean, boolean);
    boolean openDevice(int);
    boolean readReport(int, byte[], boolean);
    int writeReport(int, byte[], boolean);
}

-keep,includedescriptorclasses,allowoptimization class org.libsdl.app.SDLAudioManager {
    void registerAudioDeviceCallback();
    void unregisterAudioDeviceCallback();
    void audioSetThreadPriority(boolean, int);
}

-keep,includedescriptorclasses,allowoptimization class org.libsdl.app.SDLControllerManager {
    void joystickSetSensorsEnabled(int, boolean);
    void detectDevices();
    void joystickSetLED(int, int, int, int);
    void detectHapticDevices();
    void hapticRun(int, float, int);
    void hapticRumble(int, float, float, int);
    void hapticStop(int);
    void joystickSendPowerInfo(int);
}
