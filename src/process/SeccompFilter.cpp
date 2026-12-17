#include "process/SeccompFilter.hpp"

#include <cerrno>
#include <cstring>
#include <linux/sched.h>
#include <seccomp.h>
#include <sys/mman.h>
#include <unistd.h>

namespace forge::process {

namespace {

int createSeccompBpfFdImpl(bool allowPtrace, std::string& errorOut) {
    const int fd = ::memfd_create(allowPtrace ? "forge_debug_seccomp" : "forge_seccomp", 0);
    if (fd < 0) {
        errorOut = std::string("memfd_create failed: ") + std::strerror(errno);
        return -1;
    }

    scmp_filter_ctx ctx = seccomp_init(SCMP_ACT_ALLOW);
    if (ctx == nullptr) {
        ::close(fd);
        errorOut = "seccomp_init failed";
        return -1;
    }

    auto blockSyscall = [&](int syscallNr) {
        return seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), syscallNr, 0) == 0;
    };

    bool rulesOk = true;
    if (!allowPtrace) {
        rulesOk = rulesOk &&
                  blockSyscall(SCMP_SYS(ptrace)) &&
                  blockSyscall(SCMP_SYS(process_vm_readv)) &&
                  blockSyscall(SCMP_SYS(process_vm_writev));
    }

    rulesOk = rulesOk &&
              blockSyscall(SCMP_SYS(mount)) &&
              blockSyscall(SCMP_SYS(umount2)) &&
              blockSyscall(SCMP_SYS(pivot_root)) &&
              blockSyscall(SCMP_SYS(bpf)) &&
              blockSyscall(SCMP_SYS(kexec_load)) &&
              blockSyscall(SCMP_SYS(kexec_file_load)) &&
              blockSyscall(SCMP_SYS(init_module)) &&
              blockSyscall(SCMP_SYS(finit_module)) &&
              blockSyscall(SCMP_SYS(delete_module)) &&
              blockSyscall(SCMP_SYS(perf_event_open)) &&
              blockSyscall(SCMP_SYS(userfaultfd)) &&
              blockSyscall(SCMP_SYS(keyctl)) &&
              blockSyscall(SCMP_SYS(add_key)) &&
              blockSyscall(SCMP_SYS(request_key)) &&
              blockSyscall(SCMP_SYS(unshare)) &&
              blockSyscall(SCMP_SYS(setns)) &&
              seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(clone), 1,
                               SCMP_A0(SCMP_CMP_MASKED_EQ, CLONE_NEWUSER, CLONE_NEWUSER)) == 0;

    if (!rulesOk) {
        seccomp_release(ctx);
        ::close(fd);
        errorOut = "seccomp_rule_add failed";
        return -1;
    }

    if (seccomp_export_bpf(ctx, fd) != 0) {
        seccomp_release(ctx);
        ::close(fd);
        errorOut = "seccomp_export_bpf failed";
        return -1;
    }

    seccomp_release(ctx);
    if (::lseek(fd, 0, SEEK_SET) < 0) {
        ::close(fd);
        errorOut = std::string("lseek failed: ") + std::strerror(errno);
        return -1;
    }
    return fd;
}

} // namespace

int createSeccompBpfFd(std::string& errorOut) {
    return createSeccompBpfFdImpl(false, errorOut);
}

int createDebuggerSeccompBpfFd(std::string& errorOut) {
    return createSeccompBpfFdImpl(true, errorOut);
}

} // namespace forge::process
