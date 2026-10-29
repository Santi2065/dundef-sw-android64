# Java side of the port

`com/trendy/ddapp/Gamepad.java` (controllers) and `Graphics.java` (resolution and frame-rate
settings) are compiled to smali and committed under `patches/smali/com/trendy/ddapp/`, so
`build.py` users don't need a Java compiler. After editing them, regenerate the smali
(Linux/macOS, Android SDK installed):

```bash
SDK=~/Android/Sdk; W=$(mktemp -d)
javac -source 8 -target 8 -cp "$SDK/platforms/android-35/android.jar" -d "$W" \
  stub/com/trendy/ddapp/ddapp.java com/trendy/ddapp/Gamepad.java com/trendy/ddapp/Graphics.java
rm "$W"/com/trendy/ddapp/ddapp.class                # the stub stays out of the APK
"$SDK/build-tools/35.0.0/d8" --min-api 24 --output "$W" "$W"/com/trendy/ddapp/*.class
(cd "$W" && zip -q g.apk classes.dex)          # apktool disassembles a dex wrapped as an APK
java -jar ../../tools/apktool_2.12.1.jar d -q -f -r -o "$W/out" "$W/g.apk"
cp "$W"/out/smali/com/trendy/ddapp/*.smali ../../patches/smali/com/trendy/ddapp/
```

`stub/` only declares the members of the game's `ddapp` class that `Gamepad` calls, so it compiles.
