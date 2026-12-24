#include "live/live_session.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <system_error>
#include <utility>

namespace vidchopper::live {

namespace {

constexpr auto maximum_name_bytes = size_t {80};
constexpr auto maximum_label_bytes = size_t {120};
constexpr auto tag_letters = std::string_view {"0123456789abcdefghijklmnopqrstuvwxyz"};

// Spreads a number over all bits (the finalizer of SplitMix64), so neighbours look unrelated.
[[nodiscard]] auto scatter(u64 value) -> u64 {
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
}

[[nodiscard]] auto shortened(std::string text, const size_t maximum) -> std::string {
    if (text.size() > maximum) {
        text.resize(maximum);
        // Not in the middle of a character.
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0U) == 0x80U) {
            text.pop_back();
        }
        if (!text.empty() && static_cast<unsigned char>(text.back()) >= 0xC0U) {
            text.pop_back();
        }
    }
    // One line, whatever the agent sent.
    std::ranges::replace_if(
        text, [](const char letter) -> bool { return static_cast<unsigned char>(letter) < 0x20U; }, ' ');
    return text;
}

[[nodiscard]] auto text_of(const Json& object, const char* const name) -> std::string {
    const auto found = object.find(name);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string {};
}

[[nodiscard]] auto is_change(const std::string_view method) -> bool {
    constexpr auto methods = std::array<std::string_view, 6> {"edit", "undo", "open", "output", "export", "mark_saved"};
    return std::ranges::find(methods, method) != methods.end();
}

[[nodiscard]] auto count_text(const size_t count, const std::string_view what) -> std::string {
    return count == 1 ? std::format("1 {}", what) : std::format("{} {}s", count, what);
}

} // namespace

LiveSession::LiveSession(EditorPort& editor, SessionOptions options)
    : editor_ {&editor}
    , options_ {std::move(options)} {
}

auto LiveSession::revision_token(const Revision revision) const -> std::string {
    // Another video gets another tag, so a revision never fits a list of chapters it was not read from.
    u64 tag = scatter(options_.seed ^ scatter(editor_->history().opened_revision()));
    auto text = std::string {};
    for (auto letter = 0; letter < 5; ++letter) {
        text.push_back(tag_letters[tag % tag_letters.size()]);
        tag /= tag_letters.size();
    }
    return std::format("{}-{}", text, revision);
}

auto LiveSession::revision_text() const -> std::string {
    return revision_token(editor_->history().revision());
}

auto LiveSession::parse_revision(const Json& params, const char* const name) const -> std::optional<Revision> {
    const std::string text = text_of(params, name);
    const size_t dash = text.find('-');
    if (dash == std::string::npos) {
        return std::nullopt;
    }
    auto revision = Revision {0};
    const char* const last = text.data() + text.size();
    const auto [end, error] = std::from_chars(text.data() + dash + 1, last, revision);
    const bool readable = error == std::errc {} && end == last;
    return readable && revision_token(revision) == text ? std::optional<Revision> {revision} : std::nullopt;
}

auto LiveSession::state() const -> Json {
    const ChapterHistory& history = editor_->history();
    Json json = editor_->describe();
    json["window"] = options_.window_id;
    json["app_version"] = options_.app_version;
    json["visible"] = editor_->visible();
    json["revision"] = revision_text();
    json["export_sequence"] = editor_->export_sequence();
    auto chapters = Json::array();
    const std::vector<ChapterId> by_person = history.edited_by_person();
    for (auto index = size_t {0}; index < history.chapters().size(); ++index) {
        Json chapter = chapter_json(history.chapters()[index], history.ids()[index]);
        if (std::ranges::find(by_person, history.ids()[index]) != by_person.end()) {
            chapter["edited_by_person"] = true;
        }
        chapters.push_back(std::move(chapter));
    }
    json["chapters"] = std::move(chapters);
    json["selected"] = nullptr;
    if (history.selected() >= 0) {
        json["selected"] = chapter_id_text(history.ids()[static_cast<size_t>(history.selected())]);
    }
    json["unsaved_changes"] = !history.is_clean();
    return json;
}

