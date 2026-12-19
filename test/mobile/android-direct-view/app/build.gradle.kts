plugins {
    id("com.android.application")
}

android {
    namespace = "org.webfront.directview"
    compileSdk = 35
    ndkVersion = "30.0.14904198"

    defaultConfig {
        applicationId = "org.webfront.directview"
        minSdk = 28
        targetSdk = 35
        versionCode = 1
        versionName = "1.0"
        ndk { abiFilters += (providers.gradleProperty("consumerAbis").orNull ?: "x86_64,arm64-v8a").split(",") }
    }
    buildFeatures {
        prefab = true  // the headers of WebFront come from the AAR, as a Prefab package
    }
    buildTypes {
        debug { isDebuggable = true }  // run-as reads the result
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
