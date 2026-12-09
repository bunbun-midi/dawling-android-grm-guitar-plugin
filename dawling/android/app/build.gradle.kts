// GRM Guitar for DAWLing: the plugin app. What it says about itself comes from gradle.properties
// (dawlingPlugin.*); its native code is dawling/CMakeLists.txt (the guitar and the SDK's service).
// SPDX-License-Identifier: AGPL-3.0-or-later
plugins {
    id("com.android.application")
}

fun prop(name: String, def: String = ""): String = (project.findProperty("dawlingPlugin.$name") as String?) ?: def
val sdk = file(prop("sdk", "../../sdk")).absolutePath
val cppgrm = (project.findProperty("grm.cppgrm") as String?).orEmpty()

android {
    namespace = "com.dawling.plugin"
    compileSdk = 36
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = prop("appId")
        minSdk = 26
        targetSdk = 36
        versionCode = prop("versionCode", "1").toInt()
        versionName = prop("version", "1.0.0")
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64")
        }
        manifestPlaceholders["pluginId"] = prop("id", prop("appId"))
        manifestPlaceholders["pluginName"] = prop("name")
        manifestPlaceholders["pluginVendor"] = prop("vendor")
        manifestPlaceholders["pluginLicense"] = prop("license")
        manifestPlaceholders["pluginSource"] = prop("source")
        manifestPlaceholders["pluginAbout"] = prop("about")
        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++17", "-O3", "-ffast-math", "-fno-finite-math-only")
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DDAWLING_PLUGIN_SDK=$sdk",
                    "-DGRM_DAWLING_SOURCE=${prop("source")}",
                    "-DCPPGRM_DIR=${if (cppgrm.isEmpty()) "" else file(cppgrm).absolutePath}")
            }
        }
    }
    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")   // (use your own key to publish)
        }
    }
    sourceSets {
        getByName("main") {
            java.srcDirs("$sdk/android/java")   // the service and the info screen
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
    externalNativeBuild {
        cmake {
            path = file("../../CMakeLists.txt")
            version = "3.22.1"
        }
    }
}
