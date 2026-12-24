// The rules of a shared window, without a window.
//
// First unit checks, then every order of events for one person and two agents up to a number of steps. Each path runs
// the shipped session and document from the start, and the promises are checked after every step.
//
//   vidchopper_test_live_session [--depth N] [--part I --parts N]
#include "live/live_session.hpp"
#include "live/planned_settings.hpp"
#include "test_support.hpp"

#include <array>
#include <charconv>
#include <format>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;
using namespace vidchopper::live;

namespace {

using Time = LiveSession::Time;

[[nodiscard]] auto three_chapters() -> std::vector<ChapterSegment> {
    return {
        ChapterSegment {.name = "One", .start_ms = 0, .end_ms = 20000},
        ChapterSegment {.name = "Two", .start_ms = 20000, .end_ms = 40000},
        ChapterSegment {.name = "Three", .start_ms = 40000, .end_ms = 60000},
    };
}

struct State {
    std::vector<ChapterSegment> chapters;
    std::vector<ChapterId> ids;

    [[nodiscard]] auto operator==(const State&) const -> bool = default;
};

[[nodiscard]] auto state_of(const ChapterHistory& history) -> State {
    return State {.chapters = history.chapters(), .ids = history.ids()};
}

[[nodiscard]] auto chapter_in(const State& state, const ChapterId id) -> const ChapterSegment* {
    for (auto index = size_t {0}; index < state.ids.size(); ++index) {
        if (state.ids[index] == id) {
            return &state.chapters[index];
        }
    }
    return nullptr;
}

class FakeEditor final : public EditorPort {
public:
    FakeEditor() {
        history_.open(three_chapters(), 60000);
        remember();
    }

    [[nodiscard]] auto history() const -> const ChapterHistory& override {
        return history_;
    }
    [[nodiscard]] auto has_video() const -> bool override {
        return video_open;
    }
    [[nodiscard]] auto exporting() const -> bool override {
        return is_exporting;
    }
    [[nodiscard]] auto visible() const -> bool override {
        return is_visible;
    }
    [[nodiscard]] auto describe() const -> Json override {
        return Json {{"video", "talk.mp4"}, {"export", is_exporting ? "running" : "none"}, {"output", Json::object()}};
    }
    [[nodiscard]] auto export_sequence() const -> u64 override {
        return sequence;
    }
    [[nodiscard]] auto apply(const ChapterBatch& batch) -> BatchResult override {
        before_agent_change();
        test_support::expect_true(batch.origin.id != silent, "a request that was taken back changed something");
        const State before = state_of(history_);
        const BatchResult result = history_.apply(batch);
        if (result.status != BatchStatus::Applied) {
            test_support::expect_true(state_of(history_) == before, "a refused edit changed something");
            return result;
        }
        // Whatever this edit changed, its author had seen in just that form.
        const State& seen = states.at(batch.base_revision);
        const State after = state_of(history_);
        for (const ChapterId id : before.ids) {
            const ChapterSegment* was = chapter_in(before, id);
            const ChapterSegment* is = chapter_in(after, id);
            if (is == nullptr || *is != *was) {
                const ChapterSegment* known = chapter_in(seen, id);
                test_support::expect_true(known != nullptr && *known == *was, "an agent wrote over an unseen change");
            }
        }
        ++agent_changes;
        remember();
        return result;
    }
    auto undo(const EditOrigin& origin) -> bool override {
        before_agent_change();
        test_support::expect_true(origin.id != silent, "a request that was taken back undid something");
        test_support::expect_true(
            history_.undo_step() != nullptr && history_.undo_step()->origin == origin, "an agent undid another's step");
        ++agent_changes;
        const bool done = history_.undo(origin);
        remember();
        return done;
    }
    auto select(const ChapterId id, std::optional<ChapterEdge>) -> void override {
        static_cast<void>(history_.select(static_cast<int>(*history_.index_of(id))));
    }
    auto mark_saved() -> void override {
        history_.set_clean();
    }
    auto open_video(const std::string& path, std::function<void(std::string)> done) -> void override {
        before_agent_change();
        test_support::expect_true(!video_open || history_.is_clean(), "opening a video dropped unsaved changes");
        opening_path = path;
        opened = std::move(done);
    }
    [[nodiscard]] auto change_output(const Json&) -> std::optional<Failure> override {
        before_agent_change();
        return std::nullopt;
    }
    [[nodiscard]] auto start_export() -> std::optional<Failure> override {
        before_agent_change();
        is_exporting = true;
        ++sequence;
        return std::nullopt;
    }
    auto cancel_export() -> void override {
        if (is_exporting) {
            is_exporting = false;
            ++sequence;
        }
    }
    auto request_paint() -> void override {
        paint_requested = true;
    }

