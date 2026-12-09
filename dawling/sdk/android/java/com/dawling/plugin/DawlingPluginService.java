// DAWLing plugin format: the plugin app's side on Android. DAWLing binds this service (it answers the
// action com.dawling.plugin.INSTRUMENT) and hands it each instance's shared memory through its binder;
// the native side (dpl_android.cpp, dpl_server.cpp) runs the instance. A plugin app declares this
// service in its manifest with its meta-data (see the template); it has no code of its own here.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
package com.dawling.plugin;

import android.app.Service;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;

public class DawlingPluginService extends Service {
    public static final String ACTION = "com.dawling.plugin.INSTRUMENT";
    public static final String DESCRIPTOR = "com.dawling.plugin.IPlugin";
    /** data: the interface token, the shared memory's file descriptor; reply: the instance's id (-1: refused) */
    public static final int TX_CONNECT = IBinder.FIRST_CALL_TRANSACTION;
    /** reply: the plugin's info JSON */
    public static final int TX_INFO = IBinder.FIRST_CALL_TRANSACTION + 1;

    private static boolean loaded;

    @Override
    public void onCreate() {
        super.onCreate();
        loadLibrary();
        // the plugin's own folder (dpl::dataDir()): this app's private files, which its own screens can
        // write too (a plugin's import, say)
        try {
            nativeSetDataDir(getFilesDir().getAbsolutePath());
        } catch (UnsatisfiedLinkError ignored) {
            // (a plugin built with an SDK from before dataDir)
        }
    }

    /** The plugin's native library: the meta-data com.dawling.plugin.library (default "dawlingplugin"). */
    private void loadLibrary() {
        if (loaded) return;
        String lib = "dawlingplugin";
        try {
            ServiceInfo si = getPackageManager().getServiceInfo(new ComponentName(this, getClass()), PackageManager.GET_META_DATA);
            if (si.metaData != null && si.metaData.getString("com.dawling.plugin.library") != null)
                lib = si.metaData.getString("com.dawling.plugin.library");
        } catch (Exception ignored) {
        }
        System.loadLibrary(lib);
        loaded = true;
    }

    private final Binder binder = new Binder() {
        @Override
        protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
            if (code == TX_CONNECT) {
                data.enforceInterface(DESCRIPTOR);
                ParcelFileDescriptor pfd = data.readFileDescriptor();
                int id = -1;
                if (pfd != null) id = nativeAttach(pfd.detachFd());   // (the native side owns it now)
                if (reply != null) reply.writeInt(id);
                return true;
            }
            if (code == TX_INFO) {
                data.enforceInterface(DESCRIPTOR);
                if (reply != null) reply.writeString(nativeInfo());
                return true;
            }
            return super.onTransact(code, data, reply, flags);
        }
    };

    @Override
    public IBinder onBind(Intent intent) {
        return binder;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        // DAWLing let go (or its process ended): every instance ends
        nativeShutdownAll();
        return false;
    }

    @Override
    public void onDestroy() {
        nativeShutdownAll();
        super.onDestroy();
    }

    private static native int nativeAttach(int fd);
    private static native String nativeInfo();
    private static native void nativeShutdownAll();
    private static native void nativeSetDataDir(String dir);
}
