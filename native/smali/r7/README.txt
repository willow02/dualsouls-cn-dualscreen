r7: HKAux.getTouchX/Y bottom-tab bridge

HKAux.smali in this directory is the exact patched smali file that was assembled
into the r7 APK at decoded/smali/com/radit/hkaux/HKAux.smali. It is the official
v1.0.3 HKAux bytecode with the earlier RP Duo touch-bridge changes plus the r7
change: getTouchX() calls nativeRemapTabTouchX(touchX, touchY), getTouchY()
calls nativeRemapTabTouchY(touchX, touchY), and both two-argument native
methods are declared.

The matching JNI implementations are in native/hkgpu.c. Only the values read by
HKDualScreen.PollTouch use these new variants. getT0X/Y, getT1X/Y and
getCleanTapX/Y still call the original single-argument viewport remappers.

The Android settings overlay is rebuilt from
native/java/com/radit/hkaux/RpDuoDisplaySettings.java (javac target 8,
d8 --release --min-api 26) and placed in decoded/smali/com/radit/hkaux/.
UnityPlayerActivity.onCreate already had the install(Activity) injection from
the r5 build. No upstream source file in this archive was modified for r7.
