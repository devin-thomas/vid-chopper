#pragma once

#include "core/chapter_history.hpp"
#include "live/live_protocol.hpp"

#include <chrono>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vidchopper::live {

// What the window lets a session do. The window implements it, and so do the tests.
class EditorPort {
public:
    EditorPort() = default;
    EditorPort(const EditorPort&) = delete;
    auto operator=(const EditorPort&) -> EditorPort& = delete;
    EditorPort(EditorPort&&) = delete;
    auto operator=(EditorPort&&) -> EditorPort& = delete;
    virtual ~EditorPort() = default;

    [[nodiscard]] virtual auto history() const -> const ChapterHistory& = 0;
    [[nodiscard]] virtual auto has_video() const -> bool = 0;
    [[nodiscard]] virtual auto exporting() const -> bool = 0;
    // Whether a repaint would reach the screen.
    [[nodiscard]] virtual auto visible() const -> bool = 0;
    // The members `video`, `output`, `export`, `problems` and `frames` of the state.
    [[nodiscard]] virtual auto describe() const -> Json = 0;
    // Goes up whenever the export starts, moves on or ends.
    [[nodiscard]] virtual auto export_sequence() const -> u64 = 0;

    [[nodiscard]] virtual auto apply(const ChapterBatch& batch) -> BatchResult = 0;
    virtual auto undo(const EditOrigin& origin) -> bool = 0;
    virtual auto select(ChapterId id, std::optional<ChapterEdge> edge) -> void = 0;
    virtual auto mark_saved() -> void = 0;
    // `done` gets an empty text, or why the video could not be opened.
    virtual auto open_video(const std::string& path, std::function<void(std::string)> done) -> void = 0;
    // These return what went wrong, or nothing.
    [[nodiscard]] virtual auto change_output(const Json& changes) -> std::optional<Failure> = 0;
    [[nodiscard]] virtual auto start_export() -> std::optional<Failure> = 0;
    virtual auto cancel_export() -> void = 0;
    // Asks for LiveSession::painted() once the newest state is on the screen.
    virtual auto request_paint() -> void = 0;
};

struct AgentPresence {
    std::string id;
    std::string name;
    // Connections that stay open for as long as the agent's program runs.
    int attending {0};
    std::string last_action;
    std::chrono::milliseconds last_seen {0};
};

struct SessionOptions {
    std::string window_id;
    std::string app_version;
    // Makes the revisions of this window different from those of every other one.
    u64 seed {0};
};

// The rules of a shared window: who may change what, in which order, and what each agent is told.
//
// Everything runs on one thread and nothing here waits, reads a clock or starts a thread. Time comes in with each
// call, so the tests can walk through every order of events.
class LiveSession final {
public:
    using Time = std::chrono::milliseconds;
    using ReplyFunction = std::function<void(std::string line)>;

    // How long an edit waits for the person to let go of a cut.
    static constexpr auto maximum_hold = Time {10000};
    // How long an edit waits to be painted before it is reported as not shown.
    static constexpr auto maximum_paint = Time {2000};
    static constexpr auto maximum_wait = Time {30000};
    static constexpr auto maximum_open = Time {120000};
    // An agent without an open connection is shown for this long after its last request.
    static constexpr auto presence_time = Time {15000};
    static constexpr auto maximum_waiting = size_t {64};

    LiveSession(EditorPort& editor, SessionOptions options);

    // What comes in from agents.
    auto request(u64 connection, std::string_view line, ReplyFunction reply, Time now) -> void;
    auto caller_left(u64 connection, Time now) -> void;

    // What happens in the window.
    auto set_person_holding(bool holding, Time now) -> void;
    // The chapters or the export changed, by whoever.
    auto changed(Time now) -> void;
    // The newest state is on the screen.
    auto painted(Time now) -> void;
    auto advance(Time now) -> void;
    [[nodiscard]] auto next_deadline() const -> std::optional<Time>;

    // What the person decides.
    auto stop_agents(Time now) -> void;
    auto allow_agents() -> void;
    [[nodiscard]] auto agents_allowed() const noexcept -> bool;
    auto set_following(bool following) -> void;
    [[nodiscard]] auto following() const noexcept -> bool;

    [[nodiscard]] auto agents(Time now) const -> std::vector<AgentPresence>;
    auto on_agents_changed(std::function<void()> callback) -> void;

    [[nodiscard]] auto revision_text() const -> std::string;

private:
    struct Call {
        u64 connection {0};
        EditOrigin caller;
        std::string method;
        Json params;
        ReplyFunction reply;
        Time received {0};
    };
    struct PaintWait {
        u64 connection {0};
        Json data;
        ReplyFunction reply;
        Time received {0};
        Time deadline {0};
    };
    struct ChangeWait {
        u64 connection {0};
        std::string revision;
        std::optional<u64> export_sequence;
        ReplyFunction reply;
        Time deadline {0};
    };
    struct Attendance {
        u64 connection {0};
        std::string agent;
        ReplyFunction reply;
    };
    struct Opening {
        u64 number {0};
        Call call;
        Time deadline {0};
    };

    auto run(Call call, Time now) -> void;
    auto run_edit(Call call, Time now) -> void;
    auto run_open(Call call, Time now) -> void;
    auto run_wait(Call call, Time now) -> void;
    auto run_waiting_calls(Time now) -> void;
    auto finish_opening(u64 number, const std::string& error, Time now) -> void;
    // Replies when the change is on the screen, or at once when the window cannot show it.
    auto reply_when_shown(const Call& call, Json data, Time now) -> void;
    auto answer_change_waits(Time now) -> void;
    [[nodiscard]] auto parse_revision(const Json& params, const char* name) const -> std::optional<Revision>;
    [[nodiscard]] auto revision_token(Revision revision) const -> std::string;
    [[nodiscard]] auto state() const -> Json;
    [[nodiscard]] auto conflict(const BatchResult& result, std::optional<Revision> base) const -> Failure;
    // What everybody but this agent changed after a revision, oldest first.
    [[nodiscard]] auto changes_by_others(Revision base, const EditOrigin& caller) const -> Json;
    auto note(const EditOrigin& caller, std::string action, Time now) -> void;
    auto announce_agents() -> void;

    EditorPort* editor_ {nullptr};
    SessionOptions options_;
    std::deque<Call> waiting_;
    std::list<PaintWait> paint_waits_;
    std::list<ChangeWait> change_waits_;
    std::list<Attendance> attendances_;
    std::optional<Opening> opening_;
    std::map<std::string, AgentPresence> agents_;
    std::function<void()> agents_changed_;
    Time now_ {0};
    u64 last_opening_ {0};
    bool holding_ {false};
    bool allowed_ {true};
    bool following_ {true};
};

} // namespace vidchopper::live
