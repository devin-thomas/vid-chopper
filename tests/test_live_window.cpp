// The real window with a person at it and agents connected to it, all at once.
//
// The person is mouse and key events. The agents are LiveClients on their own threads, over the real pipe or socket.
//
//   vidchopper_test_live_window [--seconds N] [--seed S] [--edits N] [--within MS] [--size WxH] [--picture FILE]
//
// With --host VIDEO it is only the window and the person, for an agent that runs somewhere else: see
// tools/agent-qualification/live.py. --frames FOLDER saves what the window looks like ten times a second, and
// --geometry X,Y,W,H places the window on a real screen.
#include "live/live_client.hpp"
#include "qt/path_utils.hpp"
#include "qt/services/chapter_document.hpp"
#include "qt/services/live_window.hpp"
#include "qt/theme.hpp"
#include "qt/ui/agent_bar.hpp"
#include "qt/ui/chapter_list.hpp"
#include "qt/ui/controls.hpp"
#include "qt/ui/filmstrip.hpp"
#include "qt/ui/main_window.hpp"
#include "services/process_runner.hpp"
#include "test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPushButton>
#include <QRect>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <iostream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vidchopper;
using namespace std::chrono_literals;

namespace {

using live::Json;

constexpr auto skipped = 77;

// Runs the window's events until the condition holds.
[[nodiscard]] auto wait_for(const auto& condition, const int milliseconds = 15000) -> bool {
    auto clock = QElapsedTimer {};
    clock.start();
    while (!condition()) {
        if (clock.elapsed() > milliseconds) {
            return false;
        }
        QApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 5);
    }
    return true;
}

// Runs an agent's work on its own thread while the window goes on.
template <typename Work>
auto as_agent(Work work) -> decltype(work()) {
    auto result = std::optional<decltype(work())> {};
    auto done = std::atomic<bool> {false};
    auto thread = std::jthread {[&]() {
        result.emplace(work());
        done.store(true);
    }};
    test_support::expect_true(wait_for([&done]() { return done.load(); }, 60000), "an agent's call ends");
    return std::move(*result);
}

struct Desk {
    // A window that is placed before it is shown has the scale of the screen it is on.
    explicit Desk(const QString& video, const QRect& place = {})
        : window {std::make_unique<MainWindow>()} {
        if (place.isValid()) {
            window->setGeometry(place);
        }
        window->setAttribute(Qt::WA_ShowWithoutActivating);
        window->show();
        window->open_path(qstring_to_path(video));
        document = window->findChild<ChapterDocument*>();
        live = window->findChild<LiveWindow*>();
        filmstrip = window->findChild<Filmstrip*>();
        list = window->findChild<ChapterList*>();
        bar = window->findChild<AgentBar*>();
        test_support::expect_true(
            wait_for([this]() { return document->count() > 0 && list->isVisible(); }), "the video opens");
        endpoint = live::Endpoint {
            .address = live->address(), .process_id = static_cast<u64>(QCoreApplication::applicationPid())};
    }