    auto person(const std::string& name) -> void {
        auto chapters = history_.chapters();
        chapters[0].name = name;
        static_cast<void>(history_.edit("Rename", chapters, history_.ids(), 0));
        remember();
    }
    auto person_drag(const u64 time, const int gesture) -> void {
        if (history_.chapters().size() > 1) {
            auto chapters = history_.chapters();
            move_edge(chapters, 1, ChapterEdge::Start, time);
            static_cast<void>(history_.edit("Move cut", chapters, history_.ids(), 1, gesture));
            remember();
        }
    }
    auto person_remove() -> void {
        if (history_.chapters().size() > 1) {
            auto chapters = history_.chapters();
            auto ids = history_.ids();
            chapters.pop_back();
            ids.pop_back();
            static_cast<void>(history_.edit("Remove", chapters, ids, 0));
            remember();
        }
    }
    auto person_undo() -> void {
        static_cast<void>(history_.undo());
        remember();
    }
    auto person_redo() -> void {
        static_cast<void>(history_.redo());
        remember();
    }
    auto open_now() -> void {
        history_.open(three_chapters(), 60000);
        video_open = true;
        remember();
    }

    bool video_open {true};
    bool is_exporting {false};
    bool is_visible {true};
    bool paint_requested {false};
    bool holding {false};
    bool stopped {false};
    u64 sequence {0};
    u64 agent_changes {0};
    std::string opening_path;
    // An agent that took its last request back.
    std::string silent {"nobody"};
    std::function<void(std::string)> opened;
    std::map<Revision, State> states;

private:
    auto remember() -> void {
        states[history_.revision()] = state_of(history_);
    }
    auto before_agent_change() const -> void {
        test_support::expect_true(!holding, "an agent changed something while the person held a cut");
        test_support::expect_true(!is_exporting, "an agent changed something during an export");
        test_support::expect_true(!stopped, "an agent changed something after it was stopped");
    }

    ChapterHistory history_;
};

// One agent's program: sends requests and keeps every reply.
struct Agent {
    std::string id;
    std::string revision;
};

class Desk final {
public:
    Desk()
        : session {editor, SessionOptions {.window_id = "w1", .app_version = "2.0.0", .seed = 7}} {
    }

    auto send(const Agent& agent, const std::string& method, Json params = Json::object()) -> u64 {
        const u64 connection = ++last_connection;
        replies[connection] = {};
        const auto message = Json {{"live", protocol_version},
            {"caller", {{"id", agent.id}, {"name", agent.id}}},
            {"method", method},
            {"params", std::move(params)}};
        session.request(
            connection,
            message.dump(),
            [this, connection](const std::string& line) -> void {
                test_support::expect_true(replies[connection].is_null(), "a request got two replies");
                replies[connection] = Json::parse(line);
            },
            now);
        return connection;
    }
    auto edit(const Agent& agent, Json operations) -> u64 {
        return send(agent, "edit", Json {{"base_revision", agent.revision}, {"operations", std::move(operations)}});
    }
    auto read(Agent& agent) -> void {
        const u64 connection = send(agent, "state");
        if (replies[connection]["ok"].get<bool>()) {
            agent.revision = replies[connection]["data"]["revision"].get<std::string>();
        }
    }
    auto paint() -> void {
        editor.paint_requested = false;
        painted_revision = editor.history().revision();
        session.painted(now);
    }
    [[nodiscard]] auto error(const u64 connection) -> std::string {
        const Json& reply = replies[connection];
        return reply.is_null() ? "none" : reply["ok"].get<bool>() ? "" : reply["error"]["code"].get<std::string>();
    }
    [[nodiscard]] auto name(const size_t index) const -> std::string {
        return editor.history().chapters()[index].name;
    }

