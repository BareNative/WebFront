plugins {
    id("com.android.application")
}

android {
    namespace = "org.webfront.spike"
    compileSdk = 35
    ndkVersion = "30.0.14904198"

    defaultConfig {
        applicationId = "org.webfront.spike"
        minSdk = 28
        targetSdk = 35
        versionCode = 1
        versionName = "0.1"
        // -PspikeAbis=x86_64 builds the emulator's ABI only (the default builds both).
        ndk { abiFilters += (providers.gradleProperty("spikeAbis").orNull ?: "x86_64,arm64-v8a").split(",") }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_shared")
            }
        }
    }
    buildTypes {
        release {
            // Signed with the debug key: the spike is installed by adb, never published.
            signingConfig = signingConfigs.getByName("debug")
            isMinifyEnabled = false
            // Debuggable (run-as reads the reports, chrome://inspect works) but optimised: the measures are of a release build.
            isDebuggable = true
        }
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.31.6"
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    implementation("androidx.webkit:webkit:1.18.0")
}
