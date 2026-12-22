// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "refused.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sys/stat.h>

#include <dirent.h>
#include <fstream>

#include "control.h"
#include "log.h"

#ifndef WOC_VERSION
#define WOC_VERSION ""
#endif

namespace woc {

namespace {

volatile sig_atomic_t g_stop;
void on_stop(int) { g_stop = 1; }

/* Commands are not taken; each new owner is due the status. */
struct Owner : Control::Handler {
    bool due = false;
    void on_command(const std::map<std::string, std::string> &) override {}
    void on_owner_connected() override { due = true; }
    void on_owner_gone() override {}
};

}  // namespace

std::string refused_status(const std::string &why)
{
    return "{\"ev\":\"status\",\"state\":\"unsupported\",\"target\":\"\",\"page\":\"\",\"reason\":\"Unavailable\","
           "\"refused\":" + json_escape("not supported on this car (" + why + ")") + ",\"guide_disabled\":1}";
}

namespace {

bool is_dir(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string dirname_of(const std::string &path)
{
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : slash == 0 ? "/" : path.substr(0, slash);
}

}  // namespace

int head_unit_generation(const std::string &mainapp21)
{
    /* As cluster-render's generation.cpp tells it: MainApp's folder
     * (oap-mainapp on iDrive 7, oap-mainapp21 on iDrive 8); with both or
     * neither, the running HMI. brandy fork: checking only for
     * oap-mainapp21 took a unit carrying both folders for iDrive 8 and
     * switched its cluster map off. Unknown reads as 7. */
    const std::string lib = dirname_of(mainapp21);
    const bool id7 = is_dir(lib + "/oap-mainapp"), id8 = is_dir(mainapp21);
    if (id7 != id8)
        return id8 ? 8 : 7;
    const std::string proc = dirname_of(dirname_of(lib)) + "/proc";
    DIR *d = opendir(proc.c_str());
    if (!d)
        return 7;
    int g = 7;
    while (struct dirent *e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        std::ifstream f(proc + "/" + e->d_name + "/comm");
        std::string comm;
        std::getline(f, comm);
        if (comm == "HmiMain3D") { g = 7; break; }
        if (comm == "Hmi8") { g = 8; break; }
    }
    closedir(d);
    return g;
}

int serve_refused(const cld::Config &cfg, const std::string &why)
{
    if (cfg.has("log_file"))
        cld::log_to_file(cfg.str("log_file"), cld::log_file_cap(cfg.num("log_file_kb")), "waze-on-cluster", WOC_VERSION);
    log_warn("%s: no capture, no decode, nothing sent to the cluster renderer; the service stays idle", why.c_str());
    const std::string status = refused_status(why);
    write_sibling_file(cfg.str("fifo_path"), "status.json", status);

    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    Owner owner;
    Control control(&owner);
    std::string err;
    if (!control.listen(cfg.str("socket_path"), (unsigned)std::strtoul(cfg.str("socket_mode").c_str(), nullptr, 8),
                        cfg.str("socket_group"), &err)) {
        log_error("%s", err.c_str());
        return 1;
    }
    while (!g_stop) {
        struct pollfd p[2] = {{control.listen_fd(), POLLIN, 0}, {control.owner_fd(), POLLIN, 0}};
        if (poll(p, 2, 1000) < 0 && errno != EINTR)
            break;
        if (control.owner_fd() >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR)))
            control.on_owner_readable();
        if (p[0].revents & POLLIN)
            control.on_listen_readable();
        if (owner.due && control.owner_fd() >= 0) {
            control.send(status);
            owner.due = false;
        }
    }
    log_info("stopped");
    return 0;
}

}  // namespace woc