    FakeEditor editor;
    LiveSession session;
    std::map<u64, Json> replies;
    u64 last_connection {0};
    Revision painted_revision {0};
    Time now {1000};
};

[[nodiscard]] auto rename(const std::string& id, const std::string& name) -> Json {
    return Json::array({Json {{"op", "rename"}, {"id", id}, {"name", name}}});
}

[[nodiscard]] auto first_id(const Desk& desk) -> std::string {
    return chapter_id_text(desk.editor.history().ids()[0]);
}

auto test_reply_waits_for_the_paint() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    const u64 state = desk.send(claude, "state");
    test_support::expect_eq(
        desk.replies[state]["data"]["selected"], Json(first_id(desk)), "the state names the choice");
    const u64 edit = desk.edit(claude, rename(first_id(desk), "Intro"));
    test_support::expect_eq(desk.name(0), std::string {"Intro"}, "the edit is made at once");
    test_support::expect_eq(desk.error(edit), std::string {"none"}, "but the reply waits");
    test_support::expect_true(desk.editor.paint_requested, "a paint was asked for");
    desk.now += Time {8};
    desk.paint();
    const Json data = desk.replies[edit]["data"];
    test_support::expect_true(data["shown"].get<bool>(), "the reply says it was shown");
    test_support::expect_eq(data["shown_after_ms"].get<int>(), 8, "and how fast");
    test_support::expect_eq(data["revision"].get<std::string>(), desk.session.revision_text(), "with the revision");
    test_support::expect_eq(data["changed"][0]["name"].get<std::string>(), std::string {"Intro"}, "and the chapter");

    desk.editor.is_visible = false;
    claude.revision = data["revision"].get<std::string>();
    const u64 hidden = desk.edit(claude, rename(first_id(desk), "Start"));
    test_support::expect_true(!desk.replies[hidden]["data"]["shown"].get<bool>(), "a hidden window says so at once");
    desk.editor.is_visible = true;
    claude.revision = desk.session.revision_text();
    const u64 stuck = desk.edit(claude, rename(first_id(desk), "Begin"));
    test_support::expect_true(desk.session.next_deadline().has_value(), "a paint that never comes has a deadline");
    desk.now += LiveSession::maximum_paint;
    desk.session.advance(desk.now);
    test_support::expect_true(!desk.replies[stuck]["data"]["shown"].get<bool>(), "and is reported as not shown");
}

auto test_conflict_explains_itself() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    desk.editor.person("Mine");
    const u64 edit = desk.edit(claude, rename(first_id(desk), "Intro"));
    test_support::expect_eq(desk.error(edit), std::string {"EDIT_CONFLICT"}, "a stale edit is refused");
    const Json details = desk.replies[edit]["error"]["details"];
    test_support::expect_eq(details["changed"][0].get<std::string>(), first_id(desk), "the chapter is named");
    test_support::expect_eq(details["changes"][0]["by"].get<std::string>(), std::string {"person"}, "and who did it");
    test_support::expect_eq(
        details["chapters"][0]["name"].get<std::string>(), std::string {"Mine"}, "with the chapters as they are");
    claude.revision = details["revision"].get<std::string>();
    const u64 again = desk.edit(claude, rename(first_id(desk), "Intro"));
    desk.paint();
    test_support::expect_eq(desk.error(again), std::string {}, "a new try from there works without another read");
}

auto test_revisions_of_another_video() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    desk.editor.open_now();
    test_support::expect_eq(desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))),
        std::string {"EDIT_CONFLICT"},
        "a revision of the video before is refused");
    claude.revision = "nonsense";
    test_support::expect_eq(desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))),
        std::string {"EDIT_CONFLICT"},
        "and so is one that never was");
    claude.revision.clear();
    test_support::expect_eq(desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))),
        std::string {"INVALID_ARGUMENT"},
        "and none at all");
}

