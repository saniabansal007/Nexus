#pragma once

#include <string>

namespace forge::process {

/// Builds a compiled seccomp-bpf filter in an inheritable memfd for `bwrap --seccomp <fd>`.
/// Returns a valid file descriptor (>= 0) on success, or -1 on failure.
[[nodiscard]] int createSeccompBpfFd(std::string& errorOut);

} // namespace forge::process
