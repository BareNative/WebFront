// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-05
//
// WebFront — components/update
// Role: Replaces an executable with a signed one, keeping the former until the new one is confirmed, with rollback.
// Thread: worker-safe | Alloc: unrestricted
// LLM: optional component outside the core (ADR-010, ADR-028); every state a crash can leave must be handled by recover()

#pragma once

#include "Signature.hpp"

#include <functional>
#include <string>
#include <system_error>
#include <utility>

#if !defined(_WIN32)
    #include <cerrno>

    #include <fcntl.h>
    #include <sys/stat.h>
    #include <unistd.h>
    #if defined(__APPLE__)
        #include <mach-o/dyld.h>
    #endif
#endif

namespace webfront::update {

/// The points of apply() where a test, or a host, may observe the update. An exception thrown there leaves the files as
/// they are, as a power cut would; recover() then repairs them.
enum class Step {
    staged,    ///< the candidate is copied beside the executable, not yet verified
    verified,  ///< the copy has the expected signature
    prepared,  ///< the former executable is kept and the swap is announced
    swapped    ///< the new executable is in place, not yet recorded as pending
};

enum class Recovery {
    none,       ///< nothing to do
    abandoned,  ///< an interrupted update was dropped: the former executable stays
    restored,   ///< the executable was missing and the former one is back
    pending,    ///< the new executable runs and still waits for confirm()
    rolledBack  ///< the new executable was not confirmed in time: the former one is back
};

/// The path of the running executable.
[[nodiscard]] inline std::filesystem::path executablePath() {
#if defined(_WIN32)
    std::wstring buffer(512, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0)
            throw UpdateError(Errc::io, "cannot find the running executable");
        if (length < buffer.size())
            return std::filesystem::path{buffer.substr(0, length)};
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        throw UpdateError(Errc::io, "cannot find the running executable");
    return std::filesystem::canonical(buffer.c_str());
#else
    return std::filesystem::read_symlink("/proc/self/exe");
#endif
}

/**
 * Updates one executable file. Beside `app`, it uses `app.update-new` (the staged candidate), `app.update-old` (the former
 * executable), `app.update-state` and, on Windows, `app.update-failed`.
 *
 *   Updater updater{executablePath()};
 *   updater.recover();                      // at start-up
 *   updater.apply(download, signature, key);  // then restart the application
 *   updater.confirm();                      // in the new version, once it works
 *
 * On Linux and macOS the swap is one atomic rename. Windows swaps with one ReplaceFile call, which also works while the former
 * executable runs and keeps it under its new name; the call is the system's, not an atomic primitive, so recover(), run by
 * whatever starts the application, still restores an executable that a power cut during the call left missing. One updater
 * at a time works on an executable. Fetching the candidate and its signature, version comparison (a signature says who
 * built a file, not that it is newer) and restarting are the application's.
 */
class Updater {
public:
    using Checkpoint = std::function<void(Step)>;

    explicit Updater(std::filesystem::path executableFile, Checkpoint observer = {}) : target(std::move(executableFile)), checkpoint(std::move(observer)) { }

    /// Copies `candidate` beside the executable, verifies the copy and swaps it in. The executable is untouched unless the
    /// signature is right. Throws UpdateError.
    void apply(const std::filesystem::path& candidate, std::span<const std::byte> signature, const PublicKey& key) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(target, error)))
            throw UpdateError(Errc::io, target.string() + " is not a regular file");
        if (readState())
            throw UpdateError(Errc::pending, "an update of " + target.string() + " is pending: confirm(), rollback() or recover() first");
        const auto staged = stagedPath(), backup = backupPath();
        removeFile(staged);
        removeFile(backup);
        removeFile(failedPath());
        copyNew(candidate, staged);
        notify(Step::staged);
        bool valid = false;
        try {
            valid = verifySignature(staged, signature, key);
        } catch (...) {
            removeFile(staged);
            throw;
        }
        if (!valid) {
            removeFile(staged);
            throw UpdateError(Errc::invalidSignature, "the signature of " + candidate.string() + " is not valid");
        }
        notify(Step::verified);
        std::filesystem::permissions(staged, std::filesystem::status(target).permissions(), error);
        if (error)
            abandon("cannot set the permissions of " + staged.string() + ": " + error.message());
#if !defined(_WIN32)
        // A second name for the former executable: the swap then replaces the first one without a moment without it.
        std::filesystem::create_hard_link(target, backup, error);
        if (error) {
            copyNew(target, backup);
            std::filesystem::permissions(backup, std::filesystem::status(target).permissions(), error);
            if (error)
                abandon("cannot keep the former executable: " + error.message());
        }
