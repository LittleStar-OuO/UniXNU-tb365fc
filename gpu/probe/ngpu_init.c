// Init launcher for the NativeMali bring-up: run the Vulkan probe and then
// become launchd in the same process (this is PID 1), so the probe's exit
// status lands in the kernel's exec/exit record without depending on launchd
// job files (the union mount over /System/Library/LaunchDaemons is not what
// iOS 17's launchd reads).
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    pid_t pid = fork();
    if (pid == 0) {
        execl("/private/var/ngpu/bin/mali-vk-probe", "mali-vk-probe", (char *)0);
        _exit(127);
    }
    int status = -1;
    if (pid > 0) {
        waitpid(pid, &status, 0);
    }
    char line[96];
    int n = snprintf(line, sizeof line, "ngpu-init: pid=%d status=%d\n", (int)pid, status);
    if (n > 0) {
        write(1, line, (size_t)n);
        write(2, line, (size_t)n);
    }
    execl("/sbin/launchd", "launchd", (char *)0);
    return 1;
}
