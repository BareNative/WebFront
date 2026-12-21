plugins {
    id("com.android.application")
}

android {
    namespace = "org.webfront.examples.life"
    compileSdk = 35
    ndkVersion = "30.0.14904198"

    defaultConfig {
        applicationId = "org.webfront.examples.life"
        minSdk = 28
        targetSdk = 35
        versionCode = 1
        versionName = "1.0"
        // The interface and the application of the walkthrough: the generated header and the sources of the Game of Life.
        externalNativeBuild {
            cmake {
                arguments += listOf("-DWEBFRONT_LIFE_ASSETS=${providers.gradleProperty("lifeAssets").get()}", "-DWEBFRONT_LIFE_SOURCES=${providers.gradleProperty("lifeSources").get()}")
            }
        }
        ndk { abiFilters += (providers.gradleProperty("abis").orNull ?: "x86_64,arm64-v8a").split(",") }
    }
    buildFeatures {
        prefab = true  // the headers of WebFront come from the AAR, as a Prefab package
    }
    buildTypes {
        // The code is shrunk and renamed as a release's is: the rules shipped in the AAR keep what the native side finds by name.
        // A production build: minified, native code optimised and stripped. It is signed with the debug key so that a device or an emulator
        // accepts it when you try it; sign what you distribute with your own key (docs/ANDROID.md).
        release {
            isMinifyEnabled = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            isDebuggable = true
            isMinifyEnabled = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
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
    // The version is that of the headers the AAR was built from (-PwebfrontVersion, one release: ADR-033).
    implementation("org.webfront:webfront:${providers.gradleProperty("webfrontVersion").orNull ?: throw GradleException("pass -PwebfrontVersion=<version of the AAR>")}")
}