auto LiveSession::conflict(const BatchResult& result, const std::optional<Revision> base) const -> Failure {
    auto changed = Json::array();
    for (const ChapterId id : result.changed_since) {
        changed.push_back(chapter_id_text(id));
    }
    auto changes = Json::array();
    if (base.has_value()) {
        for (const ChangeRecord& change : editor_->history().changes_since(*base)) {
            changes.push_back(Json {
                {"revision", revision_token(change.revision)},
                {"by", change.origin.is_person() ? "person" : change.origin.name},
                {"change", change.label},
            });
        }
    }
    const Json now = state();
    return Failure {
        .code = std::string {code::conflict},
        .message = result.message + " Nothing was changed. Read the chapters in the details and edit from there.",
        .retryable = true,
        .details =
            Json {
                {"revision", now["revision"]},
                {"changed", std::move(changed)},
                {"changes", std::move(changes)},
                {"chapters", now["chapters"]},
            },
    };
}

auto LiveSession::changes_by_others(const Revision base, const EditOrigin& caller) const -> Json {
    auto changes = Json::array();
    for (const ChangeRecord& change : editor_->history().changes_since(base)) {
        if (change.origin.id != caller.id) {
            changes.push_back(Json {
                {"revision", revision_token(change.revision)},
                {"by", change.origin.is_person() ? "person" : change.origin.name},
                {"change", change.label},
            });
        }
    }
    return changes;
}

auto LiveSession::announce_agents() -> void {
    if (agents_changed_) {
        agents_changed_();
    }
}

auto LiveSession::note(const EditOrigin& caller, std::string action, const Time now) -> void {
    AgentPresence& agent = agents_[caller.id];
    agent.id = caller.id;
    agent.name = caller.name;
    agent.last_seen = now;
    if (!action.empty()) {
        agent.last_action = std::move(action);
    }
    announce_agents();
}

auto LiveSession::agents(const Time now) const -> std::vector<AgentPresence> {
    auto result = std::vector<AgentPresence> {};
    for (const auto& [id, agent] : agents_) {
        if (agent.attending > 0 || now - agent.last_seen < presence_time) {
            result.push_back(agent);
        }
    }
    std::ranges::sort(result, std::ranges::greater {}, &AgentPresence::last_seen);
    return result;
}

auto LiveSession::on_agents_changed(std::function<void()> callback) -> void {
    agents_changed_ = std::move(callback);
}

auto LiveSession::request(
    const u64 connection, const std::string_view line, ReplyFunction reply, const Time now) -> void {
    now_ = now;
    const auto refuse = [&reply](const std::string_view error, std::string message, const bool retryable = false) {
        reply(failure_reply(
            Failure {.code = std::string {error}, .message = std::move(message), .retryable = retryable}));
    };
    const Json message = Json::parse(line, nullptr, false);
    if (!message.is_object() || !message.contains("live") || !message["live"].is_number_integer()) {
        refuse(code::invalid_request, "This is not a request for a VidChopper window.");
        return;
    }
    if (message["live"].get<i64>() != protocol_version) {
        const bool window_is_older = message["live"].get<i64>() > protocol_version;
        refuse(code::version_mismatch,
            std::format(
                "The open window is VidChopper {} and speaks another version than the agent's tools. Update {}.",
                options_.app_version,
                window_is_older ? "the app, then open it again" : "the VidChopper command line and MCP server"));
        return;
    }
    const Json caller = message.value("caller", Json::object());
    auto call = Call {
        .connection = connection,
        .caller =
            EditOrigin {
                .id = caller.is_object() ? shortened(text_of(caller, "id"), maximum_name_bytes) : std::string {},
                .name = caller.is_object() ? shortened(text_of(caller, "name"), maximum_name_bytes) : std::string {},
            },
        .method = text_of(message, "method"),
        .params = message.value("params", Json::object()),
        .reply = std::move(reply),
        .received = now,
    };
    // An empty id would pass for the person.
    if (call.caller.id.empty() || !call.params.is_object()) {
        call.reply(failure_reply(Failure {
            .code = std::string {code::invalid_request}, .message = "The request does not say who sends it."}));
        return;
    }
    if (call.caller.name.empty()) {
        call.caller.name = "An agent";
    }
    if (!allowed_) {
        call.reply(failure_reply(Failure {
            .code = std::string {code::stopped},
            .message = "The person stopped agents in this window. Only they can let agents back in, with Allow agents.",
        }));
        return;
    }
    if (is_change(call.method) && (holding_ || opening_.has_value())) {
        if (waiting_.size() >= maximum_waiting) {
            call.reply(failure_reply(Failure {
                .code = std::string {code::too_many_waiting},
                .message = "Too many changes are waiting for this window.",
                .retryable = true,
            }));
            return;
        }
        waiting_.push_back(std::move(call));
        return;
    }
    run(std::move(call), now);
}

