#include "acquisition/config_text.hpp"
#include "test_support.hpp"

#include <string>
#include <string_view>
#include <vector>

using namespace vidchopper;
using OrderedJson = nlohmann::ordered_json;

namespace {

[[nodiscard]] auto contains(const std::string_view text, const std::string_view needle) -> bool {
    return text.find(needle) != std::string_view::npos;
}

[[nodiscard]] auto entry() -> OrderedJson {
    return OrderedJson {{"command", "/opt/VidChopperMCP"}, {"args", OrderedJson::array()}};
}

const auto servers = std::vector<std::string> {"mcpServers"};

auto json_lookup() -> void {
    const std::string document =
        "{\n  \"theme\": \"dark\",\n  \"mcpServers\": {\n    \"a\": {\"command\": \"x\"},\n    \"a\": {\"command\": \"y\"}\n  }\n}\n";
    const JsonMemberLookup found = json_lookup_member(document, servers, "a");
    test_support::expect_true(found.valid && found.member_exists, "member found");
    test_support::expect_true(contains(found.value_text, "\"y\""), "the last duplicate wins, as in JSON.parse");
    test_support::expect_true(!json_lookup_member(document, servers, "b").member_exists, "missing member");
    test_support::expect_true(!json_lookup_member("{}", servers, "b").parent_exists, "missing parent");
    test_support::expect_true(json_lookup_member("", servers, "b").valid, "an empty document is valid");
    test_support::expect_true(!json_lookup_member("{\"a\": ", servers, "b").valid, "truncated document is invalid");
    test_support::expect_eq(json_lookup_member("{\"a\": , \"b\": 1}", servers, "b").error,
        std::string {"a value is missing at offset 6"},
        "a refused document says what is wrong and where");
    test_support::expect_true(!json_lookup_member("[1]", servers, "b").valid, "an array root is refused");
    test_support::expect_true(
        json_lookup_member("{\"mcpServers\": 3}", servers, "b").parent_not_object, "non-object parent");
    test_support::expect_true(!json_lookup_member("{} x", servers, "b").valid, "content after the root is refused");
    const auto parsed = parse_json_tolerant("{\"command\": \"x\", /* c */ \"args\": [\"a\",],}");
    test_support::expect_true(
        parsed.has_value() && (*parsed)["args"][0] == "a", "comments and trailing commas are read");
}

auto json_insert_into_existing() -> void {
    const std::string before =
        "{\n  // keep me\n  \"theme\": \"dark\",\n  \"mcpServers\": {\n    \"other\": {\n      \"command\": \"npx\" // trailing note\n    }\n  },\n  \"last\": 1\n}\n";
    const TextEditResult edit = json_insert_member(before, servers, "vidchopper", entry());
    test_support::expect_true(edit.ok, "insert: " + edit.error);
    const std::string expected =
        "{\n  // keep me\n  \"theme\": \"dark\",\n  \"mcpServers\": {\n    \"other\": {\n      \"command\": \"npx\" // trailing note\n    },\n"
        "    \"vidchopper\": {\n      \"command\": \"/opt/VidChopperMCP\",\n      \"args\": []\n    }\n  },\n  \"last\": 1\n}\n";
    test_support::expect_eq(edit.text, expected, "everything else is byte for byte what it was");

    // The new text is still what a strict reader accepts, and removing it restores the original exactly.
    const JsonMemberLookup again = json_lookup_member(edit.text, servers, "vidchopper");
    test_support::expect_true(again.member_exists, "the inserted member is found");
    const TextEditResult removed = json_remove_member(edit.text, servers, "vidchopper");
    test_support::expect_true(removed.ok, "remove: " + removed.error);
    // A comment that followed the previous member stays with it; the comma added for the new member goes.
    test_support::expect_true(
        contains(removed.text, "\"command\": \"npx\" // trailing note\n    }\n  },"), "comment kept after remove");
    test_support::expect_true(!contains(removed.text, "vidchopper"), "member removed");
    test_support::expect_true(
        json_insert_member(edit.text, servers, "vidchopper", entry()).error == "The member already exists.",
        "no duplicate");
}

auto json_shapes() -> void {
    // Empty and missing documents.
    const TextEditResult created = json_insert_member("", servers, "vidchopper", entry());
    test_support::expect_eq(created.text,
        std::string {
            "{\n  \"mcpServers\": {\n    \"vidchopper\": {\n      \"command\": \"/opt/VidChopperMCP\",\n      \"args\": []\n    }\n  }\n}\n"},
        "a new document");
    // Missing mcpServers in an existing document.
    const TextEditResult added = json_insert_member("{\n  \"theme\": \"dark\"\n}\n", servers, "vidchopper", entry());
    test_support::expect_true(
        added.ok && contains(added.text, "\"theme\": \"dark\",\n  \"mcpServers\": {\n    \"vidchopper\""),
        "mcpServers created beside other keys");
    // Empty mcpServers.
    const TextEditResult filled = json_insert_member("{\"mcpServers\": {}}", servers, "vidchopper", entry());
    test_support::expect_true(filled.ok
            && contains(
                filled.text, "{\"mcpServers\": {\"vidchopper\": {\"command\":\"/opt/VidChopperMCP\",\"args\":[]}}}"),
        "single line object stays on one line");
    // Tabs and CRLF are followed.
    const std::string tabbed = "{\r\n\t\"mcpServers\": {\r\n\t\t\"other\": {}\r\n\t}\r\n}\r\n";
    const TextEditResult tab = json_insert_member(tabbed, servers, "vidchopper", entry());
    test_support::expect_true(
        tab.ok && contains(tab.text, "\t\t\"other\": {},\r\n\t\t\"vidchopper\": {\r\n\t\t\t\"command\""),
        "tabs and CRLF are kept");
    test_support::expect_true(
        !contains(tab.text, "\n\n") && tab.text.find('\n') == tab.text.find("\r\n") + 1, "line endings are not mixed");
    // A trailing comma after the last member stays in the file's style.
    const TextEditResult trailing =
        json_insert_member("{\n  \"mcpServers\": {\n    \"other\": {},\n  }\n}\n", servers, "vidchopper", entry());
    test_support::expect_true(trailing.ok && contains(trailing.text, "\"other\": {},\n    \"vidchopper\": {")
            && contains(trailing.text, "    },\n  }\n}"),
        "trailing comma style kept");
    // A BOM stays at the start.
    const TextEditResult bom =
        json_insert_member("\xEF\xBB\xBF{\n  \"mcpServers\": {}\n}\n", servers, "vidchopper", entry());
    test_support::expect_true(bom.ok && bom.text.starts_with("\xEF\xBB\xBF{"), "BOM kept");
    // Problems are reported, never edited around.
    test_support::expect_true(
        !json_insert_member("{\"mcpServers\": []}", servers, "vidchopper", entry()).ok, "non-object parent refused");
    test_support::expect_true(
        !json_insert_member("{ nope }", servers, "vidchopper", entry()).ok, "invalid JSON refused");
    test_support::expect_true(!json_remove_member("{}", servers, "vidchopper").ok, "removing a missing member fails");
}

auto json_removals() -> void {
    const std::string two =
        "{\n  \"mcpServers\": {\n    \"vidchopper\": {\n      \"command\": \"x\"\n    },\n    \"other\": {\n      \"command\": \"y\"\n    }\n  }\n}\n";
    const TextEditResult first = json_remove_member(two, servers, "vidchopper");
    test_support::expect_eq(first.text,
        std::string {"{\n  \"mcpServers\": {\n    \"other\": {\n      \"command\": \"y\"\n    }\n  }\n}\n"},
        "first member removed with its lines");
    const std::string last =
        "{\n  \"mcpServers\": {\n    \"other\": {\n      \"command\": \"y\"\n    },\n    \"vidchopper\": {\n      \"command\": \"x\"\n    }\n  }\n}\n";
    const TextEditResult second = json_remove_member(last, servers, "vidchopper");
    test_support::expect_eq(second.text,
        std::string {"{\n  \"mcpServers\": {\n    \"other\": {\n      \"command\": \"y\"\n    }\n  }\n}\n"},
        "last member removed with the comma before it");
    const TextEditResult only =
        json_remove_member("{\n  \"mcpServers\": {\n    \"vidchopper\": {}\n  }\n}\n", servers, "vidchopper");
    test_support::expect_eq(
        only.text, std::string {"{\n  \"mcpServers\": {\n  }\n}\n"}, "the only member leaves an empty object");
    const TextEditResult inline_member =
        json_remove_member("{\"mcpServers\": {\"a\": 1, \"vidchopper\": {}, \"b\": 2}}", servers, "vidchopper");
    test_support::expect_eq(
        inline_member.text, std::string {"{\"mcpServers\": {\"a\": 1, \"b\": 2}}"}, "inline member removed");
    const TextEditResult inline_last =
        json_remove_member("{\"mcpServers\": {\"a\": 1, \"vidchopper\": {}}}", servers, "vidchopper");
    test_support::expect_eq(
        inline_last.text, std::string {"{\"mcpServers\": {\"a\": 1}}"}, "inline last member removed");
}

auto toml_lookup() -> void {
    const std::string text =
        "# top comment\nmodel = \"gpt\"  # inline\n\n[mcp_servers.other]\ncommand = \"npx\"\nargs = [\"-y\", \"x\"]\n\n"
        "[mcp_servers.vidchopper]\ncommand = 'C:\\Program Files\\VidChopper\\VidChopperMCP.exe'\nargs = [\n  \"--a\", # note\n  \"b c\",\n]\nstartup_timeout_sec = 30\n\n"
        "[mcp_servers.vidchopper.env]\nX = \"1\"\n\n[other]\nx = 1\n";
    const TomlServerLookup found = toml_lookup_server(text, "vidchopper");
    test_support::expect_true(found.found && !found.unsupported_shape && found.has_command, "entry found");
    test_support::expect_eq(
        found.command, std::string {"C:\\Program Files\\VidChopper\\VidChopperMCP.exe"}, "literal string");
    test_support::expect_eq(found.args, std::vector<std::string> {"--a", "b c"}, "multi-line array with comments");
    test_support::expect_true(!toml_lookup_server(text, "missing").found, "missing entry");
    test_support::expect_true(
        toml_lookup_server("[mcp_servers]\nvidchopper = { command = \"x\" }\n", "vidchopper").unsupported_shape,
        "inline entry is not edited");
    test_support::expect_true(
        toml_lookup_server("mcp_servers.vidchopper.command = \"x\"\n", "vidchopper").unsupported_shape,
        "dotted entry is not edited");
    test_support::expect_true(
        toml_lookup_server("[mcp_servers.\"vidchopper\"]\ncommand = \"x\"\n", "vidchopper").found, "quoted key");
    // A header-looking line inside a multi-line string is not a header.
    const std::string tricky = "note = \"\"\"\n[mcp_servers.vidchopper]\n\"\"\"\n";
    test_support::expect_true(
        !toml_lookup_server(tricky, "vidchopper").found, "multi-line string content is not a table");
    const TomlServerLookup escaped =
        toml_lookup_server("[mcp_servers.vidchopper]\ncommand = \"C:\\\\x\\u00e9\\\"q\"\n", "vidchopper");
    test_support::expect_eq(escaped.command, std::string {"C:\\x\xC3\xA9\"q"}, "basic string escapes");
    // A file that ends inside a value is not valid TOML; a table appended to it would not be a table.
    test_support::expect_true(
        toml_lookup_server(tricky + "x = \"\"\"open\n", "vidchopper").malformed, "open multi-line string");
    test_support::expect_true(toml_lookup_server("a = [\n  1,\n", "vidchopper").malformed, "open array");
    test_support::expect_true(toml_lookup_server("a = { b = 1\n", "vidchopper").malformed, "open inline table");
    test_support::expect_true(!toml_lookup_server(text, "vidchopper").malformed, "a complete file is not malformed");
    test_support::expect_true(
        !toml_lookup_server("[a]\n  [b]\n[[c]]\nx = [1, 2]\n", "vidchopper").malformed, "headers are balanced");
}

auto toml_edits() -> void {
    const std::string before =
        "# top comment\nmodel = \"gpt\"  # inline\n\n[mcp_servers.other]\ncommand = \"npx\"  # why\n";
    const TextEditResult added = toml_append_server(before, "vidchopper", "/opt/VidChopperMCP", {});
    test_support::expect_eq(added.text,
        before + "\n[mcp_servers.vidchopper]\ncommand = '/opt/VidChopperMCP'\nargs = []\n",
        "appended after everything, comments untouched");
    const TextEditResult again = toml_remove_server(added.text, "vidchopper");
    test_support::expect_eq(again.text, before, "removing restores the original exactly");

    const TextEditResult no_newline = toml_append_server("a = 1", "vidchopper", "/x y/VidChopperMCP", {"--a"});
    test_support::expect_eq(no_newline.text,
        std::string {"a = 1\n\n[mcp_servers.vidchopper]\ncommand = '/x y/VidChopperMCP'\nargs = ['--a']\n"},
        "file without a final newline");
    test_support::expect_eq(toml_append_server("", "vidchopper", "/x", {}).text,
        std::string {"[mcp_servers.vidchopper]\ncommand = '/x'\nargs = []\n"},
        "empty file");
    const TextEditResult crlf = toml_append_server("a = 1\r\n", "vidchopper", "/x", {});
    test_support::expect_true(
        crlf.text == "a = 1\r\n\r\n[mcp_servers.vidchopper]\r\ncommand = '/x'\r\nargs = []\r\n", "CRLF kept");
    test_support::expect_eq(toml_string("it's"), std::string {"\"it's\""}, "a quote forces a basic string");
    test_support::expect_eq(
        toml_string("a\\b\"c"), std::string {"'a\\b\"c'"}, "backslashes are literal in a literal string");
    test_support::expect_eq(toml_string("tab\there"), std::string {"'tab\there'"}, "tab allowed in literal strings");
    test_support::expect_eq(toml_string("line\nbreak"), std::string {"\"line\\nbreak\""}, "newline escaped");

    // Removal takes the table and its sub-tables, even when other tables sit between them.
    const std::string middle =
        "[a]\nx = 1\n\n[mcp_servers.vidchopper]\ncommand = \"x\"\nargs = [\n  \"p\",\n]\n\n[mcp_servers.other]\ncommand = \"y\"\n\n[mcp_servers.vidchopper.env]\nK = \"v\"\n\n[z]\nq = 2\n";
    const TextEditResult removed = toml_remove_server(middle, "vidchopper");
    test_support::expect_eq(removed.text,
        std::string {"[a]\nx = 1\n\n[mcp_servers.other]\ncommand = \"y\"\n\n[z]\nq = 2\n"},
        "table, multi-line array and sub-table removed");
    test_support::expect_true(!toml_remove_server("[a]\nx = 1\n", "vidchopper").ok, "removing a missing entry fails");
    test_support::expect_true(!toml_remove_server("mcp_servers.vidchopper.command = \"x\"\n", "vidchopper").ok,
        "dotted entries are not edited");
}

auto diffs() -> void {
    test_support::expect_eq(unified_diff("a\n", "a\n", "x", "y"), std::string {}, "equal texts have no diff");
    const std::string diff = unified_diff("1\n2\n3\n4\n5\n6\n7\n", "1\n2\n3\n4\nnew\n5\n6\n7\n", "before", "after");
    test_support::expect_eq(diff,
        std::string {"--- before\n+++ after\n@@ -2,6 +2,7 @@\n 2\n 3\n 4\n+new\n 5\n 6\n 7\n"},
        "one hunk with three lines of context");
    const std::string removal = unified_diff("a\nb\n", "a\n", "x", "y");
    test_support::expect_eq(removal, std::string {"--- x\n+++ y\n@@ -1,2 +1,1 @@\n a\n-b\n"}, "removal");
    test_support::expect_true(contains(unified_diff("a", "a\nb\n", "x", "y"), "\\ No newline at end of file"),
        "missing final newline is marked");
}

} // namespace

auto main() -> int {
    json_lookup();
    json_insert_into_existing();
    json_shapes();
    json_removals();
    toml_lookup();
    toml_edits();
    diffs();
    return 0;
}