    [[nodiscard]] auto ask(
        live::LiveClient& agent, const std::string& method, Json params = Json::object()) -> live::Answer {
        return as_agent([&]() { return agent.ask(endpoint, method, params); });
    }
    [[nodiscard]] auto id(const int index) const -> std::string {
        return live::chapter_id_text(document->ids()[static_cast<size_t>(index)]);
    }
    [[nodiscard]] auto rename(const int index, const std::string& name) const -> Json {
        return Json::array({Json {{"op", "rename"}, {"id", id(index)}, {"name", name}}});
    }
    // The rows as they are on the screen, in order.
    [[nodiscard]] auto rows() const -> std::vector<ChapterRow*> {
        auto result = std::vector<ChapterRow*> {};
        for (ChapterRow* row : list->findChildren<ChapterRow*>()) {
            if (row->isVisible()) {
                result.push_back(row);
            }
        }
        std::ranges::sort(result, {}, [](const ChapterRow* row) { return row->y(); });
        return result;
    }
    [[nodiscard]] static auto name_field(const ChapterRow& row) -> InlineEdit* {
        return qobject_cast<InlineEdit*>(row.tab_stops().front());
    }
    // Where the handle of a cut is on the filmstrip.
    [[nodiscard]] auto cut_position(const int index) const -> QPoint {
        const double share = static_cast<double>(document->chapters()[static_cast<size_t>(index)].start_ms)
            / static_cast<double>(document->duration_ms());
        return {static_cast<int>(share * filmstrip->width()), filmstrip->height() / 2};
    }
    // Whether the list shows exactly the document. Text being typed is left alone.
    [[nodiscard]] auto list_matches() const -> bool {
        const std::vector<ChapterRow*> shown = rows();
        if (shown.size() != document->chapters().size()) {
            return false;
        }
        for (auto index = size_t {0}; index < shown.size(); ++index) {
            const InlineEdit* field = name_field(*shown[index]);
            if (shown[index]->chapter_id() != document->ids()[index]
                || (!field->isModified() && field->text() != utf8_to_qstring(document->chapters()[index].name))) {
                return false;
            }
        }
        return true;
    }

    std::unique_ptr<MainWindow> window;
    ChapterDocument* document {nullptr};
    LiveWindow* live {nullptr};
    Filmstrip* filmstrip {nullptr};
    ChapterList* list {nullptr};
    AgentBar* bar {nullptr};
    live::Endpoint endpoint;
};

auto test_times_are_readable(const QString& video) -> void {
    const auto desk = Desk {video};
    for (const ChapterRow* row : desk.rows()) {
        for (QWidget* stop : row->tab_stops()) {
            auto* field = qobject_cast<InlineEdit*>(stop);
            if (field == nullptr || field == Desk::name_field(*row)) {
                continue;
            }
            const int width = field->width();
            field->fit_width(field->text());
            test_support::expect_true(width >= field->width(), "there is room for " + field->text().toStdString());
        }
    }
}

auto test_person_sees_the_edit(const QString& video) -> void {
    auto desk = Desk {video};
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    const live::Answer state = desk.ask(claude, "state");
    test_support::expect_true(state.ok(), "the window answers");
    test_support::expect_true(desk.live->following(), "the view follows the agent");
    const live::Answer edit = desk.ask(claude,
        "edit",
        Json {{"base_revision", (*state.data)["revision"]},
            {"label", "Name the last chapter"},
            {"operations", desk.rename(desk.document->count() - 1, "Goodbye")}});
    test_support::expect_true(edit.ok() && (*edit.data)["shown"].get<bool>(), "the edit was shown");
    // The reply came after the paint, so nothing is left to wait for.
    test_support::expect_true(desk.list_matches(), "the list shows it");
    test_support::expect_eq(desk.document->selected(), desk.document->count() - 1, "the view moved to it");
    test_support::expect_true(desk.bar->isVisible(), "the window says that an agent is here");

    QTest::keyClick(desk.window.get(), Qt::Key_Z, Qt::ControlModifier);
    test_support::expect_true(desk.document->chapters().back().name != "Goodbye", "Undo takes the agent's edit back");
}

