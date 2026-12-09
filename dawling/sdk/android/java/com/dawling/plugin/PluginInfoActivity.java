// DAWLing plugin format: the plugin app's one screen (its launcher icon): what it is, its license and
// where its source is, and that it plays inside DAWLing Phone. Everything comes from the service's
// meta-data in the manifest.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
package com.dawling.plugin;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.os.Bundle;
import android.text.method.LinkMovementMethod;
import android.text.util.Linkify;
import android.view.Gravity;
import android.widget.ScrollView;
import android.widget.TextView;

public class PluginInfoActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String name = "", vendor = "", license = "", source = "", about = "";
        try {
            Intent q = new Intent(DawlingPluginService.ACTION);
            q.setPackage(getPackageName());
            for (android.content.pm.ResolveInfo r : getPackageManager().queryIntentServices(q, PackageManager.GET_META_DATA)) {
                ServiceInfo si = r.serviceInfo;
                if (si == null || si.metaData == null) continue;
                name = str(si.metaData.getString("com.dawling.plugin.name"));
                vendor = str(si.metaData.getString("com.dawling.plugin.vendor"));
                license = str(si.metaData.getString("com.dawling.plugin.license"));
                source = str(si.metaData.getString("com.dawling.plugin.source"));
                about = str(si.metaData.getString("com.dawling.plugin.about"));
                break;
            }
        } catch (Exception ignored) {
        }
        StringBuilder sb = new StringBuilder();
        sb.append(name.isEmpty() ? "A DAWLing plugin" : name).append("\n");
        if (!vendor.isEmpty()) sb.append(vendor).append("\n");
        sb.append("\nThis app is an instrument for DAWLing Phone. Open DAWLing Phone, pick an instrument, tap PLUG and choose it there.\n");
        if (!about.isEmpty()) sb.append("\n").append(about).append("\n");
        if (!license.isEmpty()) sb.append("\nLicense: ").append(license).append("\n");
        if (!source.isEmpty()) sb.append("Source code: ").append(source).append("\n");
        TextView t = new TextView(this);
        t.setText(sb.toString());
        t.setTextSize(17);
        t.setPadding(48, 96, 48, 48);
        t.setGravity(Gravity.START);
        Linkify.addLinks(t, Linkify.WEB_URLS);
        t.setMovementMethod(LinkMovementMethod.getInstance());
        ScrollView sv = new ScrollView(this);
        sv.addView(t);
        setContentView(sv);
    }

    private static String str(String s) { return s == null ? "" : s; }
}
