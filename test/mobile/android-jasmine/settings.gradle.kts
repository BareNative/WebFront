// The Android application of the shared Jasmine specs, built from the published AAR and the test sources of the repository (test/mobile/RunAndroidJasmine.sh):
// WebFront itself comes from a Maven repository only.
pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositories {
        google()
        mavenCentral()
        // The only place WebFront comes from: a public repository is not asked for it, which would fail the build when it does not answer.
        exclusiveContent {
            forRepository {
                maven {
                    // -PwebfrontRepository=<directory the AAR was published to>
                    url = uri(providers.gradleProperty("webfrontRepository").orNull ?: throw GradleException("pass -PwebfrontRepository=<maven directory>"))
                }
            }
            filter { includeGroup("org.webfront") }
        }
    }
}
rootProject.name = "WebFrontAndroidJasmine"
include(":app")
