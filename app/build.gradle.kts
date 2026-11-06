plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.android)
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "com.ashfall.game"
    compileSdk = 35
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "com.ashfall.game"
        minSdk = 26          // GLES 3.0 + AAudio-era devices; covers every SD6xx phone
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            // arm64 for phones (SD665 is Cortex-A73/A53), x86_64 for the emulator.
            // -Pashfall.onlyAbi=arm64-v8a makes CI compile one ABI, roughly halving the native build.
            val onlyAbi = (findProperty("ashfall.onlyAbi") as String?)?.split(",")?.filter { it.isNotBlank() }
            abiFilters += onlyAbi ?: listOf("arm64-v8a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_static")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            // Debug-signed so the APK installs straight away; swap in a real key for distribution.
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
    buildFeatures {
        compose = true
    }
    androidResources {
        // Startup reads all ~165 MB of packs; storing them uncompressed lets AssetManager read
        // them straight from the APK instead of inflating them on the GL thread.
        noCompress += listOf("pak", "sky")
    }
    packaging {
        jniLibs.useLegacyPackaging = false
    }
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.activity.compose)
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.foundation)
    implementation(libs.androidx.compose.animation)
    testImplementation(libs.junit)
    testImplementation(libs.org.json)  // the unit-test android.jar stubs org.json out
}
