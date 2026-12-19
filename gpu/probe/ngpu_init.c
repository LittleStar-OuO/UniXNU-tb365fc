// Init launcher for the NativeMali bring-up: run the Vulkan probe as a child,
// then become launchd in this process (PID 1). If the probe cannot be exec'd,
// a shell prints the directory listing and the direct run's error to the
// console (the screen) before launchd starts. A timeout keeps a hung probe
// from holding launchd back.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROBE "/private/var/ngpu/bin/mali-vk-probe"

static void toConsole(const char *text) {
    (void)!write(1, text, strlen(text));
    (void)!write(2, text, strlen(text));
}

int main(void) {
    // diag741 diagnostic A/B: create the marker that makes the Metal plug-in skip host import (copy surfaces
    // instead), so a boot can tell whether host import broke the two-plane YCbCr wallpaper that rendered at
    // diag658 with copies. Runs before launchd, so it exists before backboardd loads the plug-in. Harmless
    // otherwise (the plug-in only reads it). /private/var/ngpu may be a read-only addon union mount, so try
    // several writable locations and log which one took.
    {
        const char *paths[] = {
            "/private/var/ngpu/debug/no-host-import",
            "/var/tmp/ngpu-no-host-import",
            "/tmp/ngpu-no-host-import",
        };
        char line[160];
        for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++) {
            char dir[128];
            snprintf(dir, sizeof dir, "%s", paths[i]);
            char *slash = strrchr(dir, '/');
            if (slash) { *slash = 0; (void)mkdir(dir, 0755); }
            const int fd = open(paths[i], O_CREAT | O_WRONLY, 0644);
            const int err = errno;
            if (fd >= 0) close(fd);
            const int n = snprintf(line, sizeof line, "ngpu-init: marker %s -> %s (errno=%d)\n",
                                   paths[i], fd >= 0 ? "OK" : "FAIL", fd >= 0 ? 0 : err);
            if (n > 0) toConsole(line);
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        execl(PROBE, "mali-vk-probe", (char *)0);
        const int error = errno;
        char line[160];
        const int n = snprintf(line, sizeof line, "ngpu-init: exec %s failed errno=%d\n", PROBE, error);
        if (n > 0) {
            toConsole(line);
        }
        execl("/bin/sh", "sh", "-c",
            "echo '--- ngpu-init debug ---' >/dev/console; "
            "ls -l /private/var/ngpu/bin >/dev/console 2>&1; "
            "/private/var/ngpu/bin/mali-vk-probe >/dev/console 2>&1; "
            "echo probe-rc=$? >/dev/console",
            (char *)0);
        _exit(127);
    }
    int status = -1;
    for (int seconds = 0; pid > 0 && seconds < 60; seconds++) {
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            break;
        }
        sleep(1);
    }
    char line[96];
    const int n = snprintf(line, sizeof line, "ngpu-init: pid=%d status=%d\n", (int)pid, status);
    if (n > 0) {
        toConsole(line);
    }
    execl("/sbin/launchd", "launchd", (char *)0);
    return 1;
}