auto test_revisions_of_another_window() -> void {
    auto desk = Desk {};
    auto other_editor = FakeEditor {};
    auto other = LiveSession {other_editor, SessionOptions {.window_id = "w2", .app_version = "2.0.0", .seed = 8}};
    auto claude = Agent {.id = "claude", .revision = other.revision_text()};
    test_support::expect_eq(
        desk.editor.history().revision(), other_editor.history().revision(), "both windows are at the same number");
    test_support::expect_eq(desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))),
        std::string {"EDIT_CONFLICT"},
        "a revision read from one window is refused by the other");
}

auto test_drag_holds_edits() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    desk.session.set_person_holding(true, desk.now);
    desk.editor.holding = true;
    const u64 waiting = desk.edit(claude, rename(chapter_id_text(desk.editor.history().ids()[2]), "Outro"));
    const u64 withdrawn = desk.edit(claude, rename(first_id(desk), "Never"));
    test_support::expect_eq(desk.name(2), std::string {"Three"}, "nothing changes during a drag");
    desk.session.caller_left(withdrawn, desk.now);
    desk.editor.person_drag(25000, 1);
    desk.editor.holding = false;
    desk.session.set_person_holding(false, desk.now);
    desk.paint();
    test_support::expect_eq(desk.error(waiting), std::string {}, "the edit goes through after it");
    test_support::expect_eq(desk.name(2), std::string {"Outro"}, "and is made");
    test_support::expect_eq(desk.error(withdrawn), std::string {"none"}, "the withdrawn one is never tried");

    desk.session.set_person_holding(true, desk.now);
    claude.revision = desk.session.revision_text();
    const u64 late = desk.edit(claude, rename(first_id(desk), "Late"));
    desk.now += LiveSession::maximum_hold;
    desk.session.advance(desk.now);
    test_support::expect_eq(desk.error(late), std::string {"PERSON_BUSY"}, "a very long drag ends the wait");
    desk.session.set_person_holding(false, desk.now);
    test_support::expect_true(desk.name(0) != "Late", "and the edit is not made later");
}

auto test_waiting_for_the_person() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    const u64 wait = desk.send(claude, "wait", Json {{"revision", claude.revision}, {"seconds", 5}});
    test_support::expect_eq(desk.error(wait), std::string {"none"}, "nothing has changed yet");
    desk.editor.person("Mine");
    desk.session.changed(desk.now);
    test_support::expect_true(desk.replies[wait]["data"]["changed"].get<bool>(), "the person's edit ends the wait");
    const u64 quiet = desk.send(claude, "wait", Json {{"revision", desk.session.revision_text()}, {"seconds", 5}});
    desk.now += Time {5000};
    desk.session.advance(desk.now);
    test_support::expect_true(!desk.replies[quiet]["data"]["changed"].get<bool>(), "a quiet wait ends on time");
    const u64 exports = desk.send(claude, "wait", Json {{"export_sequence", 0}, {"seconds", 5}});
    static_cast<void>(desk.editor.start_export());
    desk.session.changed(desk.now);
    test_support::expect_true(desk.replies[exports]["data"]["changed"].get<bool>(), "an export ends it too");
}

auto test_stop_and_presence() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    auto codex = Agent {.id = "codex"};
    desk.read(claude);
    test_support::expect_true(desk.session.agents(desk.now).empty(), "an agent that only looks is not shown");
    const u64 attendance = desk.send(claude, "attend");
    desk.read(codex);
    static_cast<void>(desk.edit(codex, rename(first_id(desk), "Intro")));
    desk.paint();
    test_support::expect_eq(desk.session.agents(desk.now).size(), size_t {2}, "both are here");
    desk.now += LiveSession::presence_time;
    desk.session.advance(desk.now);
    test_support::expect_eq(desk.session.agents(desk.now).size(), size_t {1}, "one without a connection fades");
    desk.session.stop_agents(desk.now);
    desk.editor.stopped = true;
    test_support::expect_eq(desk.error(attendance), std::string {"AGENTS_STOPPED"}, "Stop ends the connection");
    test_support::expect_eq(
        desk.error(desk.send(claude, "state")), std::string {"AGENTS_STOPPED"}, "and refuses reads");
    test_support::expect_true(desk.session.agents(desk.now).empty(), "nobody is here");
    desk.editor.stopped = false;
    desk.session.allow_agents();
    test_support::expect_eq(desk.error(desk.send(claude, "state")), std::string {}, "until the person allows them");
}