auto test_typing_survives_an_agent(const QString& video) -> void {
    auto desk = Desk {video};
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    const ChapterId typed_id = desk.document->ids()[2];
    InlineEdit* field = Desk::name_field(*desk.rows()[2]);
    QTest::mouseClick(field, Qt::LeftButton);
    field->selectAll();
    QTest::keyClicks(field, "My own na");
    test_support::expect_true(!desk.live->following(), "someone who types is not taken away");

    // The agent removes the first chapter and splits the last, so every row moves.
    const live::Answer state = desk.ask(claude, "state");
    const live::Answer edit = desk.ask(claude,
        "edit",
        Json {{"base_revision", (*state.data)["revision"]},
            {"operations",
                Json::array(
                    {Json {{"op", "remove"}, {"id", desk.id(0)}}, Json {{"op", "split"}, {"at", "00:00:28.000"}}})}});
    test_support::expect_true(edit.ok(), "the agent can edit elsewhere meanwhile");
    test_support::expect_true(field->hasFocus() && field->text() == "My own na", "the typing goes on");
    QTest::keyClicks(field, "me");
    QTest::keyClick(field, Qt::Key_Return);
    const int now_at = desk.document->index_of(typed_id);
    test_support::expect_eq(now_at, 1, "the chapter moved up");
    test_support::expect_eq(desk.document->chapters()[1].name, std::string {"My own name"}, "and got the typed name");

    // The chapter goes away while its name is being typed.
    field = Desk::name_field(*desk.rows()[1]);
    QTest::mouseClick(field, Qt::LeftButton);
    QTest::keyClicks(field, "lost");
    const auto names_before = desk.document->count();
    const live::Answer again = desk.ask(claude, "state");
    const live::Answer removal = desk.ask(claude,
        "edit",
        Json {{"base_revision", (*again.data)["revision"]},
            {"operations", Json::array({Json {{"op", "remove"}, {"id", desk.id(1)}}})}});
    test_support::expect_true(removal.ok(), "the agent removes it");
    QTest::keyClick(
        desk.window->focusWidget() == nullptr ? desk.window.get() : desk.window->focusWidget(), Qt::Key_Return);
    test_support::expect_eq(desk.document->count(), names_before - 1, "it is gone");
    for (const ChapterSegment& chapter : desk.document->chapters()) {
        test_support::expect_true(chapter.name.find("lost") == std::string::npos, "its text lands on no other chapter");
    }
    test_support::expect_true(desk.list_matches(), "the list is right");
}

auto test_drag_holds_the_agent(const QString& video) -> void {
    auto desk = Desk {video};
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    const live::Answer state = desk.ask(claude, "state");
    const auto before = desk.document->chapters();
    const QPoint grip = desk.cut_position(2);
    QTest::mousePress(desk.filmstrip, Qt::LeftButton, {}, grip);
    auto answer = std::optional<live::Answer> {};
    auto done = std::atomic<bool> {false};
    auto agent = std::jthread {[&]() {
        answer = claude.ask(desk.endpoint,
            "edit",
            Json {{"base_revision", (*state.data)["revision"]},
                {"operations", Json::array({Json {{"op", "rename"}, {"id", "c6"}, {"name", "Held"}}})}});
        done.store(true);
    }};
    for (auto step = 1; step <= 10; ++step) {
        QTest::mouseMove(desk.filmstrip, grip + QPoint {step * 3, 0});
        QTest::qWait(20);
        test_support::expect_true(!done.load() && desk.document->chapters()[5].name == before[5].name,
            "nothing changes under the person's hand");
    }
    QTest::mouseRelease(desk.filmstrip, Qt::LeftButton, {}, grip + QPoint {30, 0});
    test_support::expect_true(wait_for([&done]() { return done.load(); }), "the agent goes on after the drag");
    test_support::expect_true(answer->ok(), "and its edit, somewhere else, is made");
    test_support::expect_true(desk.document->chapters()[2].start_ms > before[2].start_ms, "the cut was moved");
    test_support::expect_eq(desk.document->chapters()[5].name, std::string {"Held"}, "the chapter was renamed");
    desk.document->undo();
    desk.document->undo();
    test_support::expect_true(desk.document->chapters() == before, "two steps, the drag being one");
}

auto test_stop_button(const QString& video) -> void {
    auto desk = Desk {video};
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    claude.attend(desk.endpoint);
    test_support::expect_true(wait_for([&desk]() { return desk.bar->isVisible(); }), "the agent is shown");
    const auto button = [&desk](const QString& text) -> QPushButton* {
        for (QPushButton* candidate : desk.bar->findChildren<QPushButton*>()) {
            if (candidate->isVisible() && candidate->text() == text) {
                return candidate;
            }
        }
        test_support::fail("a button is missing");
        return nullptr;
    };
    QTest::mouseClick(button("Stop"), Qt::LeftButton);
    test_support::expect_eq(
        desk.ask(claude, "state").failure.code, std::string {"AGENTS_STOPPED"}, "Stop keeps the agent out");
    QTest::mouseClick(button("Allow agents"), Qt::LeftButton);
    test_support::expect_true(desk.ask(claude, "state").ok(), "Allow agents lets it back in");
}