auto LiveSession::run(Call call, const Time now) -> void {
    const auto fail = [&call](const std::string_view error, std::string message, const bool retryable = false) {
        call.reply(failure_reply(
            Failure {.code = std::string {error}, .message = std::move(message), .retryable = retryable}));
    };
    const auto refuse = [&call](const std::optional<Failure>& failure) -> bool {
        if (failure.has_value()) {
            call.reply(failure_reply(*failure));
        }
        return failure.has_value();
    };

    if (call.method == "state") {
        // Looking is not working here: an agent that searches for its window looks at all of them.
        Json now_open = state();
        if (const std::optional<Revision> since = parse_revision(call.params, "since"); since.has_value()) {
            now_open["changes"] = changes_by_others(*since, call.caller);
        }
        call.reply(success_reply(std::move(now_open)));
        return;
    }
    if (call.method == "attend") {
        note(call.caller, {}, now);
        ++agents_[call.caller.id].attending;
        attendances_.push_back(
            Attendance {.connection = call.connection, .agent = call.caller.id, .reply = std::move(call.reply)});
        announce_agents();
        return;
    }
    if (call.method == "wait") {
        run_wait(std::move(call), now);
        return;
    }
    if (call.method == "open") {
        run_open(std::move(call), now);
        return;
    }
    if (call.method == "cancel_export") {
        note(call.caller, editor_->exporting() ? "Cancelled the export" : "", now);
        editor_->cancel_export();
        call.reply(success_reply(state()));
        return;
    }
    if (!is_change(call.method) && call.method != "select") {
        fail(code::invalid_request, std::format("This window does not know the request '{}'.", call.method));
        return;
    }

    if (!editor_->has_video()) {
        fail(code::no_video, "No video is open in this window.");
        return;
    }
    if (call.method == "select") {
        const std::optional<ChapterId> id = parse_chapter_id(text_of(call.params, "id"));
        if (!id.has_value() || !editor_->history().index_of(*id).has_value()) {
            fail(code::invalid_request, "There is no chapter with this id. Read the chapters again.");
            return;
        }
        const std::string edge = text_of(call.params, "edge");
        note(call.caller, {}, now);
        editor_->select(*id,
            edge == "start"     ? std::optional {ChapterEdge::Start}
                : edge == "end" ? std::optional {ChapterEdge::End}
                                : std::nullopt);
        reply_when_shown(call, Json {{"selected", chapter_id_text(*id)}}, now);
        return;
    }
    if (editor_->exporting()) {
        fail(code::exporting, "The window is exporting. Wait for it to finish, or cancel the export.", true);
        return;
    }
    if (call.method == "edit") {
        run_edit(std::move(call), now);
        return;
    }
    if (call.method == "undo") {
        const ChangeRecord* step = editor_->history().undo_step();
        if (step == nullptr || step->origin.id != call.caller.id) {
            fail(code::nothing_to_undo,
                step == nullptr ? "There is no change to undo."
                                : "The latest change is not yours, so you cannot undo it. Make a new edit instead.");
            return;
        }
        const std::string label = step->label;
        static_cast<void>(editor_->undo(call.caller));
        note(call.caller, "Undid " + label, now);
        reply_when_shown(call, Json {{"undone", label}, {"chapters", state()["chapters"]}}, now);
        return;
    }
    if (call.method == "mark_saved") {
        // Only for the chapters that were really saved.
        const bool current = parse_revision(call.params, "revision") == editor_->history().revision();
        if (current) {
            editor_->mark_saved();
        }
        call.reply(success_reply(Json {{"saved", current}}));
        return;
    }
    if (call.method == "output") {
        if (!refuse(editor_->change_output(call.params))) {
            note(call.caller, "Changed the output", now);
            reply_when_shown(call, Json {{"output", state()["output"]}}, now);
        }
        return;
    }
    // export
    if (call.params.contains("revision") && parse_revision(call.params, "revision") != editor_->history().revision()) {
        call.reply(failure_reply(
            conflict(BatchResult {.message = "The chapters changed since."}, parse_revision(call.params, "revision"))));
        return;
    }
    if (const Json output = call.params.value("output", Json::object()); !output.empty()) {
        if (refuse(editor_->change_output(output))) {
            return;
        }
    }
    if (!refuse(editor_->start_export())) {
        note(call.caller, "Started the export", now);
        const Json current = state();
        reply_when_shown(
            call, Json {{"export", current["export"]}, {"export_sequence", current["export_sequence"]}}, now);
    }
}