auto test_open_and_export_rules() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    desk.editor.person("Mine");
    test_support::expect_eq(desk.error(desk.send(claude, "open", Json {{"path", "/b.mp4"}})),
        std::string {"UNSAVED_CHANGES"},
        "unsaved chapters are not dropped");
    const u64 stale_save = desk.send(claude, "mark_saved", Json {{"revision", claude.revision}});
    test_support::expect_true(!desk.replies[stale_save]["data"]["saved"].get<bool>(), "an old copy does not count");
    desk.read(claude);
    static_cast<void>(desk.send(claude, "mark_saved", Json {{"revision", claude.revision}}));
    const u64 open = desk.send(claude, "open", Json {{"path", "/b.mp4"}});
    test_support::expect_eq(desk.error(open), std::string {"none"}, "opening takes a while");
    const u64 behind = desk.edit(claude, rename(first_id(desk), "Intro"));
    desk.editor.open_now();
    desk.editor.opened({});
    test_support::expect_eq(
        desk.error(behind), std::string {"EDIT_CONFLICT"}, "an edit for the video before is refused");
    desk.paint();
    test_support::expect_eq(desk.error(open), std::string {}, "the video is open");

    test_support::expect_eq(desk.error(desk.send(claude, "export", Json {{"revision", claude.revision}})),
        std::string {"EDIT_CONFLICT"},
        "an export of other chapters than the agent saw is refused");
    desk.read(claude);
    const u64 started = desk.send(claude, "export", Json {{"revision", claude.revision}});
    desk.paint();
    test_support::expect_eq(desk.error(started), std::string {}, "the export starts");
    test_support::expect_eq(desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))),
        std::string {"EXPORTING"},
        "no edits during it");
    desk.editor.video_open = false;
    desk.editor.is_exporting = false;
    test_support::expect_eq(
        desk.error(desk.edit(claude, rename(first_id(desk), "Intro"))), std::string {"NO_VIDEO"}, "or without a video");
}

auto test_bad_requests() -> void {
    auto desk = Desk {};
    auto claude = Agent {.id = "claude"};
    desk.read(claude);
    const auto raw = [&desk](const std::string& line) -> std::string {
        auto reply = Json {};
        desk.session.request(99, line, [&reply](const std::string& text) { reply = Json::parse(text); }, desk.now);
        return reply["error"]["code"].get<std::string>();
    };
    test_support::expect_eq(raw("not json"), std::string {"INVALID_ARGUMENT"}, "not JSON");
    test_support::expect_eq(raw("{\"live\":2}"), std::string {"VERSION_MISMATCH"}, "another version");
    test_support::expect_eq(raw("{\"live\":1,\"method\":\"edit\"}"),
        std::string {"INVALID_ARGUMENT"},
        "a request without a sender never passes for the person");
    test_support::expect_eq(
        raw("{\"live\":1,\"caller\":3,\"params\":[]}"), std::string {"INVALID_ARGUMENT"}, "odd types");
    test_support::expect_eq(desk.error(desk.send(claude, "format_disk")), std::string {"INVALID_ARGUMENT"}, "unknown");
    for (const Json& operations : {Json::array(),
             Json {{"op", "rename"}},
             Json::array({1}),
             Json::array({Json {{"op", "rename"}, {"id", 3}, {"name", "x"}}}),
             Json::array({Json {{"op", "rename"}, {"id", "c"}, {"name", "x"}}}),
             Json::array({Json {{"op", "move"}, {"id", "c1"}}}),
             Json::array({Json {{"op", "move"}, {"id", "c1"}, {"start", "soon"}}}),
             Json::array({Json {{"op", "replace"}, {"chapters", "all"}}}),
             Json::array({Json {{"op", "explode"}}})}) {
        test_support::expect_eq(
            desk.error(desk.edit(claude, operations)), std::string {"INVALID_ARGUMENT"}, "a malformed edit is refused");
    }
    const u64 invalid = desk.edit(claude,
        Json::array({Json {{"op", "move"}, {"id", first_id(desk)}, {"start", "00:00:00.000"}, {"end", "00:00:10.000"}},
            Json {{"op", "remove"}, {"id", "c999"}}}));
    test_support::expect_eq(desk.error(invalid), std::string {"INVALID_EDIT"}, "an impossible edit is refused");
    test_support::expect_eq(
        desk.replies[invalid]["error"]["details"]["operation"].get<int>(), 2, "and its operation is counted from one");
}