// ---- Everybody at once ----------------------------------------------------------------------------------------

struct Observed {
    std::mutex mutex;
    std::vector<std::string> problems;
    int applied {0};
    int conflicts {0};
    int other {0};
    int undone {0};
};

auto agent_session(const live::Endpoint endpoint,
    const std::string name,
    const u64 seed,
    const std::atomic<bool>& stop,
    Observed& observed) -> void {
    auto random = std::mt19937_64 {seed};
    auto client = live::LiveClient {live::Caller {.id = name, .name = name}};
    const auto below = [&random](const u64 limit) -> u64 { return random() % limit; };
    auto known = Json {};
    while (!stop.load()) {
        if (known.is_null() || below(4) == 0) {
            const live::Answer state = client.ask(endpoint, "state");
            if (!state.ok()) {
                const auto lock = std::scoped_lock {observed.mutex};
                observed.problems.push_back("state: " + state.failure.message);
                return;
            }
            known = *state.data;
        }
        // Agents think before they act. That is when the person gets in between.
        std::this_thread::sleep_for(std::chrono::milliseconds {below(12)});
        const Json chapters = known["chapters"];
        const std::string id = chapters[below(chapters.size())]["id"].get<std::string>();
        const std::string time = std::format("00:00:{:02}.{:03}", below(30), below(1000));
        auto operations = Json::array();
        switch (below(6)) {
        case 0:
        case 1:
            operations.push_back({{"op", "rename"}, {"id", id}, {"name", std::format("{} {}", name, below(1000))}});
            break;
        case 2:
        case 3:
            operations.push_back({{"op", "move"}, {"id", id}, {below(2) == 0 ? "start" : "end", time}});
            break;
        case 4:
            operations.push_back({{"op", "split"}, {"at", time}});
            break;
        default:
            if (chapters.size() > 5) {
                operations.push_back({{"op", "remove"}, {"id", id}});
            } else {
                operations.push_back({{"op", "split"}, {"at", time}, {"name", name + " part"}});
            }
            break;
        }
        if (below(8) == 0) {
            const live::Answer undo = client.ask(endpoint, "undo");
            const auto lock = std::scoped_lock {observed.mutex};
            observed.undone += undo.ok() ? 1 : 0;
            known = nullptr;
            continue;
        }
        const live::Answer edit =
            client.ask(endpoint, "edit", Json {{"base_revision", known["revision"]}, {"operations", operations}});
        const auto lock = std::scoped_lock {observed.mutex};
        if (edit.ok()) {
            ++observed.applied;
            if (!(*edit.data)["shown"].get<bool>()) {
                observed.problems.push_back("an edit was not shown");
            }
            known = nullptr;
        } else if (edit.failure.code == "EDIT_CONFLICT") {
            ++observed.conflicts;
            known["chapters"] = edit.failure.details["chapters"];
            known["revision"] = edit.failure.details["revision"];
        } else if (edit.failure.code == "INVALID_EDIT") {
            ++observed.other;
        } else {
            observed.problems.push_back(edit.failure.code + ": " + edit.failure.message);
        }
    }
}

