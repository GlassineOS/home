// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The seccomp allowlist of a widget run. Everything not listed kills the process.
 * The run may only: read from fds it was given, write and send/receive on its socket,
 * close fds, manage memory (never executable), read clocks and exit.
 */
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

#include "sandbox.h"

#if defined(__x86_64__)
#define ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define ARCH AUDIT_ARCH_AARCH64
#elif defined(__arm__) && defined(__ARM_EABI__)
#define ARCH AUDIT_ARCH_ARM
#else
#error "add this architecture's AUDIT_ARCH to seccomp.c"
#endif

#define LOAD_NR BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr))
#define ALLOW BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define KILL BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS)
/* if nr == n: allow, else fall through */
#define SYS_ALLOW(n) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (n), 0, 1), ALLOW
/* if nr == n: allow unless args[2] (mmap's prot) asks for PROT_EXEC, then kill; else fall through */
#define SYS_NO_EXEC(n) \
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (n), 0, 4), \
	BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[2])), \
	BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1), \
	KILL, \
	ALLOW
/* if nr == n: allow only when args[0] == fd (both halves), else kill */
#define SYS_ON_FD(n, fd) \
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (n), 0, 6), \
	BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])), \
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)(fd), 0, 3), \
	BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]) + 4), \
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 1), \
	ALLOW, \
	KILL

bool seccomp_install(int sock)
{
	struct sock_filter f[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0),
		KILL,
		LOAD_NR,
#ifdef __x86_64__
		/* the x32 ABI shares the arch value */
		BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),
		KILL,
#endif
		SYS_ALLOW(__NR_read),
		SYS_ALLOW(__NR_close),
		/* no executable memory: mprotect isn't allowed at all, mremap keeps a mapping's protection */
#ifdef __arm__
		SYS_NO_EXEC(__NR_mmap2), /* its prot is the same argument; EABI has no other mmap */
#else
		SYS_NO_EXEC(__NR_mmap),
#endif
		SYS_ALLOW(__NR_munmap),
		SYS_ALLOW(__NR_mremap),
		SYS_ALLOW(__NR_brk),
		SYS_ALLOW(__NR_madvise),
		SYS_ALLOW(__NR_futex),
#ifdef __arm__
		/* 64-bit times have calls of their own; the C library tries them first and falls back */
		SYS_ALLOW(__NR_futex_time64),
		SYS_ALLOW(__NR_clock_gettime64),
		SYS_ALLOW(263), /* clock_gettime with 32-bit times: the C libraries name it differently */
		SYS_ALLOW(__NR_sigreturn),
#else
		SYS_ALLOW(__NR_clock_gettime),
#endif
		SYS_ALLOW(__NR_exit),
		SYS_ALLOW(__NR_exit_group),
		SYS_ALLOW(__NR_rt_sigreturn),
		SYS_ON_FD(__NR_write, sock),
		LOAD_NR,
		SYS_ON_FD(__NR_sendmsg, sock),
		LOAD_NR,
		SYS_ON_FD(__NR_recvmsg, sock),
		KILL,
	};
	struct sock_fprog prog = { .len = sizeof f / sizeof f[0], .filter = f };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
		return false;
	return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) == 0;
}

/* the calls a confined program never gets (see sandbox.h); everything else is for Landlock and the limits */
static const long CONFINED_DENY[] = {
	__NR_socket, __NR_socketpair, __NR_connect, __NR_bind, __NR_listen, __NR_accept, __NR_accept4,
	__NR_sendto, __NR_sendmsg, __NR_sendmmsg,
#ifdef __NR_send
	__NR_send,
#endif
	__NR_ptrace, __NR_process_vm_readv, __NR_process_vm_writev, __NR_mount, __NR_umount2, __NR_pivot_root,
	__NR_chroot, __NR_setns, __NR_unshare, __NR_keyctl, __NR_add_key, __NR_request_key, __NR_bpf,
	__NR_perf_event_open, __NR_userfaultfd, __NR_kexec_load, __NR_init_module, __NR_finit_module,
	__NR_delete_module, __NR_reboot, __NR_swapon, __NR_swapoff,
#ifdef __NR_io_uring_setup
	__NR_io_uring_setup, __NR_io_uring_enter, __NR_io_uring_register,
#endif
#ifdef __NR_open_tree
	__NR_open_tree, __NR_move_mount, __NR_fsopen, __NR_fsmount, __NR_fspick, __NR_mount_setattr,
#endif
};

bool seccomp_install_confined(void)
{
	enum { N = sizeof CONFINED_DENY / sizeof CONFINED_DENY[0] };
	struct sock_filter f[8 + 2 * N];
	int k = 0;
	f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
	f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCH, 1, 0);
	f[k++] = (struct sock_filter)KILL;
	f[k++] = (struct sock_filter)LOAD_NR;
#ifdef __x86_64__
	f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1);
	f[k++] = (struct sock_filter)KILL;
#endif
	for (int i = 0; i < (int)N; i++) {
		f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)CONFINED_DENY[i], 0, 1);
		f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
	}
	f[k++] = (struct sock_filter)ALLOW;
	struct sock_fprog prog = { .len = (unsigned short)k, .filter = f };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
		return false;
	return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog) == 0;
}