// ---- Every order of events ----------------------------------------------------------------------------------

// Walks one path of events and checks the promises on the way. An event that cannot happen ends the path.
class Walk final {
public:
    static constexpr auto events = 24;

    [[nodiscard]] auto step(const int event) -> bool {
        FakeEditor& editor = desk_.editor;
        desk_.now += Time {5};
        const State before = state_of(editor.history());
        const u64 changes = editor.agent_changes;
        if (!perform(event)) {
            return false;
        }
        const bool by_agent = editor.agent_changes > changes;
        const bool from_agent_event = event >= 12 && event < 22;
        // Only an agent's request, or the end of what held one back, lets an agent change anything.
        test_support::expect_true(!by_agent || from_agent_event || event == release_event || event == opened_event,
            "an agent changed something out of turn");
        if (!by_agent && from_agent_event) {
            test_support::expect_true(state_of(editor.history()) == before, "a change nobody made");
        }
        check_replies();
        return true;
    }

    // Lets everything come to its end: then no request may be without an answer.
    auto finish() -> void {
        if (desk_.editor.holding) {
            static_cast<void>(perform(release_event));
        }
        if (desk_.editor.opened) {
            static_cast<void>(perform(opened_event));
        }
        desk_.paint();
        desk_.now += LiveSession::maximum_open;
        desk_.session.advance(desk_.now);
        check_replies();
        for (const auto& [connection, reply] : desk_.replies) {
            const bool withdrawn = withdrawn_.contains(connection);
            test_support::expect_true(!reply.is_null() || withdrawn, "a request was never answered");
        }
    }

private:
    static constexpr auto release_event = 3;
    static constexpr auto opened_event = 10;

    [[nodiscard]] auto perform(const int event) -> bool {
        FakeEditor& editor = desk_.editor;
        LiveSession& session = desk_.session;
        const bool person_can_edit = editor.video_open && !editor.is_exporting;
        const auto changed = [&]() -> bool {
            session.changed(desk_.now);
            return true;
        };
        switch (event) {
        case 0:
            if (!person_can_edit || editor.holding) {
                return false;
            }
            editor.person(std::format("Mine {}", desk_.now.count()));
            return changed();
        case 1:
            if (!person_can_edit || editor.holding) {
                return false;
            }
            editor.holding = true;
            ++gesture_;
            session.set_person_holding(true, desk_.now);
            return true;
        case 2:
            if (!editor.holding) {
                return false;
            }
            editor.person_drag(21000 + static_cast<u64>(desk_.now.count()) % 15000, gesture_);
            return changed();
        case release_event:
            if (!editor.holding) {
                return false;
            }
            editor.holding = false;
            session.set_person_holding(false, desk_.now);
            return changed();
        case 4:
            if (!person_can_edit || editor.holding || editor.history().chapters().size() < 2) {
                return false;
            }
            editor.person_remove();
            return changed();
        case 5:
            if (!person_can_edit || editor.holding || !editor.history().can_undo()) {
                return false;
            }
            editor.person_undo();
            return changed();
        case 6:
            if (!person_can_edit || editor.holding || !editor.history().can_redo()) {
                return false;
            }
            editor.person_redo();
            return changed();
        case 7:
            if (editor.stopped) {
                return false;
            }
            session.stop_agents(desk_.now);
            editor.stopped = true;
            return true;
        case 8:
            if (!editor.stopped) {
                return false;
            }
            session.allow_agents();
            editor.stopped = false;
            return true;
        case 9:
            if (!editor.paint_requested) {
                return false;
            }
            desk_.paint();
            return true;
        case opened_event: {
            if (!editor.opened) {
                return false;
            }
            const auto done = std::exchange(editor.opened, {});
            editor.open_now();
            done({});
            return changed();
        }
        case 11:
            if (!editor.is_exporting) {
                return false;
            }
            editor.is_exporting = false;
            ++editor.sequence;
            return changed();
        case 22:
            return withdraw(agents_[0]);
        case 23:
            return withdraw(agents_[1]);
        default:
            return agent_event(agents_[static_cast<size_t>(event - 12) / 5], (event - 12) % 5);
        }
    }