auto test_everybody_at_once(const QString& video, const int seconds, const u64 seed) -> void {
    auto desk = Desk {video};
    auto random = std::mt19937_64 {seed};
    const auto below = [&random](
                           const int limit) -> int { return static_cast<int>(random() % static_cast<u64>(limit)); };
    auto observed = Observed {};

    auto changes = u64 {0};
    const auto before = desk.document->chapters();
    QObject::connect(desk.document, &ChapterDocument::changed, desk.document, [&changes]() { ++changes; });

    auto stop = std::atomic<bool> {false};
    auto agents = std::vector<std::jthread> {};
    agents.emplace_back([&]() { agent_session(desk.endpoint, "ada", seed * 2 + 1, stop, observed); });
    agents.emplace_back([&]() { agent_session(desk.endpoint, "bob", seed * 2 + 2, stop, observed); });

    auto person_edits = 0;
    auto drags = 0;
    auto clock = QElapsedTimer {};
    clock.start();
    while (clock.elapsed() < seconds * 1000) {
        QApplication::processEvents(QEventLoop::AllEvents, 5);
        switch (below(12)) {
        case 0: {
            const std::vector<ChapterRow*> rows = desk.rows();
            ChapterRow* row = rows[static_cast<size_t>(below(static_cast<int>(rows.size())))];
            const ChapterId id = row->chapter_id();
            InlineEdit* field = Desk::name_field(*row);
            field->setFocus(Qt::MouseFocusReason);
            field->selectAll();
            const QString name = QStringLiteral("Person %1").arg(++person_edits);
            for (const QChar letter : name) {
                if (field->hasFocus()) {
                    QTest::keyClick(field, letter.toLatin1());
                }
                QApplication::processEvents(QEventLoop::AllEvents, 1);
            }
            const bool still_there = desk.document->index_of(id) >= 0 && row->chapter_id() == id && field->hasFocus();
            QTest::keyClick(field, Qt::Key_Return);
            if (still_there) {
                test_support::expect_eq(
                    desk.document->chapters()[static_cast<size_t>(desk.document->index_of(id))].name,
                    qstring_to_utf8(name),
                    "the person's name reaches the chapter it was typed for");
            }
            break;
        }
        case 1:
        case 2: {
            if (desk.document->count() < 2) {
                break;
            }
            const int cut = 1 + below(desk.document->count() - 1);
            const QPoint grip = desk.cut_position(cut);
            QTest::mousePress(desk.filmstrip, Qt::LeftButton, {}, grip);
            // Beside a gap there is no cut to take hold of.
            const bool holds = desk.document->is_held();
            const Revision held_at = desk.document->history().revision();
            for (auto step = 0; step < 5; ++step) {
                QTest::mouseMove(desk.filmstrip, grip + QPoint {below(41) - 20, 0});
                QApplication::processEvents(QEventLoop::AllEvents, 3);
            }
            for (const ChangeRecord& change : desk.document->history().changes_since(held_at)) {
                test_support::expect_true(!holds || change.origin.is_person(), "nobody changes anything during a drag");
            }
            QTest::mouseRelease(desk.filmstrip, Qt::LeftButton, {}, grip);
            drags += holds ? 1 : 0;
            break;
        }
        case 3:
            QTest::keyClick(desk.window.get(), Qt::Key_Z, Qt::ControlModifier);
            break;
        case 4:
            desk.document->redo();
            break;
        case 5:
            desk.document->select(below(desk.document->count()));
            break;
        default:
            QTest::qWait(below(15));
            break;
        }
    }
    stop.store(true);
    auto joined = std::atomic<int> {0};
    auto joiner = std::jthread {[&]() {
        for (std::jthread& agent : agents) {
            agent.join();
        }
        joined.store(1);
    }};
    test_support::expect_true(wait_for([&joined]() { return joined.load() == 1; }, 60000), "the agents finish");
    joiner.join();
    if (QWidget* focused = desk.window->focusWidget(); focused != nullptr) {
        focused->clearFocus();
    }
    QApplication::processEvents(QEventLoop::AllEvents, 50);

    for (const std::string& problem : observed.problems) {
        std::cerr << "agent problem: " << problem << '\n';
    }
    test_support::expect_true(observed.problems.empty(), "no agent met an unexpected answer");
    test_support::expect_true(desk.list_matches(), "the list shows the document in the end");
    test_support::expect_eq(desk.document->chapters().size(), desk.document->ids().size(), "every chapter has an id");
    while (desk.document->history().can_undo()) {
        desk.document->undo();
    }
    const bool complete = changes < ChapterHistory::maximum_steps;
    test_support::expect_true(
        !complete || desk.document->chapters() == before, "undo leads all the way back to the first chapters");
    std::cout << std::format(
        "{} s together: {} names typed, {} drags, {} agent edits made, {} refused as conflicts, {} invalid, {} undone, "
        "{} changes in all\n",
        seconds,
        person_edits,
        drags,
        observed.applied,
        observed.conflicts,
        observed.other,
        observed.undone,
        changes);
}

