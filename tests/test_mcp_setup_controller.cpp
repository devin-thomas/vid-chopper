#include "mcp_setup_test_support.hpp"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QThread>

#include <memory>
#include <string>

using namespace vidchopper;
using acq_test::contains;
using setup_test::Fixture;
using setup_test::wait_until;
using setup_test::wait_until_idle;
using test_process_support::read_file;
using test_process_support::write_file;

namespace {

[[nodiscard]] auto desktop_state(const McpSetupController& controller) -> SetupClientState {
    for (const ClientView& row : controller.view().clients) {
        if (row.kind == ClientKind::ClaudeDesktop) {
            return row.state;
        }
    }
    test_support::fail("the view has no Claude Desktop row");
    return SetupClientState::ClientMissing;
}

auto make_ready(Fixture& fixture) -> void {
    static_cast<void>(fixture.world.install_bundle());
    fixture.world.add_claude_desktop();
    write_file(fixture.world.desktop_json(), "{\n  // mine\n  \"theme\": \"dark\"\n}\n");
}

// Looking changes nothing: refreshing reads and runs --version and --describe only.
auto refresh_only_reads() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto before = acq_test::snapshot(fixture.world.home);
    auto controller = McpSetupController {fixture.discovery(), fixture.clients()};
    test_support::expect_true(!controller.has_status() && !controller.busy(), "nothing runs until asked");

    auto started = QSignalSpy {&controller, &McpSetupController::operation_started};
    auto finished = QSignalSpy {&controller, &McpSetupController::operation_finished};
    test_support::expect_true(controller.refresh(), "a refresh starts");
    test_support::expect_true(controller.busy() && !controller.refresh(), "and a second request is refused while busy");
    test_support::expect_true(wait_until_idle(controller), "the refresh ends");
    test_support::expect_eq(started.count(), 1, "one start signal");
    test_support::expect_eq(finished.count(), 1, "one finish signal");
    test_support::expect_true(controller.has_status() && controller.view().clients.size() == 3, "the view is filled");
    test_support::expect_true(controller.view().server.state == ServerState::Found, "the bundle is found");
    test_support::expect_eq(acq_test::snapshot(fixture.world.home).size(), before.size(), "no file appeared");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "no file changed");
    test_support::expect_true(fixture.world.commands().empty(), "no client command ran");
}

// Registering needs a preview of that change, and a refresh takes the permission away again.
auto apply_needs_a_preview() -> void {
    Fixture fixture;
    make_ready(fixture);
    auto controller = McpSetupController {fixture.discovery(), fixture.clients()};
    static_cast<void>(controller.refresh());
    test_support::expect_true(wait_until_idle(controller), "refreshed");
    const std::string original = read_file(fixture.world.desktop_json());

    test_support::expect_true(!controller.can_apply(ClientKind::ClaudeDesktop), "nothing is authorized yet");
    test_support::expect_true(!controller.apply(ClientKind::ClaudeDesktop), "apply is refused without a preview");
    test_support::expect_true(!controller.busy(), "and starts nothing");
    test_support::expect_eq(read_file(fixture.world.desktop_json()), original, "so the file is untouched");

    test_support::expect_true(controller.preview(ClientKind::ClaudeDesktop), "a preview starts");
    test_support::expect_true(wait_until_idle(controller), "the preview ends");
    const SetupOperationReport& previewed = controller.last_report();
    test_support::expect_true(previewed.operation == SetupOperation::Preview && previewed.result.has_value()
            && previewed.result->ok && !previewed.result->changed && contains(previewed.result->preview, "+++ "),
        "the preview shows a diff and changes nothing");
    test_support::expect_eq(read_file(fixture.world.desktop_json()), original, "the preview wrote nothing");
    test_support::expect_true(controller.can_apply(ClientKind::ClaudeDesktop), "now the change is authorized");

    static_cast<void>(controller.refresh());
    test_support::expect_true(wait_until_idle(controller), "refreshed again");
    test_support::expect_true(!controller.can_apply(ClientKind::ClaudeDesktop), "a refresh withdraws the permission");

    static_cast<void>(controller.preview(ClientKind::ClaudeDesktop));
    test_support::expect_true(wait_until_idle(controller), "previewed again");
    test_support::expect_true(controller.apply(ClientKind::ClaudeDesktop), "apply starts");
    test_support::expect_true(wait_until_idle(controller), "and ends");
    const SetupOperationReport& applied = controller.last_report();
    test_support::expect_true(applied.result.has_value() && applied.result->changed && applied.result->restart_needed,
        "the entry was written and a restart is needed");
    test_support::expect_true(contains(read_file(fixture.world.desktop_json()), "\"vidchopper\"")
            && contains(read_file(fixture.world.desktop_json()), "// mine"),
        "the entry is in the file and the user's comment survived");
    test_support::expect_true(desktop_state(controller) == SetupClientState::RestartNeeded,
        "the screen's state says registered, restart needed");
    test_support::expect_true(!controller.can_apply(ClientKind::ClaudeDesktop), "and the permission was used up");

    // Removing is the same two steps.
    test_support::expect_true(!controller.apply(ClientKind::ClaudeDesktop), "no removal without its own preview");
    static_cast<void>(controller.preview(ClientKind::ClaudeDesktop));
    test_support::expect_true(wait_until_idle(controller), "removal previewed");
    test_support::expect_true(contains(controller.last_report().result->headline, "remove the vidchopper entry"),
        "the preview is of a removal");
    static_cast<void>(controller.apply(ClientKind::ClaudeDesktop));
    test_support::expect_true(wait_until_idle(controller), "removal done");
    const std::string after_removal = read_file(fixture.world.desktop_json());
    test_support::expect_true(!contains(after_removal, "vidchopper") && contains(after_removal, "// mine")
            && contains(after_removal, "\"theme\": \"dark\""),
        "only the vidchopper entry went; the comment and the setting stayed");
    test_support::expect_true(desktop_state(controller) == SetupClientState::RestartNeeded,
        "and Claude Desktop has to be restarted to notice");
}

