package com.jpvapps.jmt_engine

import io.flutter.embedding.engine.plugins.FlutterPlugin

/**
 * Loads the native engine through System.loadLibrary so that JNI_OnLoad runs and
 * hands the Java VM to FFmpeg (av_jni_set_java_vm). Without it the MediaCodec
 * hardware decoders and encoders cannot be used. All other calls go through
 * dart:ffi; this plugin has no method channel.
 */
class JmtEnginePlugin : FlutterPlugin {
    companion object {
        @Volatile
        var loaded = false
            private set

        @JvmStatic
        fun ensureLoaded() {
            if (loaded) return
            synchronized(this) {
                if (!loaded) {
                    System.loadLibrary("jmt_engine")
                    loaded = true
                }
            }
        }
    }

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        ensureLoaded()
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {}
}
