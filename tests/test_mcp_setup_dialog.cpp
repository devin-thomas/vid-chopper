#include "mcp_setup_test_support.hpp"
#include "qt/dark_palette.hpp"
#include "qt/ui/fact_rows.hpp"
#include "qt/ui/mcp_setup_dialog.hpp"

#include <QApplication>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTest>

#include <algorithm>
#include <filesystem>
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

[[nodiscard]] auto button_named(const McpSetupDialog& dialog, const QString& text) -> QPushButton* {
    for (QPushButton* button : dialog.findChildren<QPushButton*>()) {
        if (button->text().remove('&') == text) {
            return button;
        }
    }
    test_support::fail("no button named " + text.toStdString());
    return nullptr;
}

[[nodiscard]] auto label_with_name(const McpSetupDialog& dialog, const QString& name) -> QLabel* {
    for (QLabel* label : dialog.findChildren<QLabel*>()) {
        if (label->accessibleName() == name) {
            return label;
        }
    }
    test_support::fail("no label named " + name.toStdString());
    return nullptr;
}

// The value shown beside a caption such as "Path"; the first visible one, or
// nothing.
[[nodiscard]] auto fact_value(const McpSetupDialog& dialog, const QString& caption) -> QString {
    for (const QLabel* label : dialog.findChildren<QLabel*>()) {
        const auto* elided = dynamic_cast<const ElidedLabel*>(label);
        if (elided != nullptr && elided->isVisible() && elided->accessibleName() == caption) {
            return elided->value();
        }
    }
    return {};
}

// How many visible labels say this: a sentence that is on the screen twice
// shows up as two.
[[nodiscard]] auto times_said(const McpSetupDialog& dialog, const QString& text) -> int {
    auto count = 0;
    for (const QLabel* label : dialog.findChildren<QLabel*>()) {
        if (label->isVisible() && label->text().contains(text)) {
            ++count;
        }
    }
    return count;
}

[[nodiscard]] auto table_of(const McpSetupDialog& dialog) -> QTableWidget* {
    return dialog.findChild<QTableWidget*>();
}

[[nodiscard]] auto status_of(const McpSetupDialog& dialog, const int row) -> QString {
    return table_of(dialog)->item(row, 1)->text();
}

// The brightest pixel of a widget as drawn: the colour of its text, for a button on a dark background.
[[nodiscard]] auto brightest_pixel(QWidget& widget) -> int {
    const QImage picture = widget.grab().toImage();
    auto brightest = 0;
    for (auto y = 0; y < picture.height(); ++y) {
        for (auto x = 0; x < picture.width(); ++x) {
            brightest = std::max(brightest, qGray(picture.pixel(x, y)));
        }
    }
    return brightest;
}

// Presses a button the way a keyboard user does: focus it and press Space.
auto press(McpSetupDialog& dialog, const QString& text) -> void {
    QPushButton* button = button_named(dialog, text);
    test_support::expect_true(button->isEnabled(), "the button can be pressed: " + text.toStdString());
    button->setFocus();
    QTest::keyClick(button, Qt::Key_Space);
}

auto make_ready(Fixture& fixture) -> void {
    static_cast<void>(fixture.world.install_bundle());
    fixture.world.add_claude_desktop();
    fixture.world.add_fake_client("claude");
    write_file(fixture.world.desktop_json(), "{\n  // mine\n  \"theme\": \"dark\"\n}\n");
}

[[nodiscard]] auto open_dialog(const Fixture& fixture) -> std::unique_ptr<McpSetupDialog> {
    auto dialog = std::make_unique<McpSetupDialog>(fixture.discovery(), fixture.clients());
    dialog->show();
    test_support::expect_true(wait_until_idle(dialog->controller()), "the first look ends");
    return dialog;
}

