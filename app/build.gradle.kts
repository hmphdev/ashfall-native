plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.android)
    alias(libs.plugins.kotlin.compose)
}

android {
    namespace = "com.ashfall.game"
    compileSdk = 35
    ndkVersion = "27.2.12479018"

    // A separate Android sandbox for players whose installation has a different signing key.
    val woodlandWalk = providers.gradleProperty("ashfall.woodlandWalk").orNull == "true"
    if (woodlandWalk) sourceSets.getByName("main").manifest.srcFile("src/woodland/AndroidManifest.xml")

    defaultConfig {
        // An opt-in, side-by-side art review APK. Never overwrite the player's main install/save.
        val trailPreview = providers.gradleProperty("ashfall.trailPreview").orNull == "true"
        val pinePreview = providers.gradleProperty("ashfall.pinePreview").orNull == "true"
        val rockPreview = providers.gradleProperty("ashfall.rockPreview").orNull == "true"
        val treeLodPreview = providers.gradleProperty("ashfall.treeLodPreview").orNull == "true"
        val understoryPreview = providers.gradleProperty("ashfall.understoryPreview").orNull == "true"
        val vergePreview = providers.gradleProperty("ashfall.vergePreview").orNull == "true"
        val grassPreview = providers.gradleProperty("ashfall.grassPreview").orNull == "true"
        require(listOf(trailPreview, pinePreview, rockPreview, treeLodPreview, understoryPreview, vergePreview, grassPreview, woodlandWalk).count { it } <= 1) { "Select only one art preview" }
        val (idSuffix, label) = when {
            woodlandWalk -> ".woodlandwalk" to "Ashfall Woodland"
            grassPreview -> ".grasspreview" to "Ashfall Fine Grass"
            vergePreview -> ".vergepreview" to "Ashfall Trailside Preview"
            understoryPreview -> ".understorypreview" to "Ashfall Foliage Preview"
            treeLodPreview -> ".treelodpreview" to "Ashfall Tree LOD Preview"
            rockPreview -> ".rockpreview" to "Ashfall Rock Preview"
            pinePreview -> ".pinepreview" to "Ashfall Pine Preview"
            trailPreview -> ".trailpreview" to "Ashfall Trail Preview"
            else -> "" to "@string/app_name"
        }
        applicationId = "com.ashfall.game$idSuffix"
        manifestPlaceholders["ashfallLabel"] = label
        // Ship the reviewed clearing in the normal game. Keep historic A/B preview APKs on their own settings.
        val shipWoodland = idSuffix.isEmpty() || woodlandWalk
        resValue("bool", "woodland_walk_enabled", shipWoodland.toString())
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
                val woodland = if (shipWoodland) "ON" else "OFF"
                arguments += listOf("-DANDROID_STL=c++_static", "-DASH_TRAIL_LIGHT_STUDY=$woodland",
                    "-DASH_WOODLAND_KIT=$woodland", "-DASH_FOREST_BUDGET=$woodland")
            }
        }
    }

    // On Actions, SDK/Gradle can otherwise choose a different debug-key directory.
    // Use the restored CI debug key for both APKs, never generate or check in a signing key here.
    if (providers.environmentVariable("GITHUB_ACTIONS").orNull == "true") {
        val cachedDebugKey = file("${System.getProperty("user.home")}/.android/debug.keystore")
        if (cachedDebugKey.isFile) signingConfigs.getByName("debug").storeFile = cachedDebugKey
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
