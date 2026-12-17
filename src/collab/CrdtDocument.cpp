#include "collab/CrdtDocument.hpp"

extern "C" {
#include "libyrs.h"
}

#include <algorithm>
#include <cstring>

namespace forge::collab {
namespace {

bool isUtf8Continuation(unsigned char byte) noexcept {
    return (byte & 0xC0u) == 0x80u;
}

} // namespace

CrdtDocument::CrdtDocument()
    : doc_(ydoc_new()),
      textBranch_(ytext(doc_, "content")) {}

CrdtDocument::CrdtDocument(std::string initialText)
    : CrdtDocument() {
    if (!initialText.empty()) {
        (void)insert(0, initialText);
    }
}

CrdtDocument::~CrdtDocument() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_ != nullptr) {
        ydoc_destroy(doc_);
        doc_ = nullptr;
        textBranch_ = nullptr;
    }
}

std::uint64_t CrdtDocument::clientId() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return doc_ ? ydoc_id(doc_) : 0;
}

std::string CrdtDocument::text() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return textLocked();
}

std::string CrdtDocument::textLocked() const {
    if (!doc_ || !textBranch_) {
        return {};
    }
    YTransaction* txn = ydoc_read_transaction(doc_);
    if (!txn) {
        return {};
    }
    char* raw = ytext_string(textBranch_, txn);
    std::string result = raw ? std::string(raw) : std::string{};
    if (raw) {
        ystring_destroy(raw);
    }
    ytransaction_commit(txn);
    return result;
}

std::uint32_t CrdtDocument::byteLength() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!doc_ || !textBranch_) {
        return 0;
    }
    YTransaction* txn = ydoc_read_transaction(doc_);
    if (!txn) {
        return 0;
    }
    const std::uint32_t len = ytext_len(textBranch_, txn);
    ytransaction_commit(txn);
    return len;
}

std::vector<std::uint8_t> CrdtDocument::stateVector() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stateVectorLocked();
}

std::vector<std::uint8_t> CrdtDocument::stateVectorLocked() const {
    if (!doc_) {
        return {};
    }
    YTransaction* txn = ydoc_read_transaction(doc_);
    if (!txn) {
        return {};
    }
    uint32_t len = 0;
    char* raw = ytransaction_state_vector_v1(txn, &len);
    std::vector<std::uint8_t> sv;
    if (raw && len > 0) {
        sv.resize(len);
        std::memcpy(sv.data(), raw, len);
    }
    if (raw) {
        ybinary_destroy(raw, len);
    }
    ytransaction_commit(txn);
    return sv;
}

std::vector<std::uint8_t> CrdtDocument::encodeSnapshot() const {
    return encodeDiffSince({});
}

std::vector<std::uint8_t> CrdtDocument::encodeDiffSince(
    const std::vector<std::uint8_t>& remoteStateVector) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return encodeDiffSinceLocked(remoteStateVector);
}

std::vector<std::uint8_t> CrdtDocument::encodeDiffSinceLocked(
    const std::vector<std::uint8_t>& remoteStateVector) const {
    if (!doc_) {
        return {};
    }
    YTransaction* txn = ydoc_read_transaction(doc_);
    if (!txn) {
        return {};
    }
    uint32_t len = 0;
    const char* svPtr =
        remoteStateVector.empty() ? nullptr : reinterpret_cast<const char*>(remoteStateVector.data());
    const uint32_t svLen = static_cast<uint32_t>(remoteStateVector.size());
    char* raw = ytransaction_state_diff_v1(txn, svPtr, svLen, &len);
    std::vector<std::uint8_t> diff;
    if (raw && len > 0) {
        diff.resize(len);
        std::memcpy(diff.data(), raw, len);
    }
    if (raw) {
        ybinary_destroy(raw, len);
    }
    ytransaction_commit(txn);
    return diff;
}

