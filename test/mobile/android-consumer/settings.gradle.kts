// A minimal Android application built from the published AAR of WebFront, outside the repository (docs/DISTRIBUTION.md, ADR-033,
// test/mobile/RunAndroidConsumer.sh): it sees a Maven repository, nothing else of the repository.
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
rootProject.name = "WebFrontAndroidConsumer"
include(":app")