#endif
        writeState("swapping");
        notify(Step::prepared);
        swapIn(staged);
        notify(Step::swapped);
        writeState("pending 0");
    }

    /// Records that the new executable works: the former one is dropped.
    void confirm() {
        std::error_code error;
        std::filesystem::remove(statePath(), error);
        if (error)
            throw UpdateError(Errc::io, "cannot remove " + statePath().string() + ": " + error.message());
        // On Windows the former executable may still be running: the next update or recovery removes it.
        removeFile(backupPath());
        removeFile(failedPath());
    }

    /// Puts the former executable back; false when none is kept.
    bool rollback() {
        std::error_code error;
        if (!std::filesystem::exists(backupPath(), error))
            return false;
#if defined(_WIN32)
        removeFile(failedPath());
        if (std::filesystem::exists(target, error))
            renameFile(target, failedPath());
        renameFile(backupPath(), target);
        removeFile(failedPath());  // refused while it runs: confirm(), recover() or the next apply() removes it
#else
        renameFile(backupPath(), target);
        syncDirectory();
        removeFile(backupPath());  // rename() keeps both names when they are the same file
#endif
        removeFile(stagedPath());
        removeFile(statePath());
        return true;
    }

    /**
     * Call at start-up: repairs what an interrupted apply() left, and rolls back a new executable that was started
     * `allowedStarts` times without confirm().
     */
    Recovery recover(unsigned allowedStarts = 3) {
        std::error_code error;
        const bool      kept = std::filesystem::exists(backupPath(), error);
        if (!std::filesystem::exists(target, error) && kept) {
            renameFile(backupPath(), target);
            removeFile(stagedPath());
            removeFile(statePath());
            return Recovery::restored;
        }
        const auto state = readState();
        if (!state) {
            removeFile(stagedPath());
            removeFile(backupPath());
            removeFile(failedPath());
            return Recovery::none;
        }
        // A state without a former executable, and no swap left to abandon: rollback() put it back and was interrupted.
        if (!kept && std::filesystem::exists(target, error) && !(*state == "swapping" && std::filesystem::exists(stagedPath(), error))) {
            removeFile(stagedPath());
            removeFile(failedPath());
            removeFile(statePath());
            return Recovery::rolledBack;
        }
        unsigned starts = 0;
        if (state->starts_with("pending ")) {
            for (const char c : state->substr(8))
                if (c >= '0' && c <= '9' && starts < 100000)
                    starts = starts * 10 + static_cast<unsigned>(c - '0');
        } else if (std::filesystem::exists(stagedPath(), error)) {  // the swap did not happen
            removeFile(statePath());
            removeFile(stagedPath());
            removeFile(backupPath());
            return Recovery::abandoned;
        }
        if (starts >= allowedStarts && rollback())
            return Recovery::rolledBack;
        writeState("pending " + std::to_string(starts + 1));
        return Recovery::pending;
    }

    [[nodiscard]] std::filesystem::path stagedPath() const {
        return sibling(".update-new");
    }
    [[nodiscard]] std::filesystem::path backupPath() const {
        return sibling(".update-old");
    }
    [[nodiscard]] std::filesystem::path statePath() const {
        return sibling(".update-state");
    }
    [[nodiscard]] std::filesystem::path failedPath() const {
        return sibling(".update-failed");
    }

