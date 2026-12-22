#include "mcp_setup_test_support.hpp"
#include "qt/theme.hpp"
#include "qt/ui/agent_dialog.hpp"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>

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

[[nodiscard]] auto button_in(const QWidget& parent, const QString& text) -> QPushButton* {
    for (QPushButton* button : parent.findChildren<QPushButton*>()) {
        if (button->text() == text) {
            return button;
        }
    }
    test_support::fail("no button named " + text.toStdString());
    return nullptr;
}

[[nodiscard]] auto label_in(const QWidget& parent, const QString& name) -> QLabel* {
    for (QLabel* label : parent.findChildren<QLabel*>()) {
        if (label->accessibleName() == name) {
            return label;
        }
    }
    test_support::fail("no label named " + name.toStdString());
    return nullptr;
}

// How many visible labels say this: a sentence that is on the screen twice shows up as two.
[[nodiscard]] auto times_said(const QWidget& parent, const QString& text) -> int {
    auto count = 0;
    for (const QLabel* label : parent.findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(text)) {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] auto status_of(const AgentDialog& dialog, const ClientKind client) -> QString {
    return label_in(*dialog.card(client), "Status")->text();
}

[[nodiscard]] auto offered(const QWidget& parent, const QString& text) -> bool {
    const QPushButton* button = button_in(parent, text);
    return button->isVisible() && button->isEnabled();
}

// Presses a button the way a keyboard user does: focus it and press Space.
auto press(const QWidget& parent, const QString& text) -> void {
    if (!offered(parent, text)) {
        auto shown = QStringList {};
        for (const QLabel* label : parent.window()->findChildren<QLabel*>()) {
            if (label->isVisible()) {
                shown.push_back(label->text());
            }
        }
        test_support::expect_true(false,
            "the button can be pressed: " + text.toStdString()
                + ". The window says: " + shown.join(" | ").toStdString());
    }
    QPushButton* button = button_in(parent, text);
    button->setFocus();
    QTest::keyClick(button, Qt::Key_Space);
}

auto make_ready(Fixture& fixture) -> void {
    static_cast<void>(fixture.world.install_bundle());
    fixture.world.add_claude_desktop();
    fixture.world.add_fake_client("claude");
    write_file(fixture.world.desktop_json(), "{\n  // mine\n  \"theme\": \"dark\"\n}\n");
}

[[nodiscard]] auto open_dialog(const Fixture& fixture) -> std::unique_ptr<AgentDialog> {
    auto dialog = std::make_unique<AgentDialog>(fixture.discovery(), fixture.clients());
    dialog->show();
    test_support::expect_true(wait_until_idle(dialog->controller()), "the first look ends");
    return dialog;
}

// Opening the window reads and shows; it never writes.
auto opening_changes_nothing() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto before = acq_test::snapshot(fixture.world.home);
    const auto dialog = open_dialog(fixture);
    const auto not_registered = QString {"Not registered"};
    test_support::expect_eq(status_of(*dialog, ClientKind::ClaudeCode), not_registered, "Claude Code is ready");
    test_support::expect_eq(status_of(*dialog, ClientKind::ClaudeDesktop), not_registered, "Claude Desktop is ready");
    test_support::expect_eq(status_of(*dialog, ClientKind::Codex), QString {"Not installed"}, "Codex is missing");
    test_support::expect_true(
        !label_in(*dialog, "Server status")->isVisible(), "a server without a problem is not a topic");
    test_support::expect_true(
        label_in(*dialog, "Server")->text().startsWith("Server 1.4.0: "), "its version and path are there to read");
    test_support::expect_true(!label_in(*dialog, "Progress")->isVisible(), "a finished look leaves no progress line");
    const AgentCard& desktop = *dialog->card(ClientKind::ClaudeDesktop);
    test_support::expect_true(!label_in(desktop, "Result")->isVisible(), "no change is shown before it is asked for");
    test_support::expect_true(!offered(*dialog, "Stop"), "nothing to stop");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "no file was written");
    test_support::expect_true(fixture.world.commands().empty(), "no client command ran");
}

