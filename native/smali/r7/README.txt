Final HKAux bytecode mirror: bottom-tab bridge + expanded Mod-menu touch

HKAux.smali in this directory is the final patched smali file assembled into the
v1.0.3 APK at decoded/smali/com/radit/hkaux/HKAux.smali. It is the official
v1.0.3 HKAux bytecode with the RP Duo touch-bridge changes:

* getTouchX() calls nativeRemapTabTouchX(touchX, touchY), and getTouchY() calls
  nativeRemapTabTouchY(touchX, touchY); both two-argument native methods are
  declared.
* getCleanTapX() calls nativeRemapMenuTapX(cleanTapX, cleanTapY), and
  getCleanTapY() calls nativeRemapMenuTapY(cleanTapX, cleanTapY); both
  two-argument native methods are declared.

The matching JNI implementations are in native/hkgpu.c. Only the values read by
HKDualScreen.PollTouch and the Mod-menu clean tap use these variants.
getT0X/Y and getT1X/Y still call the original single-argument viewport
remappers, so drag scrolling keeps its original path.

The Android settings overlay is rebuilt from
native/java/com/radit/hkaux/RpDuoDisplaySettings.java (javac target 8,
d8 --release --min-api 26) and placed in decoded/smali/com/radit/hkaux/.
UnityPlayerActivity.onCreate already had the install(Activity) injection from
the r5 build. No upstream source file in this archive was modified for r7.
