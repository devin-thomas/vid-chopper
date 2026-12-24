#pragma once

#include "live/live_client.hpp"
#include "mcp/run_registry.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper::mcp {

// Exports that run in an open VidChopper window. The window owns them: they show there, and they go on when this server
// ends. This class follows them and tells them in the same words as the runs of the RunRegistry.
class WindowRuns final {
public:
    // `ffprobe` finds the program that checks the finished clips, or nothing.
    WindowRuns(std::shared_ptr<live::LiveClient> client,
        ProcessExecutor executor,
        std::function<std::optional<Path>()> ffprobe);

    [[nodiscard]] static auto owns(std::string_view run_id) -> bool;

    // Takes note of the export the window has just started. `started` is the window's reply. Returns its first status.
    [[nodiscard]] auto adopt(const live::OpenWindow& window, const live::Json& started) -> RunStatus;

    [[nodiscard]] auto status(std::string_view run_id, std::stop_token stop_token) -> std::optional<RunStatus>;
    // Waits until the export has made real progress, ends, or the time is up.
    [[nodiscard]] auto wait(std::string_view run_id,
        std::chrono::seconds timeout,
        std::stop_token stop_token) -> std::optional<RunStatus>;
    [[nodiscard]] auto result(std::string_view run_id,
        size_t segment_offset,
        size_t segment_limit,
        std::stop_token stop_token) -> std::optional<RunResult>;
    [[nodiscard]] auto cancel(std::string_view run_id, std::stop_token stop_token) -> std::optional<CancelOutcome>;
    [[nodiscard]] auto verification_subject(
        std::string_view run_id, std::stop_token stop_token) -> std::optional<RunVerificationSubject>;
    // Newest first.
    [[nodiscard]] auto list(std::stop_token stop_token) -> std::vector<RunStatus>;

private:
    struct Record {
        live::Endpoint window;
        u64 run {0};
        u64 sequence {0};
        std::chrono::system_clock::time_point started;
        // The newest that is known, with every clip.
        RunResult known;
        bool verified {false};
        bool cancel_requested {false};
    };

    // Takes over what the window says about its export. Without an answer the window has gone.
    static auto update(Record& record, const live::Json* state) -> void;
    [[nodiscard]] auto find(std::string_view run_id) const -> std::optional<Record>;
    auto keep(const Record& record) -> void;
    [[nodiscard]] auto refreshed(std::string_view run_id, std::stop_token stop_token) -> std::optional<Record>;

    std::shared_ptr<live::LiveClient> client_;
    ProcessExecutor executor_;
    std::function<std::optional<Path>()> ffprobe_;
    mutable std::mutex mutex_;
    std::map<std::string, Record, std::less<>> records_;
};

} // namespace vidchopper::mcp