// Opening the screen reads and shows; it never writes.
auto opening_changes_nothing() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto before = acq_test::snapshot(fixture.world.home);
    const auto dialog = open_dialog(fixture);
    test_support::expect_eq(table_of(*dialog)->rowCount(), 3, "a row for each client");
    test_support::expect_eq(status_of(*dialog, 0), QString {"Not registered"}, "Claude Code is ready");
    test_support::expect_eq(status_of(*dialog, 1), QString {"Not registered"}, "Claude Desktop is ready");
    test_support::expect_eq(status_of(*dialog, 2), QString {"Not installed"}, "Codex is not installed");
    test_support::expect_true(!label_with_name(*dialog, "MCP server status")->isVisible(),
        "a found server has no bare status line, its path and version say so");
    test_support::expect_true(!fact_value(*dialog, "Path").isEmpty() && fact_value(*dialog, "Version") == "1.4.0",
        "the server is shown by its path and version");
    test_support::expect_true(!label_with_name(*dialog, "MCP server details")->isVisible(),
        "nothing else is said about an install that has no problem");
    test_support::expect_true(
        !label_with_name(*dialog, "Operation status")->isVisible(), "a finished refresh leaves no status line");
    test_support::expect_true(!label_with_name(*dialog, "Result")->isVisible(), "no change section before a preview");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "no file was written");
    test_support::expect_true(fixture.world.commands().empty(), "no client command ran");
    test_support::expect_true(!button_named(*dialog, "Register")->isEnabled(), "Register waits for a preview");
    test_support::expect_true(button_named(*dialog, "Preview change")->isEnabled(), "Preview is available");
    test_support::expect_true(!button_named(*dialog, "Cancel operation")->isVisible(), "nothing to cancel");
    test_support::expect_true(fact_value(*dialog, "Configuration").endsWith(".claude.json"),
        "the configuration path is kept whole, and only drawn elided");
}

// Everything can be done from the keyboard: choose a client with the arrows,
// preview and register with Space.
auto keyboard_operation() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto dialog = open_dialog(fixture);
    QTableWidget* table = table_of(*dialog);
    table->setFocus();
    test_support::expect_true(dialog->selected_client() == ClientKind::ClaudeCode, "it starts on the first client");
    QTest::keyClick(table, Qt::Key_Down);
    test_support::expect_true(dialog->selected_client() == ClientKind::ClaudeDesktop, "Down moves to the next client");
    test_support::expect_true(contains(label_with_name(*dialog, "Selected client details")->text().toStdString(),
                                  "Registering adds one entry named vidchopper"),
        "and the details follow");
    test_support::expect_true(!label_with_name(*dialog, "Result")->isVisible(), "there is no Change section yet");

    press(*dialog, "Preview change");
    test_support::expect_true(wait_until_idle(dialog->controller()), "the preview ends");
    const QString preview = dialog->findChild<QPlainTextEdit*>()->toPlainText();
    test_support::expect_true(
        preview.contains("+++ ") && preview.contains("\"vidchopper\""), "the diff of the exact change is shown");
    test_support::expect_true(label_with_name(*dialog, "Result")->text().contains("Nothing has been changed"),
        "and says nothing has been changed");
    test_support::expect_true(!read_file(fixture.world.desktop_json()).empty()
            && !contains(read_file(fixture.world.desktop_json()), "vidchopper"),
        "the file still has no entry");
    test_support::expect_true(
        button_named(*dialog, "Register")->isEnabled(), "after the preview, Register is available");

    // Moving to another client takes the preview away, and with it the
    // permission.
    table->setFocus();
    QTest::keyClick(table, Qt::Key_Up);
    test_support::expect_true(!button_named(*dialog, "Register")->isEnabled(), "Claude Code was not previewed");
    QTest::keyClick(table, Qt::Key_Down);
    test_support::expect_true(button_named(*dialog, "Register")->isEnabled(), "back on the previewed client");

    press(*dialog, "Register");
    test_support::expect_true(wait_until_idle(dialog->controller()), "registration ends");
    test_support::expect_true(contains(read_file(fixture.world.desktop_json()), "\"vidchopper\"")
            && contains(read_file(fixture.world.desktop_json()), "// mine"),
        "the entry was added and the comment kept");
    test_support::expect_eq(status_of(*dialog, 1), QString {"Registered, restart needed"}, "the table says so");
    test_support::expect_true(label_with_name(*dialog, "Result")->text().startsWith("Registered with Claude Desktop."),
        "the result names what happened");
    test_support::expect_true(
        !button_named(*dialog, "Remove entry")->isEnabled(), "Remove entry needs its own preview");
    test_support::expect_eq(times_said(*dialog, "Quit Claude Desktop"), 1, "the restart steps are said once");
    test_support::expect_true(!label_with_name(*dialog, "Operation status")->isVisible(), "there is no \"Done.\" line");
    test_support::expect_true(fact_value(*dialog, "Previous file").contains("claude_desktop_config.json"),
        "the copy of the previous file is a path row");
}