    struct Player {
        Agent agent;
        u64 pending {0};
    };

    [[nodiscard]] auto agent_event(Player& player, const int action) -> bool {
        // An agent waits for its answer before it goes on.
        if (player.pending != 0 && desk_.replies[player.pending].is_null()) {
            return false;
        }
        if (action != 0 && desk_.editor.silent == player.agent.id) {
            desk_.editor.silent = "nobody";
        }
        const ChapterHistory& history = desk_.editor.history();
        const std::string first = chapter_id_text(history.ids().front());
        const std::string last = chapter_id_text(history.ids().back());
        const std::string name = std::format("{} {}", player.agent.id, desk_.now.count());
        switch (action) {
        case 0:
            if (player.agent.revision == desk_.session.revision_text()) {
                return false;
            }
            desk_.read(player.agent);
            return true;
        case 1:
            player.pending = desk_.edit(player.agent, rename(first, name));
            return true;
        case 2:
            // Moves the cut both neighbours share, and names the last chapter, in one step.
            player.pending = desk_.edit(player.agent,
                Json::array({Json {{"op", "move"}, {"id", first}, {"end", "00:00:18.000"}},
                    Json {{"op", "rename"}, {"id", last}, {"name", name}}}));
            return true;
        case 3:
            player.pending = desk_.send(player.agent, "undo");
            return true;
        default:
            // One agent exports, the other opens another video.
            player.pending = player.agent.id == "a"
                ? desk_.send(player.agent, "export", Json {{"revision", player.agent.revision}})
                : desk_.send(player.agent, "open", Json {{"path", "/other.mp4"}});
            return true;
        }
    }

    [[nodiscard]] auto withdraw(Player& player) -> bool {
        if (player.pending == 0 || !desk_.replies[player.pending].is_null()) {
            return false;
        }
        withdrawn_[player.pending] = true;
        desk_.editor.silent = player.agent.id;
        desk_.session.caller_left(player.pending, desk_.now);
        player.pending = 0;
        return true;
    }

    auto check_replies() -> void {
        for (Player& player : agents_) {
            if (player.pending == 0) {
                continue;
            }
            const Json& reply = desk_.replies[player.pending];
            if (reply.is_null()) {
                continue;
            }
            const Json& body =
                reply["ok"].get<bool>() ? reply["data"] : reply["error"].value("details", Json::object());
            if (body.contains("shown") && body["shown"].get<bool>()) {
                const std::string revision = body["revision"].get<std::string>();
                test_support::expect_true(
                    std::stoull(revision.substr(revision.find('-') + 1)) <= desk_.painted_revision,
                    "a change was called shown before it was painted");
            }
            if (body.contains("revision")) {
                player.agent.revision = body["revision"].get<std::string>();
            }
            player.pending = 0;
        }
    }

    Desk desk_;
    std::array<Player, 2> agents_ {Player {.agent = {.id = "a"}}, Player {.agent = {.id = "b"}}};
    std::map<u64, bool> withdrawn_;
    int gesture_ {0};
};

struct Exploration {
    u64 paths {0};
    u64 steps {0};
};

auto describe(const std::vector<int>& path) -> std::string {
    auto text = std::string {};
    for (const int event : path) {
        text += std::format("{} ", event);
    }
    return text;
}

