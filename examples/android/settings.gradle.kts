// The Android examples of WebFront, built from the published AAR as any application of yours would be (docs/ANDROID.md):
//   gradle -PwebfrontRepository=<maven directory of the AAR> -PwebfrontVersion=<its version> :hello:assembleDebug
// test/mobile/RunAndroidExamples.sh builds the AAR, publishes it to a Maven directory and runs Hello World on an emulator.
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
                    url = uri(providers.gradleProperty("webfrontRepository").orNull ?: throw GradleException("pass -PwebfrontRepository=<maven directory of the AAR>"))
                }
            }
            filter { includeGroup("org.webfront") }
        }
    }
}
rootProject.name = "WebFrontAndroidExamples"
include(":hello")
// The Game of Life exists only when the interface it embeds is given: -PlifeAssets=<the LifeUI.hpp that wf embed generated> (README walkthrough).
if (providers.gradleProperty("lifeAssets").isPresent) {
    include(":life")
}
