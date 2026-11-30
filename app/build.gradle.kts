plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.worickb.converter"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.worickb.converter"
        minSdk = 28
        targetSdk = 35
        versionCode = 3
        versionName = "2.2"

        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++17", "-Os", "-fvisibility=hidden")
            }
        }
    }

    flavorDimensions += "edition"
    productFlavors {
        create("nonfree") {
            dimension = "edition"
            applicationId = "com.worickb.converter"
            resValue("string", "app_name", "Worick-B. Converter")
            externalNativeBuild {
                cmake {
                    cppFlags += "-DFOSS_BUILD=0"
                }
            }
        }
        create("foss") {
            dimension = "edition"
            applicationId = "com.worickb.converter.foss"
            versionNameSuffix = "-foss"
            resValue("string", "app_name", "Worick-B. Converter FOSS")
            externalNativeBuild {
                cmake {
                    cppFlags += "-DFOSS_BUILD=1"
                }
            }
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }

    signingConfigs {
        create("release") {
            val keystoreFile = file("release.jks")
            if (keystoreFile.exists()) {
                storeFile = keystoreFile
                storePassword = System.getenv("KEYSTORE_PASSWORD")
                keyAlias = System.getenv("KEY_ALIAS")
                keyPassword = System.getenv("KEY_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "${rootDir}/third_party/ShawarmaUI/android/proguard-rules.pro"
            )
            signingConfig = if (file("release.jks").exists()) {
                signingConfigs.getByName("release")
            } else {
                signingConfigs.getByName("debug")
            }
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

    kotlin {
        compilerOptions {
            jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17)
        }
    }

dependencies {
    // 100% ShawarmaUI + NanoVG + OpenGL ES 3.0 (Zero Material3 / Compose)
}
