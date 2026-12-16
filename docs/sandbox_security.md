# FORGE Isolated Execution Worker (`forge-execd`) Security Model

## Architecture & Process Separation

- **`forge_app` (Desktop UI)** never executes untrusted user programs in-process. It delegates execution requests through `WorkerExecutionService` (`src/execution/WorkerExecutionService.hpp`).
- **`forge-execd` (`src/execd/main.cpp`)** is a standalone worker binary spawned per job and connected **exclusively over a local `AF_UNIX` `socketpair`** (`--ipc-fd`). It never binds a TCP/UDP port and cannot be exposed to the public internet.
- **Controlled Environment**: `forge-execd` creates a `0700` per-job scratch directory, mounts the workspace read-only at `/workspace`, strips host environment variables (`--clearenv`), and cleans up the scratch directory, cgroup scope, and all descriptors when the job ends.

## Isolation Mechanisms & Privileges

- **Least Privilege**: Runs as the unprivileged user with `PR_SET_NO_NEW_PRIVS` (preventing SUID/SGID escalation) and no `HOME`, `DISPLAY`, `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`, or `SSH_AUTH_SOCK`.
- **Linux Namespaces (`bubblewrap`)**: `--unshare-all` (user, PID, network, IPC, UTS, cgroup), `--die-with-parent`, `--new-session`, read-only `/usr`/`/lib`/`/lib64`/`/bin`, private `/proc`, `/dev`, and `/tmp`.
- **Syscall Filtering (`libseccomp`)**: Compiled into an inheritable `memfd_create` BPF program passed via `bwrap --seccomp <fd>`, returning `EPERM` for `ptrace`, `process_vm_readv`/`writev`, `mount`/`umount2`/`pivot_root`, `bpf`, `kexec_load`, kernel module syscalls, `perf_event_open`, `userfaultfd`, `keyctl`/`add_key`/`request_key`, `unshare`, `setns`, and `clone(CLONE_NEWUSER)`.
- **Resource Limits & Output Flood Guard**:
  - `setrlimit`: `RLIMIT_CORE=0`, `RLIMIT_CPU`, `RLIMIT_FSIZE`, `RLIMIT_NOFILE`, `RLIMIT_AS`.
  - **cgroups v2 (`CgroupScope`)**: When a writable cgroup v2 subtree is available (or configured via `FORGE_CGROUP_ROOT`), enforces `memory.max`, `pids.max`, and `cpu.max` per job and removes the cgroup directory on exit.
  - **Wall-clock timeout & output flood cap**: Kills the entire process group on timeout, cancellation, or when total output exceeds `maxTotalOutputBytes`.

## Kernel Requirements

- Linux kernel with unprivileged user/PID/mount/network namespaces (`bubblewrap >= 0.11`).
- `seccomp-bpf` (`libseccomp`) and `memfd_create`.
- Optional: delegated cgroups v2 controllers (`memory`, `pids`, `cpu`).

## Limitations

- **Shared Kernel**: Sandboxed jobs share the host/WSL 2 Linux kernel; this does not defend against zero-day kernel vulnerabilities (unlike a hardware VM).
- **WSL 2 cgroups v2**: Without systemd user-slice cgroup delegation, `/sys/fs/cgroup` is not writable by unprivileged users, so `CgroupScope` is skipped unless `requireCgroups=true` is requested (in which case it fails closed).
- **`RLIMIT_NPROC` is per-UID**: Linux counts `RLIMIT_NPROC` across all processes of the host UID; per-job process limits require cgroups v2 `pids.max`.

## Fail-Closed Failure Behavior

- If `forge-execd` is missing, `WorkerExecutionService::startExecution()` fails immediately (`refusing unrestricted execution`).
- If `bwrap` is missing, `seccomp` BPF creation fails, or `requireCgroups=true` cannot create/write the cgroup scope, `forge-execd` **fails closed** and never falls back to unrestricted execution.
