#pragma once

#include "core/timecode.hpp"
#include "live/live_session.hpp"
#include "live/local_channel.hpp"

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace live_test {

using vidchopper::live::Json;

[[nodiscard]] inline auto own_process_id() -> std::string {
#ifdef _WIN32
    return std::to_string(_getpid());
#else
    return std::to_string(::getpid());
#endif
}

// A VidChopper window without a screen: the shipped connection, rules and document, and an export that only pretends.
// Everything the window does happens on one thread, as in the app.
class ScriptedWindow final : private vidchopper::live::EditorPort {
public:
    explicit ScriptedWindow(std::string video)
        : video_ {std::move(video)}
        , session_ {*this,
              vidchopper::live::SessionOptions {.window_id = own_process_id(), .app_version = "2.0.0", .seed = 11}} {
        history_.open(
            {
                vidchopper::ChapterSegment {.name = "One", .start_ms = 0, .end_ms = 2000},
                vidchopper::ChapterSegment {.name = "Two", .start_ms = 2000, .end_ms = 4000},
                vidchopper::ChapterSegment {.name = "Three", .start_ms = 4000, .end_ms = 6000},
            },
            6000);
        thread_ = std::thread {[this]() { work(); }};
        problem = server_.start(vidchopper::live::ServerHandlers {
            .request =
                [this](const vidchopper::u64 connection, std::string line, const vidchopper::live::Reply& reply) {
                    post([this, connection, line = std::move(line), reply]() {
                        session_.request(
                            connection, line, [reply](std::string answer) { reply.send(std::move(answer)); }, now());
                    });
                },
            .caller_left =
                [this](const vidchopper::u64 connection) {
                    post([this, connection]() { session_.caller_left(connection, now()); });
                },
        });
    }
    ScriptedWindow(const ScriptedWindow&) = delete;
    auto operator=(const ScriptedWindow&) -> ScriptedWindow& = delete;
    ScriptedWindow(ScriptedWindow&&) = delete;
    auto operator=(ScriptedWindow&&) -> ScriptedWindow& = delete;
    ~ScriptedWindow() override {
        server_.stop();
        {
            const auto lock = std::scoped_lock {mutex_};
            closing_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

    // Does something in the window, as the person would, and waits for it.
    auto person(const std::function<void(vidchopper::ChapterHistory&)>& act) -> void {
        run([this, &act]() {
            act(history_);
            session_.changed(now());
        });
    }
    auto rename_first(const std::string& name) -> void {
        person([&name](vidchopper::ChapterHistory& history) {
            auto chapters = history.chapters();
            chapters[0].name = name;
            static_cast<void>(history.edit("Rename", chapters, history.ids(), 0));
        });
    }
    [[nodiscard]] auto chapters() -> std::vector<vidchopper::ChapterSegment> {
        auto result = std::vector<vidchopper::ChapterSegment> {};
        run([this, &result]() { result = history_.chapters(); });
        return result;
    }
    [[nodiscard]] auto unsaved() -> bool {
        auto result = false;
        run([this, &result]() { result = !history_.is_clean(); });
        return result;
    }
    auto stop_agents() -> void {
        run([this]() { session_.stop_agents(now()); });
    }
    [[nodiscard]] auto agent_names() -> std::vector<std::string> {
        auto result = std::vector<std::string> {};
        run([this, &result]() {
            for (const vidchopper::live::AgentPresence& agent : session_.agents(now())) {
                result.push_back(agent.name);
            }
        });
        return result;
    }
    auto finish_export(const std::string& state) -> void {
        run([this, &state]() {
            export_state_ = state;
            ++sequence_;
            session_.changed(now());
        });
    }

    std::string problem;
    bool frames {true};
    std::string output_folder {"/clips"};
    Json last_output;

private:
    [[nodiscard]] static auto now() -> vidchopper::live::LiveSession::Time {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch());
    }
    auto post(std::function<void()> task) -> void {
        {
            const auto lock = std::scoped_lock {mutex_};
            tasks_.push(std::move(task));
        }
        wake_.notify_all();
    }
    auto run(const std::function<void()>& task) -> void {
        auto done = false;
        post([this, &task, &done]() {
            task();
            const auto lock = std::scoped_lock {mutex_};
            done = true;
            finished_.notify_all();
        });
        auto lock = std::unique_lock {mutex_};
        finished_.wait(lock, [&done]() { return done; });
    }
    auto work() -> void {
        while (true) {
            auto task = std::function<void()> {};
            {
                auto lock = std::unique_lock {mutex_};
                wake_.wait_for(lock, std::chrono::milliseconds {20}, [this]() { return closing_ || !tasks_.empty(); });
                if (tasks_.empty()) {
                    if (closing_) {
                        return;
                    }
                } else {
                    task = std::move(tasks_.front());
                    tasks_.pop();
                }
            }
            if (task) {
                task();
            }
            session_.advance(now());
        }
    }

    [[nodiscard]] auto history() const -> const vidchopper::ChapterHistory& override {
        return history_;
    }
    [[nodiscard]] auto has_video() const -> bool override {
        return !video_.empty();
    }
    [[nodiscard]] auto exporting() const -> bool override {
        return export_state_ == "running";
    }
    [[nodiscard]] auto visible() const -> bool override {
        return true;
    }
    [[nodiscard]] auto describe() const -> Json override {
        auto json = Json {{"frames", frames}, {"video", nullptr}};
        if (video_.empty()) {
            return json;
        }
        json["video"] = Json {{"source", video_},
            {"duration", "00:00:06.000"},
            {"duration_ms", 6000},
            {"frame_rate", {{"numerator", 24}, {"denominator", 1}}}};
        json["output"] =
            Json {{"directory", output_folder}, {"container", "source"}, {"audio", "copy"}, {"encoder", "auto"}};
        json["problems"] = Json::array();
        auto clips = Json::array();
        const bool saved = export_state_ == "succeeded";
        for (auto index = size_t {0}; export_run_ > 0 && index < history_.chapters().size(); ++index) {
            const vidchopper::ChapterSegment& chapter = history_.chapters()[index];
            clips.push_back(Json {{"chapter", vidchopper::live::chapter_id_text(history_.ids()[index])},
                {"name", chapter.name},
                {"start", vidchopper::format_millisecond_timecode(chapter.start_ms)},
                {"end", vidchopper::format_millisecond_timecode(chapter.end_ms)},
                {"state",
                    saved                            ? "saved"
                        : export_state_ == "running" ? "waiting"
                                                     : "not_saved"},
                {"path", output_folder + "/" + chapter.name + ".mp4"}});
        }
        json["export"] = Json {{"state", export_state_},
            {"run", export_run_},
            {"directory", output_folder},
            {"percent", saved ? 100 : 0},
            {"message", export_state_ == "failed" ? "The disk is full." : ""},
            {"clips", std::move(clips)},
            {"manifests", saved ? Json::array({output_folder + "/vidchopper-manifest-1.json"}) : Json::array()}};
        return json;
    }
    [[nodiscard]] auto export_sequence() const -> vidchopper::u64 override {
        return sequence_;
    }
    [[nodiscard]] auto apply(const vidchopper::ChapterBatch& batch) -> vidchopper::BatchResult override {
        return history_.apply(batch);
    }
    auto undo(const vidchopper::EditOrigin& origin) -> bool override {
        return history_.undo(origin);
    }
    auto select(const vidchopper::ChapterId id, std::optional<vidchopper::ChapterEdge>) -> void override {
        static_cast<void>(history_.select(static_cast<int>(*history_.index_of(id))));
    }
    auto mark_saved() -> void override {
        history_.set_clean();
    }
    auto open_video(const std::string& path, std::function<void(std::string)> done) -> void override {
        video_ = path;
        history_.open({vidchopper::ChapterSegment {.name = "All", .start_ms = 0, .end_ms = 6000}}, 6000);
        done({});
    }
    [[nodiscard]] auto change_output(const Json& changes) -> std::optional<vidchopper::live::Failure> override {
        last_output = changes;
        output_folder = changes.value("directory", output_folder);
        return std::nullopt;
    }
    [[nodiscard]] auto start_export() -> std::optional<vidchopper::live::Failure> override {
        export_state_ = "running";
        ++export_run_;
        ++sequence_;
        return std::nullopt;
    }
    auto cancel_export() -> void override {
        if (exporting()) {
            export_state_ = "cancelled";
            ++sequence_;
        }
    }
    auto request_paint() -> void override {
        post([this]() { session_.painted(now()); });
    }

    std::string video_;
    std::string export_state_ {"none"};
    vidchopper::u64 export_run_ {0};
    vidchopper::u64 sequence_ {0};
    vidchopper::ChapterHistory history_;
    vidchopper::live::LiveSession session_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable finished_;
    std::queue<std::function<void()>> tasks_;
    bool closing_ {false};
    std::thread thread_;
    vidchopper::live::LocalServer server_;
};

} // namespace live_test
