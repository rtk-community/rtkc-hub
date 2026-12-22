// Android Gradle 9 compile Kotlin lui-même (« built-in Kotlin ») : plus de greffon
// org.jetbrains.kotlin.android ici ; sa version (2.4.21) est fixée dans ../build.gradle.kts.
plugins {
    id("com.android.application")
}

android {
    namespace = "fr.rtkc.rover"
    compileSdk = 35

    defaultConfig {
        applicationId = "fr.rtkc.rover"
        minSdk = 24
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"
    }

    // Clé de débogage fixe, gardée dans le dépôt (android/app/debug.keystore, mots de passe
    // « android » comme la clé de débogage d'Android Studio) : chaque APK de la CI s'installe
    // par-dessus le précédent, réglages gardés. Elle ne signe que les versions d'essai ; une
    // version publiée (F-Droid) sera signée à part.
    signingConfigs {
        getByName("debug") {
            storeFile = file("debug.keystore")
            storePassword = "android"
            keyAlias = "androiddebugkey"
            keyPassword = "android"
        }
    }

    buildTypes {
        debug {
            signingConfig = signingConfigs.getByName("debug")
        }
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    // librover_android.so (cœur Rust) : construite par cargo-ndk dans src/main/jniLibs/<abi>/.
    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }

    lint {
        abortOnError = false
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
    // org.json réel pour les essais sur la JVM (celui d'android.jar n'y est qu'une coquille).
    testImplementation("org.json:json:20261213")
}