// The change is shown first, and made only when it is chosen. All of it works from the keyboard.
auto review_then_register() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto dialog = open_dialog(fixture);
    const AgentCard& desktop = *dialog->card(ClientKind::ClaudeDesktop);

    press(desktop, "Register…");
    test_support::expect_true(wait_until_idle(dialog->controller()), "the preview ends");
    const QString preview = desktop.findChild<QPlainTextEdit*>()->toPlainText();
    test_support::expect_true(
        preview.contains("+++ ") && preview.contains("\"vidchopper\""), "the exact change is shown");
    test_support::expect_true(
        label_in(desktop, "Result")->text().contains("Nothing has been changed"), "and says nothing has been changed");
    test_support::expect_true(label_in(desktop, "Settings file")->text().endsWith("claude_desktop_config.json"),
        "the file it is about is named in full, and only drawn shortened");
    test_support::expect_true(
        !contains(read_file(fixture.world.desktop_json()), "vidchopper"), "the file still has no entry");

    press(desktop, "Cancel");
    test_support::expect_true(!label_in(desktop, "Result")->isVisible(), "Cancel puts the change away");
    test_support::expect_true(
        !contains(read_file(fixture.world.desktop_json()), "vidchopper"), "and the file is untouched");

    press(desktop, "Register…");
    test_support::expect_true(wait_until_idle(dialog->controller()), "the second preview ends");
    press(desktop, "Register with Claude Desktop");
    test_support::expect_true(wait_until_idle(dialog->controller()), "registration ends");
    test_support::expect_true(contains(read_file(fixture.world.desktop_json()), "\"vidchopper\"")
            && contains(read_file(fixture.world.desktop_json()), "// mine"),
        "the entry was added and the comment kept");
    const auto restart_needed = QString {"Registered, restart needed"};
    test_support::expect_eq(status_of(*dialog, ClientKind::ClaudeDesktop), restart_needed, "the status follows");
    test_support::expect_true(label_in(desktop, "Result")->text().startsWith("Registered with Claude Desktop."),
        "the result names what happened");
    test_support::expect_eq(times_said(*dialog, "Quit Claude Desktop"), 1, "the restart steps are said once");
    test_support::expect_true(label_in(desktop, "Previous file")->text().contains("claude_desktop_config.json"),
        "the copy of the previous file is named");
    test_support::expect_true(offered(desktop, "Remove…"), "removing it can be asked for");
    test_support::expect_true(!offered(desktop, "Remove from Claude Desktop"), "and needs its own review");
}

// Stop, and Escape while working, stop the operation; Escape with nothing running closes the window.
auto cancellation() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto before = acq_test::snapshot(fixture.world.home);
    const auto dialog = open_dialog(fixture);
    const AgentCard& desktop = *dialog->card(ClientKind::ClaudeDesktop);

    *fixture.hang_server = true;
    press(desktop, "Register…");
    test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "the check runs");
    test_support::expect_true(!offered(desktop, "Register…") && !offered(*dialog, "Refresh"), "other actions wait");
    press(*dialog, "Stop");
    test_support::expect_true(wait_until_idle(dialog->controller()), "the operation ends");
    const auto cancelled = QString {"Cancelled. Nothing was changed."};
    test_support::expect_eq(label_in(*dialog, "Progress")->text(), cancelled, "the window says so");
    test_support::expect_true(
        !label_in(desktop, "Result")->isVisible(), "a cancelled preview shows and authorizes nothing");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "nothing changed on disk");

    *fixture.server_started = false;
    press(desktop, "Register…");
    test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "runs again");
    QTest::keyClick(dialog.get(), Qt::Key_Escape);
    test_support::expect_true(dialog->isVisible(), "Escape while working does not close the window");
    test_support::expect_true(wait_until_idle(dialog->controller()), "it cancels the operation");

    *fixture.hang_server = false;
    QTest::keyClick(dialog.get(), Qt::Key_Escape);
    test_support::expect_true(!dialog->isVisible(), "Escape with nothing running closes it");
}