auto LiveSession::run_edit(Call call, const Time now) -> void {
    const ParsedOperations parsed = parse_operations(call.params.value("operations", Json {}));
    if (!parsed.error.empty()) {
        call.reply(failure_reply(Failure {.code = std::string {code::invalid_request}, .message = parsed.error}));
        return;
    }
    if (text_of(call.params, "base_revision").empty()) {
        call.reply(failure_reply(Failure {.code = std::string {code::invalid_request},
            .message = "'base_revision' must be the revision you last read."}));
        return;
    }
    const std::optional<Revision> base = parse_revision(call.params, "base_revision");
    if (!base.has_value()) {
        call.reply(failure_reply(
            conflict(BatchResult {.message = "This revision belongs to another video or window."}, std::nullopt)));
        return;
    }
    std::string label = shortened(text_of(call.params, "label"), maximum_label_bytes);
    if (label.empty()) {
        label = count_text(call.params["operations"].size(), "edit");
    }
    const BatchResult result = editor_->apply(ChapterBatch {
        .base_revision = *base,
        .origin = call.caller,
        .label = label,
        .operations = parsed.operations,
        .select_touched = following_,
    });
    if (result.status == BatchStatus::Conflict) {
        note(call.caller, {}, now);
        call.reply(failure_reply(conflict(result, base)));
        return;
    }
    if (result.status == BatchStatus::Invalid) {
        note(call.caller, {}, now);
        auto details = Json::object();
        details["revision"] = revision_text();
        if (result.operation.has_value()) {
            details["operation"] = parsed.sources[*result.operation] + 1;
        }
        call.reply(failure_reply(Failure {
            .code = std::string {code::invalid_edit},
            .message = result.message + " Nothing was changed.",
            .details = std::move(details),
        }));
        return;
    }
    note(call.caller, result.status == BatchStatus::Applied ? label : std::string {}, now);

    const ChapterHistory& history = editor_->history();
    auto changed = Json::array();
    auto removed = Json::array();
    for (const ChapterId id : result.touched) {
        if (const std::optional<size_t> index = history.index_of(id); index.has_value()) {
            changed.push_back(chapter_json(history.chapters()[*index], id));
        } else {
            removed.push_back(chapter_id_text(id));
        }
    }
    auto data = Json {
        {"applied", result.status == BatchStatus::Applied},
        {"changed", std::move(changed)},
        {"removed", std::move(removed)},
        {"chapter_count", history.chapters().size()},
    };
    // The edit did not touch them, but the agent does not know of them yet.
    if (Json others = changes_by_others(*base, call.caller); !others.empty()) {
        data["changes_by_others"] = std::move(others);
    }
    reply_when_shown(call, std::move(data), now);
}

auto LiveSession::reply_when_shown(const Call& call, Json data, const Time now) -> void {
    data["revision"] = revision_text();
    if (!editor_->visible()) {
        data["shown"] = false;
        call.reply(success_reply(std::move(data)));
        return;
    }
    paint_waits_.push_back(PaintWait {
        .connection = call.connection,
        .data = std::move(data),
        .reply = call.reply,
        .received = call.received,
        .deadline = now + maximum_paint,
    });
    editor_->request_paint();
}

