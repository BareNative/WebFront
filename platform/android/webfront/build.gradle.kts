import java.util.Properties

plugins {
    id("com.android.library")
    id("maven-publish")
}

// The headers come from an installation of the repository (cmake/packaging/android/WebFrontAndroidPackage.cmake) and the version of the
// package is theirs: the host and the headers are one release (ADR-033, point 7).
val packageDirectory = providers.gradleProperty("webfrontPackage").orNull?.let { file(it) }
    ?: throw GradleException("pass -PwebfrontPackage=<directory written by WebFrontAndroidPackage.cmake> (see build.gradle.kts)")
val headersDirectory = file("$packageDirectory/include")
val webfrontVersion: String = Regex("""version\s*=\s*"([^"]+)"""").find(
    file("$headersDirectory/webfront/WebFront.hpp").readText())?.groupValues?.get(1)
    ?: throw GradleException("$headersDirectory/webfront/WebFront.hpp does not say its version")

android {
    namespace = "org.webfront.android"
    compileSdk = 35
    defaultConfig {
        minSdk = 28  // the floor of the library (ADR-022)
        buildConfigField("String", "WEBFRONT_VERSION", "\"$webfrontVersion\"")
        // The native frontend finds the Java host by name: an application that shrinks or obfuscates keeps it.
        consumerProguardFiles("consumer-rules.pro")
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.31.6"
        }
    }
    ndkVersion = "30.0.14904198"
    buildFeatures {
        buildConfig = true
        prefabPublishing = true
    }
    prefab {
        create("webfront") {
            headers = headersDirectory.path
        }
    }
    sourceSets {
        // The licenses of WebFront, stdnet and stdexec travel with the headers they cover.
        getByName("main").resources.srcDir(file("$packageDirectory/licenses"))
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    publishing {
        singleVariant("release")
    }
}

dependencies {
    // The Java side of the frontend (WebFrontView) uses the WebView's message listener and document-start scripts (ADR-017); the application
    // gets the library through the AAR's metadata.
    api("androidx.webkit:webkit:1.18.0")
}

afterEvaluate {
    publishing {
        publications {
            create<MavenPublication>("release") {
                from(components["release"])
                groupId = "org.webfront"
                artifactId = "webfront"
                version = webfrontVersion
            }
        }
        repositories {
            maven {
                name = "local"
                url = uri(providers.gradleProperty("webfrontRepository").orElse(layout.buildDirectory.dir("repository").get().asFile.path).get())
            }
        }
    }
}
