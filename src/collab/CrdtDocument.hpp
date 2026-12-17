#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct YDoc;
struct Branch;

namespace forge::collab {

/// Thread-safe RAII wrapper over a `y-crdt` (`yrs`) YDoc + YText shared document.
/// Provides deterministic CRDT convergence, incremental binary state-vector diffs,
/// and minimal UTF-8 local edit transactions without leaking C FFI resources.
class CrdtDocument final {
public:
    CrdtDocument();
    explicit CrdtDocument(std::string initialText);
    ~CrdtDocument();

    CrdtDocument(const CrdtDocument&) = delete;
    CrdtDocument& operator=(const CrdtDocument&) = delete;

    [[nodiscard]] std::uint64_t clientId() const noexcept;
    [[nodiscard]] std::string text() const;
    [[nodiscard]] std::uint32_t byteLength() const;

    [[nodiscard]] std::vector<std::uint8_t> stateVector() const;
    [[nodiscard]] std::vector<std::uint8_t> encodeSnapshot() const;
    [[nodiscard]] std::vector<std::uint8_t> encodeDiffSince(
        const std::vector<std::uint8_t>& remoteStateVector) const;

    [[nodiscard]] std::vector<std::uint8_t> insert(std::uint32_t byteIndex,
                                                   const std::string& utf8Text);
    [[nodiscard]] std::vector<std::uint8_t> remove(std::uint32_t byteIndex,
                                                   std::uint32_t byteLength);

    /// Computes a minimal UTF-8 prefix/suffix diff from current text to |newText|,
    /// applies it in a single CRDT write transaction, and returns the binary update.
    [[nodiscard]] std::vector<std::uint8_t> applyLocalTextReplace(const std::string& newText);

    [[nodiscard]] bool applyRemoteUpdate(const std::vector<std::uint8_t>& updateBytes,
                                         std::string& errorOut);

private:
    [[nodiscard]] std::vector<std::uint8_t> encodeDiffSinceLocked(
        const std::vector<std::uint8_t>& remoteStateVector) const;
    [[nodiscard]] std::vector<std::uint8_t> stateVectorLocked() const;
    [[nodiscard]] std::string textLocked() const;

    mutable std::mutex mutex_;
    YDoc* doc_{nullptr};
    Branch* textBranch_{nullptr};
};

} // namespace forge::collab
