import java.io.FileInputStream
import java.util.Properties
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.parcelize")
}

// Release signing comes from keystore.properties in the repository root (git-ignored):
//   storeFile=/absolute/path/to/webcam-release.p12
//   storePassword=... keyAlias=... keyPassword=...
// Without that file, assembleRelease still works and produces an unsigned APK.
val keystorePropertiesFile = rootProject.file("keystore.properties")
val keystoreProperties = Properties().apply {
    if (keystorePropertiesFile.exists()) FileInputStream(keystorePropertiesFile).use { load(it) }
}

// The release workflow stamps the version from the git tag: -PappVersion=X.Y.Z -PappVersionCode=N.
// Local builds use the defaults. versionCode is derived from the tag as major*10000+minor*100+patch.
val appVersionName = providers.gradleProperty("appVersion").getOrElse("0.2.0")
val appVersionCode = providers.gradleProperty("appVersionCode").getOrElse("2").toInt()

android {
    namespace = "dev.leonardo.webcam"
    compileSdk = 35

    defaultConfig {
        applicationId = "dev.leonardo.webcam"
        minSdk = 26
        targetSdk = 35
        versionCode = appVersionCode
        versionName = appVersionName
    }

    signingConfigs {
        if (keystorePropertiesFile.exists()) {
            create("release") {
                storeFile = file(keystoreProperties.getProperty("storeFile"))
                storePassword = keystoreProperties.getProperty("storePassword")
                keyAlias = keystoreProperties.getProperty("keyAlias")
                keyPassword = keystoreProperties.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        release {
            // No shrinking: the app is small and reflection-free; enable only after testing on a real phone.
            signingConfig = signingConfigs.findByName("release")
        }
    }

    buildFeatures {
        viewBinding = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

kotlin {
    compilerOptions {
        jvmTarget.set(JvmTarget.JVM_17)
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
    implementation("androidx.lifecycle:lifecycle-livedata-ktx:2.8.7")
    testImplementation("junit:junit:4.13.2")
}
