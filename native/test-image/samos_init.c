/*
 * SAMOS test guest init (original implementation, GPL-3.0).
 *
 * Statically linked skeleton userspace that stands in for the full Android 16 /
 * One UI 9.0 guest image in v0.1-beta. Built with -static so it runs directly
 * inside the guest-runner container with no dynamic-linker translation.
 */
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>

int main(void) {
    struct utsname u;
    memset(&u, 0, sizeof(u));
    if (uname(&u) != 0) {
        strcpy(u.sysname, "unknown");
    }
    printf("SAMOS guest init: userspace starting\n");
    printf("SAMOS guest: sysname=%s machine=%s kernel=%s\n", u.sysname, u.machine, u.release);
    printf("SAMOS-GUEST-BOOT-OK\n");
    fflush(stdout);
    return 0;
}