auto LiveSession::painted(const Time now) -> void {
    now_ = now;
    // A paint always shows the newest state, which holds every change that waits here.
    for (PaintWait& wait : std::exchange(paint_waits_, {})) {
        wait.data["shown"] = true;
        wait.data["shown_after_ms"] = (now - wait.received).count();
        wait.reply(success_reply(std::move(wait.data)));
    }
}

auto LiveSession::run_wait(Call call, const Time now) -> void {
    note(call.caller, {}, now);
    const auto seconds = call.params.find("seconds");
    const i64 requested = seconds != call.params.end() && seconds->is_number_integer() ? seconds->get<i64>() : 20;
    const auto sequence = call.params.find("export_sequence");
    change_waits_.push_back(ChangeWait {
        .connection = call.connection,
        .revision = text_of(call.params, "revision"),
        .export_sequence = sequence != call.params.end() && sequence->is_number_unsigned()
            ? std::optional<u64> {sequence->get<u64>()}
            : std::nullopt,
        .reply = std::move(call.reply),
        .deadline = now + std::clamp(Time {requested * 1000}, Time {0}, maximum_wait),
    });
    answer_change_waits(now);
}

auto LiveSession::answer_change_waits(const Time now) -> void {
    const std::string revision = revision_text();
    const u64 sequence = editor_->export_sequence();
    auto ready = std::vector<std::pair<ReplyFunction, bool>> {};
    for (auto wait = change_waits_.begin(); wait != change_waits_.end();) {
        const bool changed = (!wait->revision.empty() && wait->revision != revision)
            || (wait->export_sequence.has_value() && *wait->export_sequence != sequence);
        if (!changed && now < wait->deadline) {
            ++wait;
            continue;
        }
        ready.emplace_back(std::move(wait->reply), changed);
        wait = change_waits_.erase(wait);
    }
    for (const auto& [reply, changed] : ready) {
        Json data = state();
        data["changed"] = changed;
        reply(success_reply(std::move(data)));
    }
}

auto LiveSession::run_open(Call call, const Time now) -> void {
    const std::string path = text_of(call.params, "path");
    if (path.empty()) {
        call.reply(failure_reply(
            Failure {.code = std::string {code::invalid_request}, .message = "'path' must be the path of a video."}));
        return;
    }
    if (editor_->exporting()) {
        call.reply(failure_reply(Failure {
            .code = std::string {code::exporting},
            .message = "The window is exporting. Wait for it to finish, or cancel the export.",
            .retryable = true,
        }));
        return;
    }
    if (editor_->has_video() && !editor_->history().is_clean()) {
        call.reply(failure_reply(Failure {
            .code = std::string {code::unsaved_changes},
            .message = "The open video has chapter edits that are not saved. Save a chapter file or export first.",
        }));
        return;
    }
    note(call.caller, "Opened a video", now);
    const u64 number = ++last_opening_;
    opening_ = Opening {.number = number, .call = std::move(call), .deadline = now + maximum_open};
    editor_->open_video(
        path, [this, number](const std::string& error) -> void { finish_opening(number, error, now_); });
}

auto LiveSession::finish_opening(const u64 number, const std::string& error, const Time now) -> void {
    if (!opening_.has_value() || opening_->number != number) {
        return;
    }
    const Call call = std::move(opening_->call);
    opening_.reset();
    if (error.empty()) {
        reply_when_shown(call, state(), now);
    } else {
        call.reply(failure_reply(Failure {.code = std::string {code::open_failed}, .message = error}));
    }
    run_waiting_calls(now);
}

auto LiveSession::caller_left(const u64 connection, const Time now) -> void {
    now_ = now;
    // A change that has not started is taken back. One that has been made stays made.
    std::erase_if(waiting_, [connection](const Call& call) -> bool { return call.connection == connection; });
    paint_waits_.remove_if([connection](const PaintWait& wait) -> bool { return wait.connection == connection; });
    change_waits_.remove_if([connection](const ChangeWait& wait) -> bool { return wait.connection == connection; });
    const auto attendance = std::ranges::find(attendances_, connection, &Attendance::connection);
    if (attendance != attendances_.end()) {
        AgentPresence& agent = agents_[attendance->agent];
        --agent.attending;
        // An agent that says goodbye does not linger.
        agent.last_seen = agent.attending > 0 ? now : now - presence_time;
        attendances_.erase(attendance);
        announce_agents();
    }
}

