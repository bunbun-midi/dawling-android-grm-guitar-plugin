// GRM Guitar for DAWLing: the plugin app (made from the DAWLing plugin SDK's android-template).
// Open this folder (dawling/android) in Android Studio and run "app"; DAWLing then lists GRM Guitar
// under PLUG.
pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        mavenCentral()
    }
}
rootProject.name = "GRMGuitarDawling"
include(":app")
