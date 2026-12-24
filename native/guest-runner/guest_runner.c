/*
 * SAMOS guest-runner (original implementation, GPL-3.0).
 *
 * An original ptrace-based path-translating container ("mini-proot"): it forks a
 * child, traces its syscalls and rewrites absolute path arguments so they resolve
 * inside the guest rootfs, then executes the guest init binary. No code is taken
 * from proot, iDroid, Ridroid, QEMU or any other project.
 *
 * aarch64 only (primary target: Xiaomi Pad 6, Snapdragon 870).
 */
#ifndef RUNNER_STANDALONE
#include <jni.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/uio.h>
#include <linux/ptrace.h>
#include <linux/elf.h>
#include <asm/ptrace.h>
#ifdef __x86_64__
#include <sys/user.h>
#endif

#ifndef NT_PRSTATUS
#define NT_PRSTATUS 1
#endif

/*
 * aarch64 syscall numbers (primary target). x86_64 numbers are provided so
 * the same container can be built and verified on a Linux x86_64 host
 * (WSL) against an x86_64 guest build; the aarch64 path is unchanged.
 */
#ifdef __aarch64__
#define SC_FACCESSAT    48
#define SC_OPENAT       56
#define SC_READLINKAT   78
#define SC_NEWFSTATAT   79
#define SC_EXECVE       221
#define SC_STATX        291
#define SC_FACCESSAT2   439
typedef struct user_pt_regs guest_regs;
#define G_NR(r)   ((long)(r)->regs[8])
#define G_SP(r)   ((r)->sp)
#define G_ARG(r, i) ((r)->regs[i])
#define G_SET_ARG(r, i, v) ((r)->regs[i] = (v))
#else
#define SC_FACCESSAT    269
#define SC_OPENAT       257
#define SC_READLINKAT   267
#define SC_NEWFSTATAT   262
#define SC_EXECVE       59
#define SC_STATX        332
#define SC_FACCESSAT2   439
typedef struct user_regs_struct guest_regs;
#define G_NR(r)   ((long)(r)->orig_rax)
#define G_SP(r)   ((r)->rsp)
static unsigned long *g_argp(guest_regs *r, int i) {
    switch (i) {
        case 0: return &r->rdi;
        case 1: return &r->rsi;
        case 2: return &r->rdx;
        case 3: return &r->r10;
        case 4: return &r->r8;
        default: return &r->r9;
    }
}
#define G_ARG(r, i) (*g_argp(r, i))
#define G_SET_ARG(r, i, v) (*g_argp(r, i) = (v))
#endif

static char g_rootfs[1024];

static int get_regs(pid_t pid, guest_regs *r) {
    struct iovec iov;
    iov.iov_base = r;
    iov.iov_len = sizeof(*r);
    return ptrace(PTRACE_GETREGSET, pid, (void *)(unsigned long)NT_PRSTATUS, &iov) < 0 ? -1 : 0;
}

static int set_regs(pid_t pid, guest_regs *r) {
    struct iovec iov;
    iov.iov_base = r;
    iov.iov_len = sizeof(*r);
    return ptrace(PTRACE_SETREGSET, pid, (void *)(unsigned long)NT_PRSTATUS, &iov) < 0 ? -1 : 0;
}

static long read_word(pid_t pid, unsigned long addr) {
    errno = 0;
    return ptrace(PTRACE_PEEKDATA, pid, (void *)addr, NULL);
}

static int read_child_string(pid_t pid, unsigned long addr, char *buf, size_t max) {
    size_t off = 0;
    if (addr == 0) return -1;
    while (off + sizeof(long) < max) {
        long word = read_word(pid, addr + off);
        if (errno != 0) return -1;
        memcpy(buf + off, &word, sizeof(word));
        for (size_t i = 0; i < sizeof(word); i++) {
            if (buf[off + i] == '\0') return 0;
        }
        off += sizeof(word);
    }
    buf[max - 1] = '\0';
    return 0;
}

static int write_child_mem(pid_t pid, unsigned long addr, const char *data, size_t len) {
    size_t off = 0;
    char buf[sizeof(long)];
    long word;
    while (off < len) {
        size_t chunk = (len - off) < sizeof(long) ? (len - off) : sizeof(long);
        memset(buf, 0, sizeof(buf));
        memcpy(buf, data + off, chunk);
        memcpy(&word, buf, sizeof(word));
        if (ptrace(PTRACE_POKEDATA, pid, (void *)(addr + off), (void *)word) < 0) return -1;
        off += sizeof(long);
    }
    return 0;
}

/* Prepends the guest rootfs to an absolute guest path. Returns a malloc'd string. */
static char *translate_path(const char *path) {
    if (path == NULL || path[0] != '/') return NULL;
    size_t rl = strlen(g_rootfs);
    while (rl > 0 && g_rootfs[rl - 1] == '/') rl--;
    size_t pl = strlen(path) + 1;
    char *out = (char *)malloc(rl + pl + 1);
    if (out == NULL) return NULL;
    if (rl > 0) memcpy(out, g_rootfs, rl);
    memcpy(out + rl, path, pl);
    return out;
}

struct patch_state {
    int valid;
    int is_execve;
    int arg_index;
    unsigned long saved_sp;
    unsigned long saved_arg;
};

