// An Android application whose page, resources and bridge go through the WebFront frontend with no socket, built from the published AAR, outside the repository (ADR-017, ADR-033,
// test/mobile/RunAndroidDirectView.sh): it sees a Maven repository, nothing else of the repository.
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
        maven {
            // -PwebfrontRepository=<directory the AAR was published to>
            url = uri(providers.gradleProperty("webfrontRepository").orNull ?: throw GradleException("pass -PwebfrontRepository=<maven directory>"))
        }
    }
}
rootProject.name = "WebFrontAndroidDirectView"
include(":app")
