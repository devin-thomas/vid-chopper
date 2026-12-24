// The MCP tools that work in an open window, over the real connection to a scripted window.
#include "live_window_support.hpp"
#include "mcp/window_runs.hpp"
#include "mcp/window_tools.hpp"
#include "mcp_run_support.hpp"

#include <iostream>
#include <string>
#include <vector>

using namespace vidchopper;
using mcp_test::Json;

namespace {

struct Fixture {
    Fixture() {
        world.add_source("talk.mp4", "6.0");
        world.add_source("other.mp4", "6.0");
        mcp_test::write_file(root.path() / "talk.mp4", "video");
        mcp_test::write_file(root.path() / "other.mp4", "video");
        harness = mcp_test::make_run_harness(world, root.path());
        harness->context->windows->set_name("Claude Code");
        window.emplace(talk());
        test_support::expect_eq(window->problem, std::string {}, "the scripted window opens");
    }

    [[nodiscard]] auto talk() const -> std::string {
        return path_to_utf8(root.path() / "talk.mp4");
    }
    [[nodiscard]] auto other() const -> std::string {
        return path_to_utf8(root.path() / "other.mp4");
    }
    // Every reply has to match the schema that the tool advertises.
    [[nodiscard]] auto call(const std::string_view name, const Json& arguments) const -> Json {
        const Json result = mcp_test::call_run_tool(*harness, name, arguments);
        mcp_test::expect_conforms(*harness, name, result);
        return result["structuredContent"];
    }
    // A real window can be open on this computer too, so the scripted one is always named.
    [[nodiscard]] auto here(Json arguments = Json::object()) const -> Json {
        arguments["window"] = live_test::own_process_id();
        return arguments;
    }
    [[nodiscard]] static auto error(const Json& result) -> std::string {
        return result["ok"].get<bool>() ? std::string {} : result["error"]["code"].get<std::string>();
    }

