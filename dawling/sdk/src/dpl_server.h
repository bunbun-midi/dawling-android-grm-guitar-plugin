// DAWLing plugin format: the plugin's side of the shared memory. Linked into every plugin (with its
// dawling_plugin_entry()); the Android service (dpl_android.cpp) and the desktop runner
// (dpl_runner.cpp) hand it the memory's file descriptor.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#pragma once

#include "../include/dawling_plugin.h"

namespace dpl_server {

// a new instance on the memory `fd` (the server keeps the descriptor): its audio thread and its control
// thread start. Returns its id (> 0), or -1 if the memory isn't a DAWLing plugin's.
int attach(int fd, const dpl_entry* entry);
// every instance ends (the host is gone, the service is unbound)
void shutdownAll();
// how many instances run
int running();
// wait until none runs (the desktop runner's main)
void waitAll();

} // namespace dpl_server
