// DAWLing plugin format: the Android service's native methods (DawlingPluginService.java). Linked
// into the plugin's library by DawlingPlugin.cmake.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#include <jni.h>

#include <string>

#include "dpl_server.h"

namespace dpl { void setDataDir(const std::string& dir); }

extern "C" {

JNIEXPORT jint JNICALL Java_com_dawling_plugin_DawlingPluginService_nativeAttach(JNIEnv*, jclass, jint fd) {
    return (jint)dpl_server::attach((int)fd, dawling_plugin_entry());
}

JNIEXPORT jstring JNICALL Java_com_dawling_plugin_DawlingPluginService_nativeInfo(JNIEnv* env, jclass) {
    const dpl_entry* e = dawling_plugin_entry();
    return env->NewStringUTF(e && e->info_json ? e->info_json() : "{}");
}

// the app's private files folder (getFilesDir()): the plugin's dataDir()
JNIEXPORT void JNICALL Java_com_dawling_plugin_DawlingPluginService_nativeSetDataDir(JNIEnv* env, jclass, jstring dir) {
    if (!dir) return;
    const char* c = env->GetStringUTFChars(dir, nullptr);
    if (c) { dpl::setDataDir(c); env->ReleaseStringUTFChars(dir, c); }
}

JNIEXPORT void JNICALL Java_com_dawling_plugin_DawlingPluginService_nativeShutdownAll(JNIEnv*, jclass) {
    dpl_server::shutdownAll();
}

} // extern "C"
