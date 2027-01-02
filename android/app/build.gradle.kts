plugins { id("com.android.application") }

android {
    namespace = "com.galvan.volvisionmods"
    compileSdk = 35
    ndkVersion = "27.3.13750724"
    buildToolsVersion = "35.0.0"
    defaultConfig {
        applicationId = "com.bellwood.volvisionmods"      /* its own app, next to GALVAN */
        minSdk = 29
        targetSdk = 35
        versionCode = 2
        versionName = "0.0.2"
        ndk { abiFilters += "arm64-v8a" }
        val isLazy = System.getenv("WD_LAZY_JIT") != "0"
        buildConfigField("boolean", "LAZY_JIT", isLazy.toString())
    }
    buildFeatures { buildConfig = true }
    packaging {
        jniLibs {
            useLegacyPackaging = true      /* unpacked: a GPU driver can only be opened from a real folder */
            /* Preserve patchelf-patched .dynstr PT_LOAD alignment on prebuilt Turnip;
             * AGP's llvm-strip shifts .dynstr offset and breaks dlopen on Android 15/16. */
            keepDebugSymbols += "**/libvulkan_turnip.so"
        }
    }
    androidResources {
        noCompress += "bin"
    }
    val ks = System.getenv("WD_KEYSTORE")
    signingConfigs {
        if (ks != null) create("own") {
            storeFile = file(ks)
            storePassword = System.getenv("WD_KEYSTORE_PASSWORD")
            keyAlias = System.getenv("WD_KEY_ALIAS")
            keyPassword = System.getenv("WD_KEY_PASSWORD")
        }
    }
    buildTypes {
        getByName("debug") { isDebuggable = true }
        getByName("release") {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName(if (ks != null) "own" else "debug")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