// Cancel, and Escape while working, stop the operation; Escape with nothing
// running closes the screen.
auto cancellation() -> void {
    Fixture fixture;
    make_ready(fixture);
    const auto before = acq_test::snapshot(fixture.world.home);
    const auto dialog = open_dialog(fixture);
    dialog->select_client(ClientKind::ClaudeDesktop);

    *fixture.hang_server = true;
    press(*dialog, "Preview change");
    test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "the check runs");
    test_support::expect_true(button_named(*dialog, "Cancel operation")->isEnabled(), "Cancel is available");
    test_support::expect_true(
        !button_named(*dialog, "Preview change")->isEnabled() && !button_named(*dialog, "Refresh")->isEnabled(),
        "other actions wait");
    press(*dialog, "Cancel operation");
    test_support::expect_true(wait_until_idle(dialog->controller()), "the operation ends");
    test_support::expect_true(label_with_name(*dialog, "Operation status")->text() == "Cancelled. Nothing was changed.",
        "the status line says cancelled");
    test_support::expect_true(!button_named(*dialog, "Cancel operation")->isVisible(), "and Cancel goes away again");
    test_support::expect_true(
        !button_named(*dialog, "Register")->isEnabled(), "a cancelled preview authorizes nothing");
    test_support::expect_true(acq_test::snapshot(fixture.world.home) == before, "nothing changed on disk");

    *fixture.server_started = false;
    press(*dialog, "Preview change");
    test_support::expect_true(wait_until([&fixture]() -> bool { return *fixture.server_started; }), "runs again");
    QTest::keyClick(dialog.get(), Qt::Key_Escape);
    test_support::expect_true(dialog->isVisible(), "Escape while working does not close the screen");
    test_support::expect_true(wait_until_idle(dialog->controller()), "it cancels the operation");
    test_support::expect_true(
        label_with_name(*dialog, "Operation status")->text() == "Cancelled. Nothing was changed.", "and says so");

    *fixture.hang_server = false;
    QTest::keyClick(dialog.get(), Qt::Key_Escape);
    test_support::expect_true(!dialog->isVisible(), "Escape with nothing running closes it");
}

// The blocked and conflicting states say what is wrong and offer only what is
// safe.
auto states() -> void {
    {
        Fixture fixture;
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(), "{}\n");
        const auto dialog = open_dialog(fixture);
        test_support::expect_true(
            label_with_name(*dialog, "MCP server status")->text() == "Not found", "no server is found");
        test_support::expect_true(!button_named(*dialog, "Preview change")->isEnabled()
                && !button_named(*dialog, "Check server")->isEnabled(),
            "so nothing can be previewed or checked");
        dialog->select_client(ClientKind::ClaudeDesktop);
        test_support::expect_true(label_with_name(*dialog, "Selected client details")->text().contains("was not found"),
            "and the client's details say why");
    }
    {
        Fixture fixture;
        static_cast<void>(fixture.world.install_bundle());
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(),
            "{\"mcpServers\": {\"vidchopper\": {\"command\": "
            "\"/usr/bin/other-tool\"}}}");
        const auto dialog = open_dialog(fixture);
        test_support::expect_eq(status_of(*dialog, 1), QString {"Name already in use"}, "a conflict is named");
        dialog->select_client(ClientKind::ClaudeDesktop);
        test_support::expect_true(
            !button_named(*dialog, "Preview change")->isEnabled() && !button_named(*dialog, "Register")->isEnabled(),
            "nothing is offered for another program's entry");
        test_support::expect_true(
            brightest_pixel(*button_named(*dialog, "Register")) < brightest_pixel(*button_named(*dialog, "Refresh")),
            "a button that does nothing is drawn dimmer than one that works");
    }
    {
        Fixture fixture;
        static_cast<void>(fixture.world.install_bundle());
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(), "{ broken");
        const auto dialog = open_dialog(fixture);
        test_support::expect_eq(status_of(*dialog, 1), QString {"Needs attention"}, "an unreadable file is named");
    }
}