private:
    std::filesystem::path target;
    Checkpoint            checkpoint;

    [[nodiscard]] std::filesystem::path sibling(const char* suffix) const {
        auto path = target;
        path     += suffix;
        return path;
    }

    void notify(Step step) const {
        if (checkpoint)
            checkpoint(step);
    }

    static void removeFile(const std::filesystem::path& path) noexcept {
        std::error_code error;
        std::filesystem::remove(path, error);
    }

    [[noreturn]] void abandon(const std::string& reason) {
        removeFile(statePath());
        removeFile(stagedPath());
        removeFile(backupPath());
        throw UpdateError(Errc::io, reason);
    }

    static void renameFile(const std::filesystem::path& from, const std::filesystem::path& to) {
#if defined(_WIN32)
        if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw UpdateError(Errc::io, "cannot rename " + from.string() + " (error " + std::to_string(GetLastError()) + ")");
#else
        std::error_code error;
        std::filesystem::rename(from, to, error);
        if (error)
            throw UpdateError(Errc::io, "cannot rename " + from.string() + ": " + error.message());
#endif
    }

    void swapIn(const std::filesystem::path& staged) {
#if defined(_WIN32)
        // One call: `target` becomes the candidate and the former executable is kept as `backup`, even while it runs.
        if (!ReplaceFileW(target.c_str(), staged.c_str(), backupPath().c_str(), REPLACEFILE_WRITE_THROUGH, nullptr, nullptr)) {
            const DWORD code = GetLastError();
            // The system renamed the former executable but could not put the candidate in its place: put it back.
            std::error_code error;
            if (!std::filesystem::exists(target, error) && std::filesystem::exists(backupPath(), error))
                renameFile(backupPath(), target);
            abandon("cannot replace " + target.string() + " (error " + std::to_string(code) + ")");
        }
#else
        try {
            renameFile(staged, target);
        } catch (const UpdateError& error) {
            abandon(error.what());
        }
        syncDirectory();
#endif
    }

    /// Copies `from` into a file that must not exist, and flushes it to the disk.
    static void copyNew(const std::filesystem::path& from, const std::filesystem::path& to) {
#if defined(_WIN32)
        if (!CopyFileW(from.c_str(), to.c_str(), TRUE))
            throw UpdateError(Errc::io, "cannot copy " + from.string() + " (error " + std::to_string(GetLastError()) + ")");
        // CopyFileW keeps the read-only attribute: clear it to flush, and so that the file can be replaced later.
        SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL);
        const HANDLE file    = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        const bool   flushed = file != INVALID_HANDLE_VALUE && FlushFileBuffers(file);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        if (!flushed) {
            removeFile(to);
            throw UpdateError(Errc::io, "cannot flush " + to.string());
        }
#else
        std::ifstream source(from, std::ios::binary);
        if (!source)
            throw UpdateError(Errc::io, "cannot read " + from.string());
        const int file = ::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
        if (file < 0)
            throw UpdateError(Errc::io, "cannot create " + to.string() + ": " + std::generic_category().message(errno));
        bool              written = true;
        std::vector<char> block(std::size_t{1} << 16);
        while (written && source) {
            source.read(block.data(), static_cast<std::streamsize>(block.size()));
            auto remaining = static_cast<std::size_t>(source.gcount());
            for (const char* data = block.data(); remaining > 0;) {
                const auto count = ::write(file, data, remaining);
                if (count < 0 && errno == EINTR)
                    continue;
                if (count <= 0) {
                    written = false;
                    break;
                }
                data      += count;
                remaining -= static_cast<std::size_t>(count);
            }
        }
        written = written && !source.bad() && ::fsync(file) == 0;
        written = ::close(file) == 0 && written;
        if (!written) {
            removeFile(to);
            throw UpdateError(Errc::io, "cannot write " + to.string());
        }
#endif
    }

#if !defined(_WIN32)
    void syncDirectory() const noexcept {
        const auto parent    = target.parent_path();
        const int  directory = ::open(parent.empty() ? "." : parent.c_str(), O_RDONLY | O_CLOEXEC);
        if (directory >= 0) {
            ::fsync(directory);  // some file systems refuse: the rename is still atomic
            ::close(directory);
        }
    }
#endif

    /// Written aside then renamed, so that a state file is never half written.
    void writeState(const std::string& state) const {
        const auto aside = sibling(".update-state.tmp");
        {
            std::ofstream stream(aside, std::ios::binary | std::ios::trunc);
            stream << state;
            if (!stream.flush())
                throw UpdateError(Errc::io, "cannot write " + aside.string());
        }
#if !defined(_WIN32)
        if (const int file = ::open(aside.c_str(), O_RDONLY | O_CLOEXEC); file >= 0) {
            ::fsync(file);
            ::close(file);
        }
#endif
        renameFile(aside, statePath());
#if !defined(_WIN32)
        syncDirectory();
#endif
    }

    /// Empty only when there is no state file: one that cannot be read must not pass for none, which drops the backup.
    [[nodiscard]] std::optional<std::string> readState() const {
        std::error_code error;
        if (std::filesystem::symlink_status(statePath(), error).type() == std::filesystem::file_type::not_found)
            return std::nullopt;
        std::ifstream stream(statePath(), std::ios::binary);
        std::string   state;
        if (stream)
            std::getline(stream, state);
        if (!stream.is_open() || stream.bad())
            throw UpdateError(Errc::io, "cannot read " + statePath().string());
        return state;
    }
};

}  // namespace webfront::update
