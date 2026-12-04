// Builds the JPV Media Toolkit native engine (src/CMakeLists.txt) for every Android ABI and
// packages the FFmpeg shared libraries next to it. Adapted from the JPV Video Editor 1.1.0
// engine plugin (Flutter 3.50 plugin template AGP 9, built-in Kotlin).
//
// FFmpeg location: environment variable JMT_FFMPEG_ANDROID or the Gradle
// property jmtFfmpegAndroid -> folder with one sub-folder per ABI (arm64-v8a,
// armeabi-v7a, x86_64; each with include/ and lib/) and jniLibs/<abi>/*.so.
// scripts/build_ffmpeg_android.sh produces exactly that layout.
group = "com.jpvapps.jmt_engine"
version = "1.0"

buildscript {
    val kotlinVersion = "2.4.20"
    repositories {
        google()
        mavenCentral()
    }
    dependencies {
        classpath("com.android.tools.build:gradle:9.3.1")
        classpath("org.jetbrains.kotlin:kotlin-gradle-plugin:$kotlinVersion")
    }
}

allprojects {
    repositories {
        google()
        mavenCentral()
    }
}

plugins {
    id("com.android.library")
}

val ffmpegDir: String = System.getenv("JMT_FFMPEG_ANDROID") ?: (project.findProperty("jmtFfmpegAndroid") as String? ?: "")
if (ffmpegDir.isEmpty()) {
    throw GradleException("jmt_engine: set JMT_FFMPEG_ANDROID to the FFmpeg build (see BUILD_GUIDE.md, scripts/build_ffmpeg_android.sh)")
}

android {
    namespace = "com.jpvapps.jmt_engine"
    compileSdk = 36
    // NDK r28: 16 KB page-size alignment by default (Android 15+ devices).
    ndkVersion = "28.2.13676358"

    externalNativeBuild {
        cmake {
            path = file("../src/CMakeLists.txt")
        }
    }

    defaultConfig {
        minSdk = 24
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DJMT_BUILD_TESTS=OFF",
                    "-DCMAKE_BUILD_TYPE=Release",
                    "-DJMT_FFMPEG_ANDROID_ROOT=$ffmpegDir",
                )
                cppFlags += "-std=c++17"
            }
        }
        ndk {
            abiFilters += listOf("arm64-v8a", "armeabi-v7a", "x86_64")
        }
    }

    sourceSets {
        getByName("main") {
            java.srcDirs("src/main/kotlin")
            // FFmpeg, OpenH264, libvpx, dav1d, LAME, Opus shared libraries of each ABI
            jniLibs.srcDirs("$ffmpegDir/jniLibs")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

kotlin {
    compilerOptions {
        jvmTarget = org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17
    }
}
