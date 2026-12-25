# The native frontend looks WebFrontView up by name (JNI: GetMethodID, RegisterNatives): shrinking or renaming any of it breaks show().
-keep class org.webfront.android.WebFrontView { *; }
-keep class org.webfront.android.WebFrontHost { *; }
# The same for the scene of a native engine (AndroidSurface.hpp).
-keep class org.webfront.android.WebFrontScene { *; }
