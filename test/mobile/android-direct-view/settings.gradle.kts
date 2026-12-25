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
rootProject.name = "WebFrontAndroidDirectView"
include(":app")