/* Rewrites the path argument of path-taking syscalls onto spare child stack space. */
static void patch_path_syscall(pid_t pid, guest_regs *r, struct patch_state *p) {
    long nr = G_NR(r);
    int idx;
    switch (nr) {
        case SC_OPENAT:
        case SC_FACCESSAT:
        case SC_FACCESSAT2:
        case SC_NEWFSTATAT:
        case SC_READLINKAT:
        case SC_STATX:
            idx = 1;
            break;
        case SC_EXECVE:
            idx = 0;
            break;
        default:
            return;
    }
    unsigned long path_addr = G_ARG(r, idx);
    char tmp[1024];
    if (read_child_string(pid, path_addr, tmp, sizeof(tmp)) != 0) return;
    if (tmp[0] != '/') return;
    char *translated = translate_path(tmp);
    if (translated == NULL) return;
    size_t len = strlen(translated) + 1;
    unsigned long new_sp = (G_SP(r) - (len + 64UL)) & ~0xFUL;
    if (write_child_mem(pid, new_sp, translated, len) != 0) {
        free(translated);
        return;
    }
    p->valid = 1;
    p->is_execve = (nr == SC_EXECVE);
    p->arg_index = idx;
    p->saved_sp = G_SP(r);
    p->saved_arg = path_addr;
    G_SP(r) = new_sp;
    G_SET_ARG(r, idx, new_sp);
    set_regs(pid, r);
    free(translated);
}

static int run_guest(const char *rootfs, const char *init_path, const char *log_path) {
    snprintf(g_rootfs, sizeof(g_rootfs), "%s", rootfs);

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int lf = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lf >= 0) {
            dup2(lf, STDOUT_FILENO);
            dup2(lf, STDERR_FILENO);
            if (lf > STDERR_FILENO) close(lf);
        }
        if (chdir(rootfs) != 0) {
            /* non-fatal: the init binary is addressed with a full host path */
        }
        ptrace(PTRACE_TRACEME, 0, NULL, NULL);
        execl(init_path, init_path, (char *)NULL);
        fprintf(stderr, "samos guest-runner: exec %s failed: %s\n", init_path, strerror(errno));
        _exit(127);
    }

    FILE *lf = fopen(log_path, "a");
    if (lf != NULL) {
        fprintf(lf, "samos guest-runner: container boot, pid=%d\n", (int)pid);
        fprintf(lf, "samos guest-runner: rootfs=%s\n", rootfs);
        fclose(lf);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -2;
    if (!WIFSTOPPED(status)) return -3;

    ptrace(PTRACE_SETOPTIONS, pid, 0,
           (void *)(unsigned long)(PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL));

    int in_syscall = 0;
    int pending_sig = 0;
    struct patch_state patch;
    memset(&patch, 0, sizeof(patch));
    guest_regs regs;
    int result = -4;

    while (1) {
        if (ptrace(PTRACE_SYSCALL, pid, 0,
                   pending_sig ? (void *)(unsigned long)pending_sig : NULL) < 0) {
            break;
        }
        pending_sig = 0;
        if (waitpid(pid, &status, 0) < 0) break;
        if (WIFEXITED(status)) {
            result = WEXITSTATUS(status);
            break;
        }
        if (WIFSIGNALED(status)) {
            result = 128 + WTERMSIG(status);
            break;
        }
        if (!WIFSTOPPED(status)) break;
        int sig = WSTOPSIG(status);
        if (sig == (SIGTRAP | 0x80)) {
            if (get_regs(pid, &regs) != 0) break;
            if (!in_syscall) {
                memset(&patch, 0, sizeof(patch));
                patch_path_syscall(pid, &regs, &patch);
                in_syscall = 1;
            } else {
                if (patch.valid) {
                    long retval = (long)G_ARG(&regs, 0);
                    /* After a successful execve the kernel switched images: the
                     * entry registers captured at syscall-entry belong to the OLD
                     * image, and restoring them would clobber the NEW image's
                     * entry sp/arg. Restore only when staying in the same image. */
                    if (!(patch.is_execve && retval >= 0)) {
                        G_SP(&regs) = patch.saved_sp;
                        G_SET_ARG(&regs, patch.arg_index, patch.saved_arg);
                        set_regs(pid, &regs);
                    }
                    patch.valid = 0;
                }
                in_syscall = 0;
            }
        } else if (sig == SIGTRAP) {
            /* execve() stop: the guest init image is now running */
        } else {
            pending_sig = sig;
        }
    }
    return result;
}

#ifndef RUNNER_STANDALONE
JNIEXPORT jint JNICALL
Java_com_samos_app_GuestRunner_nativeBoot(JNIEnv *env, jclass clazz,
                                          jstring jrootfs, jstring jinit, jstring jlog) {
    (void)clazz;
    const char *rootfs = (*env)->GetStringUTFChars(env, jrootfs, NULL);
    const char *init = (*env)->GetStringUTFChars(env, jinit, NULL);
    const char *log = (*env)->GetStringUTFChars(env, jlog, NULL);
    int rc = run_guest(rootfs, init, log);
    if (rootfs) (*env)->ReleaseStringUTFChars(env, jrootfs, rootfs);
    if (init) (*env)->ReleaseStringUTFChars(env, jinit, init);
    if (log) (*env)->ReleaseStringUTFChars(env, jlog, log);
    return rc;
}

JNIEXPORT jstring JNICALL
Java_com_samos_app_GuestRunner_nativeVersion(JNIEnv *env, jclass clazz) {
    (void)clazz;
    return (*env)->NewStringUTF(env,
        "samos-guest-runner/0.1.1-beta (original ptrace container; no external code)");
}
#endif /* !RUNNER_STANDALONE */

#ifdef RUNNER_STANDALONE
/* Host-side test entry point (not compiled into the APK): boots a rootfs. */
int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <rootfs> <init-abs-path> <log-path>\n", argv[0]);
        return 2;
    }
    int rc = run_guest(argv[1], argv[2], argv[3]);
    printf("samos guest-runner: guest exited rc=%d\n", rc);
    return rc;
}
#endif