std::vector<std::uint8_t> CrdtDocument::insert(std::uint32_t byteIndex,
                                               const std::string& utf8Text) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!doc_ || !textBranch_ || utf8Text.empty()) {
        return {};
    }
    const auto svBefore = stateVectorLocked();
    YTransaction* txn = ydoc_write_transaction(doc_, 0, nullptr);
    if (!txn) {
        return {};
    }
    const std::uint32_t curLen = ytext_len(textBranch_, txn);
    const std::uint32_t safeIdx = std::min(byteIndex, curLen);
    ytext_insert(textBranch_, txn, safeIdx, utf8Text.c_str(), nullptr);
    ytransaction_commit(txn);
    return encodeDiffSinceLocked(svBefore);
}

std::vector<std::uint8_t> CrdtDocument::remove(std::uint32_t byteIndex,
                                               std::uint32_t byteLength) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!doc_ || !textBranch_ || byteLength == 0) {
        return {};
    }
    const auto svBefore = stateVectorLocked();
    YTransaction* txn = ydoc_write_transaction(doc_, 0, nullptr);
    if (!txn) {
        return {};
    }
    const std::uint32_t curLen = ytext_len(textBranch_, txn);
    if (byteIndex < curLen) {
        const std::uint32_t safeLen = std::min(byteLength, curLen - byteIndex);
        if (safeLen > 0) {
            ytext_remove_range(textBranch_, txn, byteIndex, safeLen);
        }
    }
    ytransaction_commit(txn);
    return encodeDiffSinceLocked(svBefore);
}

std::vector<std::uint8_t> CrdtDocument::applyLocalTextReplace(const std::string& newText) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!doc_ || !textBranch_) {
        return {};
    }

    const std::string oldText = textLocked();
    if (oldText == newText) {
        return {};
    }

    const std::size_t minLen = std::min(oldText.size(), newText.size());
    std::size_t prefix = 0;
    while (prefix < minLen && oldText[prefix] == newText[prefix]) {
        ++prefix;
    }
    while (prefix > 0 && isUtf8Continuation(static_cast<unsigned char>(oldText[prefix]))) {
        --prefix;
    }

    std::size_t oldSuffix = oldText.size();
    std::size_t newSuffix = newText.size();
    while (oldSuffix > prefix && newSuffix > prefix &&
           oldText[oldSuffix - 1] == newText[newSuffix - 1]) {
        --oldSuffix;
        --newSuffix;
    }
    while (oldSuffix < oldText.size() &&
           isUtf8Continuation(static_cast<unsigned char>(oldText[oldSuffix]))) {
        ++oldSuffix;
        ++newSuffix;
    }

    const auto svBefore = stateVectorLocked();
    YTransaction* txn = ydoc_write_transaction(doc_, 0, nullptr);
    if (!txn) {
        return {};
    }
    if (oldSuffix > prefix) {
        ytext_remove_range(textBranch_, txn, static_cast<uint32_t>(prefix),
                           static_cast<uint32_t>(oldSuffix - prefix));
    }
    if (newSuffix > prefix) {
        const std::string inserted = newText.substr(prefix, newSuffix - prefix);
        ytext_insert(textBranch_, txn, static_cast<uint32_t>(prefix), inserted.c_str(), nullptr);
    }
    ytransaction_commit(txn);
    return encodeDiffSinceLocked(svBefore);
}

bool CrdtDocument::applyRemoteUpdate(const std::vector<std::uint8_t>& updateBytes,
                                     std::string& errorOut) {
    errorOut.clear();
    if (updateBytes.empty()) {
        return true;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!doc_) {
        errorOut = "CRDT document is not initialized.";
        return false;
    }
    YTransaction* txn = ydoc_write_transaction(doc_, 0, nullptr);
    if (!txn) {
        errorOut = "Failed to acquire CRDT write transaction.";
        return false;
    }
    const uint8_t rc = ytransaction_apply(
        txn,
        reinterpret_cast<const char*>(updateBytes.data()),
        static_cast<uint32_t>(updateBytes.size()));
    ytransaction_commit(txn);
    if (rc != 0) {
        errorOut = "Failed to apply CRDT update (error code " + std::to_string(rc) + ").";
        return false;
    }
    return true;
}

} // namespace forge::collab