// The limit for a release is 100 ms, on a computer that does nothing else. Other tests may run beside this one.
auto measure_paint(const QString& video, const int edits, const QString& size, const int limit_ms) -> void {
    auto desk = Desk {video};
    if (const QStringList sides = size.split('x'); sides.size() == 2) {
        desk.window->resize(sides.front().toInt(), sides.back().toInt());
    }
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    // As many chapters as a video can have.
    auto chapters = Json::array();
    const u64 length = desk.document->duration_ms() / 255;
    for (auto index = u64 {0}; index < 255; ++index) {
        const auto time = [](const u64 ms) { return std::format("00:00:{:02}.{:03}", ms / 1000, ms % 1000); };
        chapters.push_back({{"name", std::format("Chapter {}", index + 1)},
            {"start", time(index * length)},
            {"end", time((index + 1) * length)}});
    }
    desk.document->set_rules(0, 255);
    const live::Answer state = desk.ask(claude, "state");
    const live::Answer filled = desk.ask(claude,
        "edit",
        Json {{"base_revision", (*state.data)["revision"]},
            {"operations", Json::array({Json {{"op", "replace"}, {"chapters", chapters}}})}});
    test_support::expect_true(filled.ok(), filled.failure.message);

    auto shown = std::vector<int> {};
    auto whole = std::vector<double> {};
    as_agent([&]() {
        auto revision = (*filled.data)["revision"].get<std::string>();
        auto ids = std::vector<std::string> {};
        for (const Json& chapter : (*filled.data)["changed"]) {
            ids.push_back(chapter["id"].get<std::string>());
        }
        for (auto edit = 0; edit < edits; ++edit) {
            const auto begin = std::chrono::steady_clock::now();
            const live::Answer answer = claude.ask(desk.endpoint,
                "edit",
                Json {{"base_revision", revision},
                    {"operations",
                        Json::array({Json {{"op", "rename"},
                            {"id", ids[static_cast<size_t>(edit * 37) % 255]},
                            {"name", std::format("Edit {}", edit)}}})}});
            whole.push_back(
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
            if (!answer.ok() || !(*answer.data)["shown"].get<bool>()) {
                return false;
            }
            revision = (*answer.data)["revision"].get<std::string>();
            shown.push_back((*answer.data)["shown_after_ms"].get<int>());
        }
        return true;
    });
    test_support::expect_eq(shown.size(), static_cast<size_t>(edits), "every edit was shown");
    std::ranges::sort(shown);
    std::ranges::sort(whole);
    const size_t last = shown.size() * 99 / 100;
    std::cout << std::format(
        "255 chapters, {} edits: painted after {} ms (median), {} ms (99 of 100), {} ms (slowest); "
        "whole call {:.1f} ms, {:.1f} ms, {:.1f} ms\n",
        edits,
        shown[shown.size() / 2],
        shown[last],
        shown.back(),
        whole[whole.size() / 2],
        whole[last],
        whole.back());
    test_support::expect_true(
        shown[last] <= limit_ms, std::format("99 of 100 edits are on the screen within {} ms", limit_ms));
}

auto save_picture(const QString& video, const QString& file) -> void {
    auto desk = Desk {video};
    auto claude = live::LiveClient {live::Caller {.id = "claude", .name = "Claude Code"}};
    claude.attend(desk.endpoint);
    QTest::qWait(1500);
    const live::Answer state = desk.ask(claude, "state");
    static_cast<void>(desk.ask(claude,
        "edit",
        Json {{"base_revision", (*state.data)["revision"]},
            {"label", "Name two chapters"},
            {"operations",
                Json::array({Json {{"op", "rename"}, {"id", "c2"}, {"name", "Setting up the desk"}},
                    Json {{"op", "move"}, {"id", "c3"}, {"start", "00:00:11.500"}},
                    Json {{"op", "rename"}, {"id", "c3"}, {"name", "First take"}}})}}));
    QTest::qWait(1500);
    test_support::expect_true(desk.window->grab().save(file), "the picture is saved");
}

// The window and the person, until the agent has exported or the time is up. The person names one chapter and moves one
// cut while the agent works. Writes what came of it as JSON.
auto host(const QString& video,
    const QString& result_file,
    const QString& frames,
    const QString& geometry,
    const int seconds) -> void {
    const QStringList sides = geometry.split(',');
    const QRect place = sides.size() == 4
        ? QRect {sides[0].toInt(), sides[1].toInt(), sides[2].toInt(), sides[3].toInt()}
        : QRect {0, 0, 1280, 800};
    auto desk = Desk {video, place};
    if (sides.size() == 4) {
        // The zoom was chosen for the main screen.
        for (QAction* action : desk.window->findChildren<QAction*>()) {
            if (action->text() == "&Fit to this screen") {
                action->trigger();
            }
        }
        desk.window->setGeometry(place);
    }
    auto events = Json::array();
    auto clock = QElapsedTimer {};
    clock.start();
    const auto note = [&](const std::string& who, const std::string& what) {
        events.push_back(Json {{"ms", clock.elapsed()}, {"who", who}, {"what", what}});
    };
    auto agent_edits = 0;
    QObject::connect(desk.document, &ChapterDocument::edited_by_agent, desk.document, [&]() {
        ++agent_edits;
        note("agent", desk.document->history().undo_step()->label);
    });
    std::cout << "ready " << QCoreApplication::applicationPid() << std::endl;

    auto picture = 0;
    auto picture_clock = QElapsedTimer {};
    picture_clock.start();
    const auto watch = [&](const auto& condition, const int milliseconds) -> bool {
        return wait_for(
            [&]() {
                if (!frames.isEmpty() && picture_clock.elapsed() >= 100) {
                    picture_clock.restart();
                    desk.window->grab().save(
                        QStringLiteral("%1/%2.jpg").arg(frames).arg(++picture, 6, 10, QLatin1Char('0')), "JPG", 90);
                }
                return condition() || clock.elapsed() > seconds * 1000;
            },
            milliseconds);
    };
    const auto pause = [&](const int milliseconds) {
        const qint64 end = clock.elapsed() + milliseconds;
        static_cast<void>(watch([&]() { return clock.elapsed() >= end; }, milliseconds + 1000));
    };

    // The agent has read the chapters when its name appears. The person gets in before its first edit.
    static_cast<void>(watch([&]() { return desk.bar->isVisible(); }, seconds * 1000));
    note("window", "an agent is here");
    const std::string own_name = "Hello from the person";
    InlineEdit* field = Desk::name_field(*desk.rows().front());
    QTest::mouseClick(field, Qt::LeftButton);
    field->selectAll();
    for (const char letter : own_name) {
        QTest::keyClick(field, letter);
        pause(60);
    }
    QTest::keyClick(field, Qt::Key_Return);
    note("person", "named the first chapter");
    static_cast<void>(watch([&]() { return agent_edits > 0; }, seconds * 1000));
    // The second change comes while the agent plans its export, after it has looked at the window again.
    auto own_cuts = Json::array();
    for (const auto& [cut, wait] : {std::pair {2, 1500}, std::pair {3, 3500}}) {
        pause(wait);
        if (cut >= desk.document->count()) {
            continue;
        }
        const ChapterId moved = desk.document->ids()[static_cast<size_t>(cut)];
        const QPoint grip = desk.cut_position(cut);
        QTest::mousePress(desk.filmstrip, Qt::LeftButton, {}, grip);
        for (auto step = 1; step <= 8; ++step) {
            QTest::mouseMove(desk.filmstrip, grip + QPoint {step, 0});
            pause(60);
        }
        QTest::mouseRelease(desk.filmstrip, Qt::LeftButton, {}, grip + QPoint {8, 0});
        if (const int place = desk.document->index_of(moved); place >= 0) {
            own_cuts.push_back(
                live::chapter_json(desk.document->chapters()[static_cast<size_t>(place)], moved)["start"]);
        }
        note("person", "moved a cut");
    }
    const auto exported = [&]() {
        for (const QPushButton* button : desk.window->findChildren<QPushButton*>()) {
            if (button->isVisible()
                && (button->text().trimmed().startsWith("Show in ") || button->text().trimmed() == "Show folder")) {
                return true;
            }
        }
        return false;
    };
    const bool finished = watch(exported, seconds * 1000) && exported();
    note("window", finished ? "the export is finished" : "the time is up");
    pause(2500);

    auto chapters = Json::array();
    for (auto index = 0; index < desk.document->count(); ++index) {
        chapters.push_back(live::chapter_json(
            desk.document->chapters()[static_cast<size_t>(index)], desk.document->ids()[static_cast<size_t>(index)]));
    }
    auto file = QFile {result_file};
    test_support::expect_true(file.open(QIODevice::WriteOnly), "the result can be written");
    file.write(QByteArray::fromStdString(Json {{"agent_edits", agent_edits},
        {"exported", finished},
        {"own_cuts", own_cuts},
        {"own_name", own_name},
        {"chapters", chapters},
        {"events", events}}.dump(2)));
}

[[nodiscard]] auto option(const QStringList& arguments, const QString& name, const QString& fallback) -> QString {
    const qsizetype index = arguments.indexOf(name);
    return index >= 0 && index + 1 < arguments.size() ? arguments.at(index + 1) : fallback;
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto folder = QTemporaryDir {};
    // The window reads its settings from here, and not from the settings of whoever runs the test.
    const QByteArray config = folder.filePath("VidChopper.ini").toUtf8();
    auto words = std::vector<char*> {argv, argv + argc};
    auto flag = std::string {"--config"};
    auto config_text = config.toStdString();
    words.push_back(flag.data());
    words.push_back(config_text.data());
    auto count = static_cast<int>(words.size());
    words.push_back(nullptr);
    theme::paint_on_one_thread();
    auto application = QApplication {count, words.data()};
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    theme::apply(application);
    const QStringList arguments = QApplication::arguments();

    if (const QString hosted = option(arguments, "--host", {}); !hosted.isEmpty()) {
        try {
            host(hosted,
                option(arguments, "--result", "result.json"),
                option(arguments, "--frames", {}),
                option(arguments, "--geometry", {}),
                option(arguments, "--seconds", "300").toInt());
        } catch (const std::exception& error) {
            std::cerr << "FAILED: " << error.what() << '\n';
            return 1;
        }
        return 0;
    }

    const QString video = folder.filePath("talk.mp4");
    const ProcessResult made = run_process(ProcessRequest {
        .executable = "ffmpeg",
        .arguments = {"-v",
            "error",
            "-f",
            "lavfi",
            "-i",
            "testsrc2=s=640x360:r=30:d=30",
            "-c:v",
            "libx264",
            "-preset",
            "ultrafast",
            "-pix_fmt",
            "yuv420p",
            qstring_to_utf8(video)},
        .timeout = 60s,
    });
    if (!made.ok()) {
        std::cerr << "FFmpeg is needed for this test: " << made.error_message << '\n';
        return skipped;
    }
    try {
        if (const QString picture = option(arguments, "--picture", {}); !picture.isEmpty()) {
            save_picture(video, picture);
            return 0;
        }
        test_times_are_readable(video);
        test_person_sees_the_edit(video);
        test_typing_survives_an_agent(video);
        test_drag_holds_the_agent(video);
        test_stop_button(video);
        test_everybody_at_once(
            video, option(arguments, "--seconds", "5").toInt(), option(arguments, "--seed", "1").toULongLong());
        measure_paint(video,
            option(arguments, "--edits", "200").toInt(),
            option(arguments, "--size", {}),
            option(arguments, "--within", "1000").toInt());
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