// Writes one picture per state when VIDCHOPPER_SETUP_SCREENSHOTS names a
// folder. The pictures are for reading the copy; the test passes without them.
auto save(McpSetupDialog& dialog, const QString& name) -> void {
    const QByteArray folder = qgetenv("VIDCHOPPER_SETUP_SCREENSHOTS");
    if (folder.isEmpty()) {
        return;
    }
    QDir {}.mkpath(QString::fromUtf8(folder));
    test_support::expect_true(
        dialog.grab().save(QString::fromUtf8(folder) + "/" + name + ".png"), "saved " + name.toStdString());
}

// The pictures show the screen as it looks on the machine that draws them, so the fake machine is of that platform.
auto make_ready_here(Fixture& fixture) -> void {
    static_cast<void>(fixture.world.install_package());
    fixture.world.add_claude_desktop();
    fixture.world.add_fake_client("claude");
    write_file(fixture.world.desktop_json(), "{\n  // mine\n  \"theme\": \"dark\"\n}\n");
}

auto screenshots() -> void {
    {
        Fixture fixture;
        fixture.world.platform = current_config_environment().platform;
        const auto dialog = open_dialog(fixture);
        save(*dialog, "1-not-installed");
    }
    {
        Fixture fixture;
        fixture.world.platform = current_config_environment().platform;
        make_ready_here(fixture);
        const auto dialog = open_dialog(fixture);
        dialog->select_client(ClientKind::ClaudeDesktop);
        save(*dialog, "2-ready");
        press(*dialog, "Preview change");
        test_support::expect_true(wait_until_idle(dialog->controller()), "preview");
        save(*dialog, "3-ready-preview");
        press(*dialog, "Register");
        test_support::expect_true(wait_until_idle(dialog->controller()), "registered");
        save(*dialog, "4-registered");
    }
    {
        Fixture fixture;
        fixture.world.platform = current_config_environment().platform;
        static_cast<void>(fixture.world.install_package());
        fixture.world.add_claude_desktop();
        fixture.world.add_fake_client("claude");
        fixture.world.add_fake_client("codex");
        write_file(fixture.world.desktop_json(),
            "{\"mcpServers\": {\"vidchopper\": {\"command\": "
            "\"/usr/bin/other-tool\"}}}");
        write_file(fixture.world.codex_toml(), "[mcp_servers.vidchopper]\ncommand = \"/old/VidChopperMCP\"\n");
        const auto dialog = open_dialog(fixture);
        dialog->select_client(ClientKind::ClaudeDesktop);
        save(*dialog, "5-conflict");
        dialog->select_client(ClientKind::Codex);
        save(*dialog, "6-conflict-other-install");
    }
    {
        Fixture fixture;
        fixture.world.platform = current_config_environment().platform;
        make_ready_here(fixture);
        const auto dialog = open_dialog(fixture);
        dialog->select_client(ClientKind::ClaudeDesktop);
        fixture.world.handshake_works = false;
        press(*dialog, "Preview change");
        test_support::expect_true(wait_until_idle(dialog->controller()), "preview");
        // The server section says what failed and the change section says what to do: nothing is said twice.
        test_support::expect_true(label_with_name(*dialog, "MCP server status")->text() == "Server check failed",
            "a change that stopped at the server check marks the server");
        test_support::expect_eq(times_said(*dialog, "did not run to the end"), 1, "the reason is given once");
        save(*dialog, "7-server-check-failed");
    }
    {
        Fixture fixture;
        fixture.world.platform = current_config_environment().platform;
        static_cast<void>(fixture.world.install_package());
        fixture.world.add_claude_desktop();
        write_file(fixture.world.desktop_json(), "{ broken");
        const auto dialog = open_dialog(fixture);
        dialog->select_client(ClientKind::ClaudeDesktop);
        save(*dialog, "8-needs-attention");
    }
}

} // namespace

auto main(int argc, char* argv[]) -> int {
    auto application = QApplication {argc, argv};
    // The screen as the app draws it.
    application.setStyle("Fusion");
    apply_dark_palette(application);
    opening_changes_nothing();
    keyboard_operation();
    cancellation();
    states();
    screenshots();
    return 0;
}