// Replays the path from the start each time. The code under test is the shipped code, which has no way to copy itself.
auto explore(std::vector<int>& path, const size_t depth, const int part, const int parts, Exploration& result) -> void {
    for (auto event = 0; event < Walk::events; ++event) {
        // Two fixed events first, so the parts of a long run are about equal.
        if (path.size() == 1 && (path[0] * Walk::events + event) % parts != part) {
            continue;
        }
        path.push_back(event);
        auto walk = Walk {};
        auto possible = true;
        try {
            for (const int earlier : path) {
                possible = walk.step(earlier);
                if (!possible) {
                    break;
                }
            }
            if (possible) {
                result.steps += path.size();
                walk.finish();
                ++result.paths;
            }
        } catch (const std::exception& error) {
            throw std::runtime_error(std::format("{} (events {})", error.what(), describe(path)));
        }
        if (possible && path.size() < depth) {
            explore(path, depth, part, parts, result);
        }
        path.pop_back();
    }
}

[[nodiscard]] auto number_after(
    const std::vector<std::string>& arguments, const std::string_view name, const int fallback) -> int {
    for (auto index = size_t {0}; index + 1 < arguments.size(); ++index) {
        if (arguments[index] == name) {
            auto value = fallback;
            const std::string& text = arguments[index + 1];
            std::from_chars(text.data(), text.data() + text.size(), value);
            return value;
        }
    }
    return fallback;
}

} // namespace

auto test_planned_settings() -> void {
    const auto planned = ExportSettings {
        .naming_pattern = "%name% (%index%)",
        .x264_preset = "medium",
        .nvenc_preset = "p7",
        .video_toolbox_preset = "quality",
        .encoder_kind = EncoderKind::HevcVideoToolbox,
        .audio_mode = AudioMode::Aac,
        .container_mode = ContainerMode::Mkv,
        .seek_mode = SeekMode::Fast,
        .index_padding = 3,
        .x264_crf = 30,
        .nvenc_cq = 31,
        .video_toolbox_quality = 70,
        .ffmpeg_threads = 4,
        .aac_bitrate_kbps = 256,
        .auto_detect_gpu = false,
        .sanitize_file_names = false,
        .stop_on_first_error = false,
        .write_json_manifest = false,
        .write_csv_manifest = true,
        .verify_output_durations = false,
        .copy_source_metadata = false,
    };
    const Json json = live::planned_settings_json(planned);
    auto settings = ExportSettings {};
    test_support::expect_true(
        live::apply_planned_settings(Json::parse(json.dump()), settings), "the settings of a plan are read");
    test_support::expect_true(settings == planned, "and are what the plan had");
    for (const auto& [name, value] : json.items()) {
        Json without = json;
        without.erase(name);
        Json wrong = json;
        wrong[name] = Json::array();
        auto unchanged = ExportSettings {};
        test_support::expect_true(!live::apply_planned_settings(without, unchanged), "a plan without " + name);
        test_support::expect_true(!live::apply_planned_settings(wrong, unchanged), "a plan with a wrong " + name);
        test_support::expect_true(unchanged == ExportSettings {}, "changes nothing");
    }
    Json too_high = json;
    too_high["crf"] = 52;
    test_support::expect_true(!live::apply_planned_settings(too_high, settings), "a value out of range is refused");
}

auto main(int argc, char* argv[]) -> int {
    const auto arguments = std::vector<std::string> {argv + 1, argv + argc};
    try {
        test_reply_waits_for_the_paint();
        test_conflict_explains_itself();
        test_revisions_of_another_video();
        test_revisions_of_another_window();
        test_drag_holds_edits();
        test_waiting_for_the_person();
        test_stop_and_presence();
        test_open_and_export_rules();
        test_bad_requests();
        test_planned_settings();
        auto path = std::vector<int> {};
        auto result = Exploration {};
        const int depth = number_after(arguments, "--depth", 4);
        explore(path,
            static_cast<size_t>(depth),
            number_after(arguments, "--part", 0),
            number_after(arguments, "--parts", 1),
            result);
        std::cout << std::format("{} orders of up to {} events, {} steps\n", result.paths, depth, result.steps);
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
