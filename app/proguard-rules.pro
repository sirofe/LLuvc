# JNI 入口由 native 侧按名字绑定，不能混淆
-keepclasseswithmembernames class * {
    native <methods>;
}

-keep class com.lluvc.app.UvcNative { *; }
-keep class com.lluvc.app.ChannelManager { *; }

# AndroidX / Material
-keep class androidx.** { *; }
-dontwarn androidx.**