// The blocked and conflicting states say what is wrong and offer only what is safe.
auto states() -> void {
    {
        Fixture fixture;
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(), "{}\n");
        const auto dialog = open_dialog(fixture);
        const QLabel* status = label_in(*dialog, "Server status");
        test_support::expect_true(
            status->isVisible() && status->text().contains("Not found"), "a missing server is said at the top");
        test_support::expect_true(!offered(*dialog, "Test the server"), "so it can't be tested");
        test_support::expect_true(
            !offered(*dialog->card(ClientKind::ClaudeDesktop), "Register…"), "and nothing can be registered");
    }
    {
        Fixture fixture;
        static_cast<void>(fixture.world.install_bundle());
        fixture.world.add_claude_desktop();
        write_file(
            fixture.world.desktop_json(), "{\"mcpServers\": {\"vidchopper\": {\"command\": \"/usr/bin/other-tool\"}}}");
        const auto dialog = open_dialog(fixture);
        const AgentCard& desktop = *dialog->card(ClientKind::ClaudeDesktop);
        const auto in_use = QString {"Name already in use"};
        test_support::expect_eq(status_of(*dialog, ClientKind::ClaudeDesktop), in_use, "a conflict is named");
        test_support::expect_true(label_in(desktop, "Details")->isVisible(), "and explained without a click");
        test_support::expect_true(!offered(desktop, "Register…"), "nothing is offered for another program's entry");
    }
    {
        Fixture fixture;
        static_cast<void>(fixture.world.install_bundle());
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(), "{ broken");
        const auto dialog = open_dialog(fixture);
        const auto attention = QString {"Needs attention"};
        test_support::expect_eq(status_of(*dialog, ClientKind::ClaudeDesktop), attention, "a broken file is named");
    }
    {
        Fixture fixture;
        make_ready(fixture);
        const auto dialog = open_dialog(fixture);
        fixture.world.handshake_works = false;
        press(*dialog->card(ClientKind::ClaudeDesktop), "Register…");
        test_support::expect_true(wait_until_idle(dialog->controller()), "the preview ends");
        // The top says what failed and the card says what to do: nothing is said twice.
        test_support::expect_true(label_in(*dialog, "Server status")->text().contains("Server check failed"),
            "a change that stopped at the server check marks the server");
        test_support::expect_eq(times_said(*dialog, "did not run to the end"), 1, "the reason is given once");
    }
}

// Writes one picture per state when VIDCHOPPER_SETUP_SCREENSHOTS names a folder. The pictures are for reading the
// copy; the test passes without them.
auto save(AgentDialog& dialog, const QString& name) -> void {
    const QByteArray folder = qgetenv("VIDCHOPPER_SETUP_SCREENSHOTS");
    if (folder.isEmpty()) {
        return;
    }
    QDir {}.mkpath(QString::fromUtf8(folder));
    QTest::qWait(50);
    test_support::expect_true(
        dialog.grab().save(QString::fromUtf8(folder) + "/" + name + ".png"), "saved " + name.toStdString());
}

auto screenshots() -> void {
    // The pictures show the window as it looks on the machine that draws them, so the fake machine is of that platform.
    const auto platform = current_config_environment().platform;
    {
        Fixture fixture;
        fixture.world.platform = platform;
        const auto dialog = open_dialog(fixture);
        save(*dialog, "1-not-installed");
    }
    {
        Fixture fixture;
        fixture.world.platform = platform;
        static_cast<void>(fixture.world.install_package());
        fixture.world.add_claude_desktop();
        fixture.world.add_fake_client("claude");
        write_file(fixture.world.desktop_json(), "{\n  // mine\n  \"theme\": \"dark\"\n}\n");
        const auto dialog = open_dialog(fixture);
        const AgentCard& desktop = *dialog->card(ClientKind::ClaudeDesktop);
        save(*dialog, "2-ready");
        press(desktop, "Register…");
        test_support::expect_true(wait_until_idle(dialog->controller()), "preview");
        save(*dialog, "3-review");
        press(desktop, "Register with Claude Desktop");
        test_support::expect_true(wait_until_idle(dialog->controller()), "registered");
        save(*dialog, "4-registered");
    }
    {
        Fixture fixture;
        fixture.world.platform = platform;
        static_cast<void>(fixture.world.install_package());
        fixture.world.add_claude_desktop();
        fixture.world.add_fake_client("codex");
        write_file(
            fixture.world.desktop_json(), "{\"mcpServers\": {\"vidchopper\": {\"command\": \"/usr/bin/other-tool\"}}}");
        write_file(fixture.world.codex_toml(), "[mcp_servers.vidchopper]\ncommand = \"/old/VidChopperMCP\"\n");
        const auto dialog = open_dialog(fixture);
        save(*dialog, "5-conflicts");
    }
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QApplication {argc, argv};
    // The window as the app draws it.
    application.setStyle("Fusion");
    theme::apply(application);
    opening_changes_nothing();
    review_then_register();
    cancellation();
    states();
    screenshots();
    return 0;
}