// Cancelling during the server check stops the child, writes nothing and leaves the screen as it was.
auto cancel_writes_nothing() -> void {
    Fixture fixture;
    make_ready(fixture);
    auto controller = McpSetupController {fixture.discovery(), fixture.clients()};
    static_cast<void>(controller.refresh());
    test_support::expect_true(wait_until_idle(controller), "refreshed");
    const std::string original = read_file(fixture.world.desktop_json());
    const auto before = acq_test::snapshot(fixture.world.home);
    const SetupView view_before = controller.view();

    *fixture.hang_server = true;
    test_support::expect_true(controller.preview(ClientKind::ClaudeDesktop), "a preview starts");
    test_support::expect_true(
        wait_until([&fixture]() -> bool { return *fixture.server_started; }), "the server check is running");
    controller.cancel();
    test_support::expect_true(wait_until_idle(controller), "the cancelled preview ends");
    test_support::expect_true(controller.last_report().cancelled && !controller.last_report().result.has_value(),
        "the report says cancelled and keeps no result");
    test_support::expect_true(!controller.can_apply(ClientKind::ClaudeDesktop), "no permission came from it");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "nothing changed on disk");
    test_support::expect_eq(controller.view().clients.size(), view_before.clients.size(), "the view is unchanged");
    test_support::expect_true(desktop_state(controller) == view_before.clients[1].state, "including the states");
    test_support::expect_eq(read_file(fixture.world.desktop_json()), original, "the file is untouched");

    // A registration cancelled the same way leaves no entry, no backup and no note about a restart.
    *fixture.hang_server = false;
    static_cast<void>(controller.preview(ClientKind::ClaudeDesktop));
    test_support::expect_true(wait_until_idle(controller), "a real preview");
    *fixture.hang_server = true;
    *fixture.server_started = false;
    test_support::expect_true(controller.apply(ClientKind::ClaudeDesktop), "apply starts");
    test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "check running");
    controller.cancel();
    test_support::expect_true(wait_until_idle(controller), "the cancelled registration ends");
    test_support::expect_true(controller.last_report().cancelled, "it reports cancelled");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "no entry, no backup, nothing");
    test_support::expect_true(desktop_state(controller) == SetupClientState::NotRegistered, "still not registered");
    test_support::expect_true(controller.can_apply(ClientKind::ClaudeDesktop),
        "the preview is still the user's authorization, because nothing changed");

    // And the same request works once the server answers.
    *fixture.hang_server = false;
    test_support::expect_true(controller.apply(ClientKind::ClaudeDesktop), "retried");
    test_support::expect_true(wait_until_idle(controller), "ends");
    test_support::expect_true(desktop_state(controller) == SetupClientState::RestartNeeded, "registered");
}

// A server that fails its check is reported as that, and nothing is written.
auto a_failing_server_is_not_registered() -> void {
    Fixture fixture;
    make_ready(fixture);
    auto controller = McpSetupController {fixture.discovery(), fixture.clients()};
    static_cast<void>(controller.refresh());
    test_support::expect_true(wait_until_idle(controller), "refreshed");
    const std::string original = read_file(fixture.world.desktop_json());

    test_support::expect_true(controller.check_server(), "a check starts");
    test_support::expect_true(wait_until_idle(controller), "and ends");
    test_support::expect_true(controller.view().server.state == ServerState::CheckPassed, "a healthy server passes");

    fixture.world.handshake_works = false;
    static_cast<void>(controller.check_server());
    test_support::expect_true(wait_until_idle(controller), "the check ends");
    test_support::expect_true(controller.view().server.state == ServerState::CheckFailed
            && controller.last_report().server_check.has_value() && !controller.last_report().server_check->ok,
        "a server that does not answer fails the check");

    static_cast<void>(controller.preview(ClientKind::ClaudeDesktop));
    test_support::expect_true(wait_until_idle(controller), "preview ends");
    test_support::expect_true(controller.last_report().result.has_value() && !controller.last_report().result->ok
            && controller.last_report().result->server_check_failed,
        "a preview with a failing server says so");
    test_support::expect_true(!controller.can_apply(ClientKind::ClaudeDesktop), "and authorizes nothing");
    test_support::expect_eq(read_file(fixture.world.desktop_json()), original, "nothing was written");
}

// Closing the screen while an operation runs ends the operation and does not touch freed memory.
auto destroying_while_busy_is_safe() -> void {
    Fixture fixture;
    make_ready(fixture);
    {
        auto controller = std::make_unique<McpSetupController>(fixture.discovery(), fixture.clients());
        static_cast<void>(controller->refresh());
        test_support::expect_true(wait_until_idle(*controller), "refreshed");
        *fixture.hang_server = true;
        static_cast<void>(controller->check_server());
        test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "running");
        controller.reset();
    }
    // The detached worker was told to stop; give it time to finish and deliver to nobody before the fixture goes.
    test_support::expect_true(*fixture.server_started, "it had started");
    QThread::msleep(200);
    QCoreApplication::processEvents();
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QCoreApplication {argc, argv};
    refresh_only_reads();
    apply_needs_a_preview();
    cancel_writes_nothing();
    a_failing_server_is_not_registered();
    destroying_while_busy_is_safe();
    return 0;
}