    mcp_test::TempDir root {"window"};
    mcp_test::FakeMediaWorld world;
    std::unique_ptr<mcp_test::RunHarness> harness;
    std::optional<live_test::ScriptedWindow> window;
};

auto test_read_edit_undo() -> void {
    auto fixture = Fixture {};
    const Json read = fixture.call("get_window", fixture.here());
    test_support::expect_eq(read["data"]["source"].get<std::string>(), fixture.talk(), "the window is read");
    test_support::expect_eq(read["data"]["chapters"].size(), size_t {3}, "with its chapters");
    const std::string first = read["data"]["chapters"][0]["id"].get<std::string>();
    const Json operations = Json::array({Json {{"op", "rename"}, {"id", first}, {"name", "Intro"}},
        Json {{"op", "split"}, {"at", "00:00:05.000"}, {"name", "Outro"}}});
    const Json edit = fixture.call("edit_chapters",
        fixture.here(
            Json {{"base_revision", read["data"]["revision"]}, {"label", "Name them"}, {"operations", operations}}));
    test_support::expect_eq(Fixture::error(edit), std::string {}, "an edit works");
    test_support::expect_true(edit["data"]["shown"].get<bool>(), "and was shown");
    test_support::expect_eq(fixture.window->chapters().size(), size_t {4}, "the window has the new chapter");
    test_support::expect_true(
        fixture.window->agent_names() == std::vector<std::string> {"Claude Code"}, "the window knows who is here");

    fixture.window->rename_first("Mine");
    const Json stale = fixture.call("edit_chapters",
        fixture.here(Json {{"base_revision", edit["data"]["revision"]},
            {"operations", Json::array({Json {{"op", "rename"}, {"id", first}, {"name", "Agent"}}})}}));
    test_support::expect_eq(Fixture::error(stale), std::string {"EDIT_CONFLICT"}, "the person's edit is safe");
    test_support::expect_true(!stale["error"]["hint"].get<std::string>().empty(), "the agent is told what to do");
    test_support::expect_eq(fixture.window->chapters()[0].name, std::string {"Mine"}, "and nothing changed");
    test_support::expect_eq(Fixture::error(fixture.call("undo_edit", fixture.here())),
        std::string {"NOTHING_TO_UNDO"},
        "an agent does not undo the person");

    const Json now = fixture.call("get_window", fixture.here());
    static_cast<void>(fixture.call("edit_chapters",
        fixture.here(Json {{"base_revision", now["data"]["revision"]},
            {"operations", Json::array({Json {{"op", "remove"}, {"id", first}}})}})));
    const Json undo = fixture.call("undo_edit", fixture.here());
    test_support::expect_eq(undo["data"]["chapters"].size(), size_t {4}, "its own edit it can take back");
    const Json shown = fixture.call("show_chapter", fixture.here(Json {{"chapter", first}, {"edge", "end"}}));
    test_support::expect_eq(shown["data"]["selected"].get<std::string>(), first, "a chapter can be shown");
}

auto test_waiting_and_errors() -> void {
    auto fixture = Fixture {};
    const Json read = fixture.call("get_window", fixture.here());
    auto person = std::jthread {[&fixture]() {
        std::this_thread::sleep_for(std::chrono::milliseconds {100});
        fixture.window->rename_first("Mine");
    }};
    const Json waited = fixture.call(
        "get_window", fixture.here(Json {{"since_revision", read["data"]["revision"]}, {"wait_seconds", 20}}));
    test_support::expect_true(waited["data"]["changed"].get<bool>(), "a wait ends with the person's edit");
    test_support::expect_eq(
        waited["data"]["chapters"][0]["name"].get<std::string>(), std::string {"Mine"}, "and brings it");

    test_support::expect_eq(Fixture::error(fixture.call("get_window", Json {{"window", "1"}})),
        std::string {"NO_WINDOW"},
        "a window that is not there");
    test_support::expect_eq(Fixture::error(fixture.call("get_window", Json {{"source", fixture.other()}})),
        std::string {"NO_WINDOW"},
        "a video that is not open");
    test_support::expect_eq(
        Fixture::error(fixture.call("open_in_window", fixture.here(Json {{"source", fixture.other()}}))),
        std::string {"UNSAVED_CHANGES"},
        "unsaved edits are not dropped");
    fixture.window->stop_agents();
    test_support::expect_eq(Fixture::error(fixture.call("get_window", fixture.here())),
        std::string {"AGENTS_STOPPED"},
        "Stop keeps agents out");
}

auto test_saving_and_opening() -> void {
    auto fixture = Fixture {};
    fixture.window->rename_first("Mine");
    const Json read = fixture.call("get_window", fixture.here());
    auto chapters = Json::array();
    for (const Json& chapter : read["data"]["chapters"]) {
        chapters.push_back(Json {{"name", chapter["name"]}, {"start", chapter["start"]}, {"end", chapter["end"]}});
    }
    const std::string file = path_to_utf8(fixture.root.path() / "talk.chapters.json");
    test_support::expect_eq(
        Fixture::error(fixture.call("save_chapter_file", Json {{"path", file}, {"chapters", chapters}})),
        std::string {},
        "the chapters can be saved");
    test_support::expect_true(!fixture.window->unsaved(), "and the window knows it");
    const Json opened = fixture.call("open_in_window", fixture.here(Json {{"source", fixture.other()}}));
    test_support::expect_eq(Fixture::error(opened), std::string {}, "then another video can be opened");
    test_support::expect_true(!opened["data"]["started_app"].get<bool>(), "in the same window");
}

auto test_window_chapters_in_other_tools() -> void {
    auto fixture = Fixture {};
    fixture.window->rename_first("Mine");
    const Json valid =
        fixture.call("validate_chapters", Json {{"source", fixture.talk()}, {"chapter_source", {{"kind", "window"}}}});
    test_support::expect_true(valid["data"]["valid"].get<bool>(), "the window's chapters can be checked");
    test_support::expect_eq(
        valid["data"]["chapters"][0]["name"].get<std::string>(), std::string {"Mine"}, "as they are now");
    const Json plan = fixture.call("plan_export",
        Json {{"jobs", Json::array({Json {{"source", fixture.talk()}, {"chapter_source", {{"kind", "window"}}}}})}});
    test_support::expect_eq(Fixture::error(plan), std::string {}, "and planned");
    const Json missing =
        fixture.call("validate_chapters", Json {{"source", fixture.other()}, {"chapter_source", {{"kind", "window"}}}});
    test_support::expect_eq(Fixture::error(missing), std::string {"NO_WINDOW"}, "only for the video that is open");
}

auto test_export_in_the_window() -> void {
    auto fixture = Fixture {};
    const std::string folder = path_to_utf8(fixture.root.path() / "clips");
    const auto job = [&fixture](const Json& chapter_source) -> Json {
        return Json {{"source", fixture.talk()}, {"chapter_source", chapter_source}};
    };
    Json first = job(Json {{"kind", "window"}});
    first["output_directory"] = folder;
    first["settings"] = Json {{"encoder", "x264"}, {"crf", 20}};
    const Json started = fixture.call("start_export", Json {{"jobs", Json::array({first})}});
    test_support::expect_eq(Fixture::error(started), std::string {}, "the export starts");
    test_support::expect_true(started["data"]["run"]["in_window"].get<bool>(), "in the window");
    test_support::expect_true(
        fixture.window->last_output == Json {{"directory", folder}, {"encoder", "x264"}, {"crf", 20}},
        "with the folder and settings of the call, not " + fixture.window->last_output.dump());
    const std::string run_id = started["data"]["run_id"].get<std::string>();
    const Json running = fixture.call("get_export_status", Json {{"run_id", run_id}});
    test_support::expect_eq(running["data"]["state"].get<std::string>(), std::string {"running"}, "it is followed");
    test_support::expect_eq(
        Fixture::error(fixture.call("edit_chapters",
            fixture.here(Json {{"base_revision", fixture.call("get_window", fixture.here())["data"]["revision"]},
                {"operations", Json::array({Json {{"op", "remove"}, {"id", "c1"}}})}}))),
        std::string {"EXPORTING"},
        "nothing changes during an export");

    auto person = std::jthread {[&fixture, &folder]() {
        std::this_thread::sleep_for(std::chrono::milliseconds {100});
        for (const char* const name : {"One", "Two", "Three"}) {
            mcp_test::write_file(path_from_utf8(folder) / (std::string {name} + ".mp4"), "FAKECLIP 2000");
        }
        fixture.window->finish_export("succeeded");
    }};
    const Json ended = fixture.call("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 20}});
    test_support::expect_true(ended["data"]["terminal"].get<bool>(), "the wait ends with the export");
    const Json result = fixture.call("get_export_result", Json {{"run_id", run_id}});
    test_support::expect_eq(result["data"]["run"]["state"].get<std::string>(), std::string {"succeeded"}, "it worked");
    test_support::expect_eq(result["data"]["segments"].size(), size_t {3}, "three clips");
    test_support::expect_eq(result["data"]["manifests"].size(), size_t {1}, "and a manifest");
    const Json listed = fixture.call("list_export_jobs", Json::object());
    test_support::expect_eq(listed["data"]["runs"][0]["run_id"].get<std::string>(), run_id, "it is listed");

    // The same chapters given another way go to the window too; other chapters do not.
    auto chapters = Json::array();
    for (const ChapterSegment& chapter : fixture.window->chapters()) {
        chapters.push_back(vidchopper::mcp::chapter_json(chapter));
    }
    Json same = job(Json {{"kind", "inline"}, {"chapters", chapters}});
    same["output_directory"] = path_to_utf8(fixture.root.path() / "second");
    const Json second = fixture.call("start_export", Json {{"jobs", Json::array({same})}});
    test_support::expect_true(second["data"]["run"]["in_window"].get<bool>(), "the same chapters run in the window");
    const std::string second_id = second["data"]["run_id"].get<std::string>();
    const Json cancelled = fixture.call("cancel_export", Json {{"run_id", second_id}});
    test_support::expect_true(cancelled["data"]["cancel_accepted"].get<bool>(), "the window's export can be cancelled");
    test_support::expect_eq(
        fixture.call("get_export_status", Json {{"run_id", second_id}})["data"]["state"].get<std::string>(),
        std::string {"cancelled"},
        "and ends as cancelled");

    chapters[0]["name"] = "Different";
    Json different = job(Json {{"kind", "inline"}, {"chapters", chapters}});
    different["output_directory"] = path_to_utf8(fixture.root.path() / "third");
    const Json third = fixture.call("start_export", Json {{"jobs", Json::array({different})}});
    test_support::expect_eq(
        Fixture::error(third), std::string {"WINDOW_DIFFERS"}, "clips the person does not expect are not made");
    same["output_directory"] = path_to_utf8(fixture.root.path() / "fourth");
    const Json fourth = fixture.call("start_export", Json {{"jobs", Json::array({same})}, {"in_background", true}});
    test_support::expect_true(!fourth["data"]["run"]["in_window"].get<bool>(), "the background can be asked for");
}

// Planning first is what the server tells an agent to do, so a plan of the window's chapters has to run there.
auto test_export_a_plan_in_the_window() -> void {
    auto fixture = Fixture {};
    const auto plan_for = [&fixture](const Json& chapter_source, const char* const folder) -> Json {
        return fixture.call("plan_export",
            Json {{"jobs",
                Json::array({Json {{"source", fixture.talk()},
                    {"chapter_source", chapter_source},
                    {"settings", Json {{"crf", 21}}},
                    {"output_directory", path_to_utf8(fixture.root.path() / folder)}}})}});
    };
    const auto start = [&fixture](const Json& plan, const bool in_background = false) -> Json {
        auto arguments = Json {{"plan_id", plan["data"]["plan_id"]}};
        if (in_background) {
            arguments["in_background"] = true;
        }
        return fixture.call("start_export", arguments);
    };
    const Json plan = plan_for(Json {{"kind", "window"}}, "clips");
    const Json started = start(plan);
    test_support::expect_eq(Fixture::error(started), std::string {}, "the plan starts");
    test_support::expect_true(started["data"]["run"]["in_window"].get<bool>(), "in the window");
    const Json output = fixture.window->last_output;
    test_support::expect_eq(output["directory"].get<std::string>(),
        path_to_utf8(fixture.root.path() / "clips"),
        "in the folder of the plan");
    test_support::expect_eq(output["planned"]["crf"].get<int>(), 21, "with the settings of the plan");
    test_support::expect_eq(
        output["planned"]["encoder"].get<int>(), static_cast<int>(EncoderKind::X264), "and the encoder it names");
    fixture.window->finish_export("succeeded");

    const Json stale = plan_for(Json {{"kind", "window"}}, "stale");
    auto other = Json::array();
    for (const ChapterSegment& chapter : fixture.window->chapters()) {
        other.push_back(vidchopper::mcp::chapter_json(chapter));
    }
    const Json renamed = fixture.call("edit_chapters",
        fixture.here(Json {{"base_revision", fixture.call("get_window", fixture.here())["data"]["revision"]},
            {"operations", Json::array({Json {{"op", "rename"}, {"id", "c1"}, {"name", "Changed since"}}})}}));
    test_support::expect_eq(Fixture::error(renamed), std::string {}, "a chapter changes after the plan");
    test_support::expect_eq(
        Fixture::error(start(stale)), std::string {"PLAN_STALE"}, "a plan of chapters that are gone does not run");
    test_support::expect_eq(Fixture::error(start(stale, true)), std::string {}, "unless the background is asked for");

    const Json inline_plan = plan_for(Json {{"kind", "inline"}, {"chapters", other}}, "inline");
    test_support::expect_eq(Fixture::error(start(inline_plan)),
        std::string {"WINDOW_DIFFERS"},
        "nor are they from a plan of other chapters");
    test_support::expect_true(
        !start(inline_plan, true)["data"]["run"]["in_window"].get<bool>(), "unless the background is asked for");
}

// An agent once took a cut that the person had just moved for a mistake, and exported its own version.
auto test_changes_by_the_person_are_pointed_out() -> void {
    auto fixture = Fixture {};
    const Json job = Json {{"jobs",
        Json::array({Json {{"source", fixture.talk()},
            {"chapter_source", {{"kind", "window"}}},
            {"output_directory", path_to_utf8(fixture.root.path() / "clips")}}})}};
    // What the plan says about changes. It has other warnings too.
    const auto told = [&fixture, &job]() -> std::string {
        const Json plan = fixture.call("plan_export", job);
        for (const Json& warning : plan["warnings"]) {
            if (warning.get<std::string>().starts_with("The window changed")) {
                return warning.get<std::string>();
            }
        }
        return {};
    };
    const Json read = fixture.call("get_window", fixture.here());
    test_support::expect_eq(told(), std::string {}, "nothing changed yet");
    fixture.window->rename_first("Mine");
    const std::string warning = told();
    test_support::expect_true(
        warning.find("the person: Rename") != std::string::npos, "the plan says what the person changed: " + warning);
    test_support::expect_eq(told(), std::string {}, "once");
    const Json seen = fixture.call("get_window", fixture.here())["data"]["chapters"];
    test_support::expect_true(seen[0].value("edited_by_person", false) && !seen[1].contains("edited_by_person"),
        "the chapter the person named is marked");

    const Json edit = fixture.call("edit_chapters",
        fixture.here(Json {{"base_revision", read["data"]["revision"]},
            {"operations", Json::array({Json {{"op", "rename"}, {"id", "c2"}, {"name", "Other"}}})}}));
    test_support::expect_eq(edit["data"]["changes_by_others"][0]["by"].get<std::string>(),
        std::string {"person"},
        "an edit beside the person's change names it");
}

auto test_window_closed_during_export() -> void {
    auto fixture = Fixture {};
    const Json started = fixture.call("start_export",
        Json {{"jobs",
            Json::array({Json {{"source", fixture.talk()},
                {"chapter_source", {{"kind", "window"}}},
                {"output_directory", path_to_utf8(fixture.root.path() / "clips")}}})}});
    const std::string run_id = started["data"]["run_id"].get<std::string>();
    fixture.window.reset();
    const auto begin = std::chrono::steady_clock::now();
    const Json ended = fixture.call("get_export_status", Json {{"run_id", run_id}, {"wait_seconds", 20}});
    test_support::expect_eq(ended["data"]["state"].get<std::string>(), std::string {"failed"}, "it has failed");
    test_support::expect_true(
        std::chrono::steady_clock::now() - begin < std::chrono::seconds {1}, "which is known within a second");
}

auto test_frames() -> void {
    auto fixture = Fixture {};
    // The fake world has no FFmpeg that draws, so only the rules around it are checked here.
    test_support::expect_eq(Fixture::error(fixture.call("get_frames", fixture.here())),
        std::string {"INVALID_ARGUMENT"},
        "frames need a time or a cut");
    test_support::expect_eq(Fixture::error(fixture.call(
                                "get_frames", fixture.here(Json {{"cuts", Json::array({Json {{"chapter", "c99"}}})}}))),
        std::string {"INVALID_ARGUMENT"},
        "and a chapter that is there");
    fixture.window->frames = false;
    test_support::expect_eq(
        Fixture::error(fixture.call("get_frames", fixture.here(Json {{"at", Json::array({"00:00:01.000"})}}))),
        std::string {"FRAMES_OFF"},
        "the person can turn them off");
}

auto test_names() -> void {
    test_support::expect_eq(
        mcp::agent_display_name("claude-code 2.1.0"), std::string {"Claude Code"}, "a known client has its own name");
    test_support::expect_eq(
        mcp::agent_display_name("my_little-agent 1"), std::string {"My Little Agent"}, "another one is made readable");
    test_support::expect_eq(mcp::agent_display_name(""), std::string {"An agent"}, "and none is called so");
}

} // namespace

auto main() -> int {
    try {
        test_read_edit_undo();
        test_waiting_and_errors();
        test_saving_and_opening();
        test_window_chapters_in_other_tools();
        test_export_in_the_window();
        test_export_a_plan_in_the_window();
        test_changes_by_the_person_are_pointed_out();
        test_window_closed_during_export();
        test_frames();
        test_names();
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