auto LiveSession::set_person_holding(const bool holding, const Time now) -> void {
    now_ = now;
    holding_ = holding;
    run_waiting_calls(now);
}

auto LiveSession::run_waiting_calls(const Time now) -> void {
    while (!holding_ && !opening_.has_value() && !waiting_.empty()) {
        Call call = std::move(waiting_.front());
        waiting_.pop_front();
        run(std::move(call), now);
    }
}

auto LiveSession::changed(const Time now) -> void {
    now_ = now;
    answer_change_waits(now);
}

auto LiveSession::advance(const Time now) -> void {
    now_ = now;
    auto late = std::vector<Call> {};
    while (!waiting_.empty() && now >= waiting_.front().received + maximum_hold && !opening_.has_value()) {
        late.push_back(std::move(waiting_.front()));
        waiting_.pop_front();
    }
    for (const Call& call : late) {
        call.reply(failure_reply(Failure {
            .code = std::string {code::person_busy},
            .message = "The person is moving a cut. Nothing was changed. Try again.",
            .retryable = true,
        }));
    }
    for (auto wait = paint_waits_.begin(); wait != paint_waits_.end();) {
        if (now < wait->deadline) {
            ++wait;
            continue;
        }
        const PaintWait expired = std::move(*wait);
        wait = paint_waits_.erase(wait);
        Json data = expired.data;
        data["shown"] = false;
        expired.reply(success_reply(std::move(data)));
    }
    if (opening_.has_value() && now >= opening_->deadline) {
        finish_opening(opening_->number, "Reading the video took too long.", now);
    }
    answer_change_waits(now);
    const auto forgotten = std::erase_if(agents_, [now](const auto& entry) -> bool {
        return entry.second.attending == 0 && now - entry.second.last_seen >= presence_time;
    });
    if (forgotten > 0) {
        announce_agents();
    }
}

auto LiveSession::next_deadline() const -> std::optional<Time> {
    auto next = std::optional<Time> {};
    const auto consider = [&next](
                              const Time time) -> void { next = next.has_value() ? (std::min)(*next, time) : time; };
    if (!waiting_.empty() && !opening_.has_value()) {
        consider(waiting_.front().received + maximum_hold);
    }
    for (const PaintWait& wait : paint_waits_) {
        consider(wait.deadline);
    }
    for (const ChangeWait& wait : change_waits_) {
        consider(wait.deadline);
    }
    if (opening_.has_value()) {
        consider(opening_->deadline);
    }
    for (const auto& [id, agent] : agents_) {
        if (agent.attending == 0) {
            consider(agent.last_seen + presence_time);
        }
    }
    return next;
}

auto LiveSession::stop_agents(const Time now) -> void {
    now_ = now;
    allowed_ = false;
    const std::string line = failure_reply(Failure {
        .code = std::string {code::stopped},
        .message = "The person stopped agents in this window. Changes made before that stay.",
    });
    auto replies = std::vector<ReplyFunction> {};
    for (Call& call : std::exchange(waiting_, {})) {
        replies.push_back(std::move(call.reply));
    }
    for (PaintWait& wait : std::exchange(paint_waits_, {})) {
        replies.push_back(std::move(wait.reply));
    }
    for (ChangeWait& wait : std::exchange(change_waits_, {})) {
        replies.push_back(std::move(wait.reply));
    }
    for (Attendance& attendance : std::exchange(attendances_, {})) {
        replies.push_back(std::move(attendance.reply));
    }
    if (opening_.has_value()) {
        replies.push_back(std::move(opening_->call.reply));
        opening_.reset();
    }
    agents_.clear();
    for (const ReplyFunction& reply : replies) {
        reply(line);
    }
    announce_agents();
}

auto LiveSession::allow_agents() -> void {
    allowed_ = true;
    announce_agents();
}

auto LiveSession::agents_allowed() const noexcept -> bool {
    return allowed_;
}

auto LiveSession::set_following(const bool following) -> void {
    following_ = following;
}

auto LiveSession::following() const noexcept -> bool {
    return following_;
}

} // namespace vidchopper::live
