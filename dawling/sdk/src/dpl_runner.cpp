// DAWLing plugin format: a plugin as a desktop executable (Linux), for DAWLing's desktop build and its
// tests. The host starts it with the shared memory's descriptor; it ends when its instance does, or
// when the host goes.
//   plugin --info        prints the plugin's info JSON
//   plugin --fd N        serves the instance on the shared memory N
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>

#include <sys/prctl.h>

#include "dpl_server.h"

int main(int argc, char** argv) {
    const dpl_entry* e = dawling_plugin_entry();
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--info")) {
            std::printf("%s\n", e->info_json ? e->info_json() : "{}");
            return 0;
        }
        if (!std::strcmp(argv[i], "--fd") && i + 1 < argc) {
            prctl(PR_SET_PDEATHSIG, SIGTERM);   // (the host gone: so is the plugin)
            const int fd = std::atoi(argv[i + 1]);
            if (dpl_server::attach(fd, e) < 0) { std::fprintf(stderr, "plugin: not a DAWLing plugin's memory\n"); return 2; }
            dpl_server::waitAll();
            return 0;
        }
    }
    std::fprintf(stderr, "usage: %s --info | --fd N\n", argv[0]);
    return 1;
}
