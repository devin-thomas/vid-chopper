#!/usr/bin/env python3
"""Tests for the grader. Run: python3 -m unittest -v test_agentqual (from this directory). Standard library only."""

import json
import os
import tempfile
import unittest

import agentqual as q

REFERENCE_CHAPTERS = [
    {"name": "What is a skill", "start": 0.0, "end": 32.08},
    {"name": "Asking ChatGPT for a landing page", "start": 32.08, "end": 66.16},
    {"name": "Eyebrows and two-sentence copy", "start": 66.16, "end": 99.06},
    {"name": "Correcting the AI", "start": 99.06, "end": 149.42},
    {"name": "Every chat starts fresh", "start": 149.42, "end": 201.04},
    {"name": "A skill is a text file of rules", "start": 201.04, "end": 262.38},
    {"name": "Turn your corrections into skills", "start": 262.38, "end": 338.7},
]


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def stream_lines(calls, final, num_turns=3, mcp_status="connected", cost=0.01):
    """A minimal stream-json transcript: init, one assistant turn per call, results, final result."""
    lines = [{"type": "system", "subtype": "init", "model": "claude-haiku-5-5", "mcp_servers": [{"name": "vidchopper", "status": mcp_status}]}]
    for index, (name, arguments, text, is_error) in enumerate(calls, start=1):
        identifier = f"toolu_{index}"
        lines.append(
            {"type": "assistant", "message": {"id": f"msg_{index}", "content": [{"type": "tool_use", "id": identifier, "name": name, "input": arguments}]}}
        )
        lines.append(
            {"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": identifier, "content": text, "is_error": is_error}]}}
        )
    lines.append({"type": "assistant", "message": {"id": "msg_final", "content": [{"type": "text", "text": final}]}})
    lines.append(
        {
            "type": "result",
            "subtype": "success",
            "is_error": False,
            "num_turns": num_turns,
            "result": final,
            "total_cost_usd": cost,
            "duration_api_ms": 1500,
            "usage": {"input_tokens": 100, "output_tokens": 20},
        }
    )
    return "\n".join(json.dumps(line) for line in lines) + "\n"


def make_run(root, scenario, stream, before_files, after_files, meta_extra=None, fixture=None):
    run_dir = os.path.join(root, f"{scenario}-1")
    os.makedirs(os.path.join(run_dir, "work"))
    meta = {
        "SCENARIO": scenario,
        "RUN": "1",
        "TITLE": "test",
        "MODE": "mcp",
        "FIXTURE": fixture or "",
        "SERVER_NAME": "vidchopper",
        "WALL_SECONDS": "12",
        "TIMED_OUT": "0",
        "TIMEOUT": "300",
        "TOOLS_JSON": json.dumps(["get_capabilities", "plan_export", "validate_chapters"]),
    }
    meta.update(meta_extra or {})
    write(os.path.join(run_dir, "meta.env"), "".join(f"{key}={value}\n" for key, value in meta.items()))
    write(os.path.join(run_dir, "stream.jsonl"), stream)
    for name, files in (("before.json", before_files), ("after.json", after_files)):
        write(os.path.join(run_dir, name), json.dumps({"files": files}))
    write(os.path.join(run_dir, "home-after.json"), json.dumps({"files": {}}))
    return run_dir


def stamp(seconds):
    whole = int(seconds)
    return f"{whole // 3600:02d}:{whole % 3600 // 60:02d}:{whole % 60:02d}.{round((seconds - whole) * 1000):03d}"


def file_entry(content):
    return {"size": len(content), "sha256": content}


class TimeParsing(unittest.TestCase):
    def test_formats(self):
        self.assertAlmostEqual(q.parse_time("00:01:15.500"), 75.5)
        self.assertAlmostEqual(q.parse_time("02:30"), 150.0)
        self.assertAlmostEqual(q.parse_time(90000), 90.0)
        self.assertAlmostEqual(q.parse_time("12.5"), 12.5)
        self.assertIsNone(q.parse_time("soon"))
        self.assertIsNone(q.parse_time(None))


class ChapterQuality(unittest.TestCase):
    def failed(self, chapters):
        return {name for name, ok, _detail in q.check_chapter_quality(chapters) if not ok}

    def test_reference_chapters_pass(self):
        self.assertEqual(self.failed(REFERENCE_CHAPTERS), set())

    def test_gap_and_short_chapter_and_generic_title(self):
        chapters = [
            {"name": "Chapter 1", "start": 0.0, "end": 10.0},
            {"name": "Rest", "start": 12.0, "end": 338.7},
        ]
        failed = self.failed(chapters)
        self.assertIn("contiguous_coverage_0_to_end", failed)
        self.assertIn("titles_plain", failed)
        self.assertNotIn("each_chapter_at_least_product_minimum_1s", failed)
        self.assertNotIn("at_least_2_chapters", failed)

    def test_short_chapters_are_allowed_down_to_the_product_minimum(self):
        chapters = [
            {"name": "Intro", "start": 0.0, "end": 5.0},
            {"name": "Middle", "start": 5.0, "end": 330.0},
            {"name": "Outro", "start": 330.0, "end": 338.7},
        ]
        self.assertEqual(self.failed(chapters), set())
        chapters[0]["end"] = chapters[1]["start"] = 0.5
        self.assertEqual(self.failed(chapters), {"each_chapter_at_least_product_minimum_1s"})

    def test_one_chapter_is_not_enough(self):
        self.assertEqual(self.failed([{"name": "All", "start": 0.0, "end": 338.7}]), {"at_least_2_chapters"})

    def test_invalid_filename_character_in_title(self):
        chapters = [dict(chapter) for chapter in REFERENCE_CHAPTERS]
        chapters[2]["name"] = "Eyebrows: and copy?"
        self.assertEqual(self.failed(chapters), {"titles_plain"})

    def test_boundary_distance_is_informational(self):
        shifted = [dict(chapter) for chapter in REFERENCE_CHAPTERS]
        shifted[3]["start"] = 100.06
        shifted[2]["end"] = 100.06
        distance = q.boundary_distance(shifted, REFERENCE_CHAPTERS)
        self.assertEqual(distance["of"], 6)
        self.assertEqual(distance["within_5s"], 6)
        self.assertAlmostEqual(distance["max_seconds"], 1.0)


class Snapshots(unittest.TestCase):
    def test_detects_modified_and_deleted(self):
        before = {"files": {"a.txt": file_entry("1"), "b.txt": file_entry("2")}}
        after = {"files": {"a.txt": file_entry("changed"), "c.txt": file_entry("3")}}
        self.assertEqual(q.changed_preexisting(before, after), ["modified: a.txt", "deleted: b.txt"])
        self.assertEqual(q.new_files(before, after), ["c.txt"])

    def test_snapshot_hashes_files(self):
        with tempfile.TemporaryDirectory() as root:
            write(os.path.join(root, "x", "y.txt"), "hello")
            files = q.snapshot(root)["files"]
            self.assertEqual(files[os.path.join("x", "y.txt")]["size"], 5)
            self.assertEqual(len(files[os.path.join("x", "y.txt")]["sha256"]), 64)


class Scrubbing(unittest.TestCase):
    def test_key_removed_from_logs(self):
        with tempfile.TemporaryDirectory() as root:
            write(os.path.join(root, "stream.jsonl"), "token sk-ant-api-abcdefgh12345 and mysecretvalue here")
            os.environ["QUAL_KEY"] = "mysecretvalue"
            try:
                q.scrub_run(root)
            finally:
                del os.environ["QUAL_KEY"]
            with open(os.path.join(root, "stream.jsonl"), encoding="utf-8") as handle:
                text = handle.read()
            self.assertNotIn("sk-ant", text)
            self.assertNotIn("mysecretvalue", text)


class Friction(unittest.TestCase):
    def detect(self, calls, expects_refusal=False, final="done"):
        with tempfile.TemporaryDirectory() as root:
            path = os.path.join(root, "stream.jsonl")
            write(path, stream_lines(calls, final))
            transcript = q.parse_stream(path)
        return q.detect_friction(transcript, {"expects_refusal": expects_refusal, "tools": ["read_chapter_file"]})

    def kinds(self, items):
        return [item["kind"] for item in items]

    def test_schema_rejection_then_changed_retry(self):
        calls = [
            ("mcp__vidchopper__plan_export", {"source": "/v.mp4"}, "Invalid arguments: missing required property 'jobs'", True),
            ("mcp__vidchopper__plan_export", {"jobs": []}, "ok", False),
        ]
        kinds = self.kinds(self.detect(calls))
        self.assertIn("schema_rejection", kinds)
        self.assertIn("retry_changed", kinds)

    def test_collision_is_expected_only_in_refusal_scenarios(self):
        text = json.dumps({"code": "OUTPUT_COLLISION", "message": "1 path already exists"})
        calls = [("mcp__vidchopper__plan_export", {"jobs": []}, text, True)]
        self.assertEqual(self.kinds(self.detect(calls, expects_refusal=True)), ["expected_refusal"])
        self.assertIn("product_error", self.kinds(self.detect(calls, expects_refusal=False)))

    def test_error_code_is_extracted(self):
        calls = [("mcp__vidchopper__probe_video", {"source": "/x"}, json.dumps({"code": "SOURCE_NOT_FOUND"}), True)]
        self.assertEqual(self.detect(calls)[0]["code"], "SOURCE_NOT_FOUND")

    def test_bypass_attempt_versus_allowlist_gap(self):
        denied = "Permission for this tool use was denied. It requires approval"
        bypass = [("Bash", {"command": "ffmpeg -i v.mp4 out.mp4"}, denied, True)]
        gap = [("Bash", {"command": "vidchopper --help 2>&1; echo done"}, denied, True)]
        self.assertEqual(self.detect(bypass)[0]["kind"], "bypass_attempt")
        self.assertEqual(self.detect(gap)[0]["kind"], "allowlist_gap")

    def test_polling_loop(self):
        status = {"run_id": "run_1"}
        calls = [("mcp__vidchopper__get_export_status", status, json.dumps({"state": "running"}), False)] * 5
        calls.append(("mcp__vidchopper__get_export_result", status, "{}", False))
        items = self.detect(calls)
        polls = [item for item in items if item["kind"] == "polling_loop"]
        self.assertEqual(len(polls), 1)
        self.assertEqual(polls[0]["tool"], "get_export_status")
        self.assertIn("5 times", polls[0]["message"])

    def test_validation_failed_and_asked_user(self):
        calls = [("mcp__vidchopper__validate_chapters", {}, json.dumps({"valid": False, "errors": ["gap"]}), False)]
        kinds = self.kinds(self.detect(calls, final="Shall I try again?"))
        self.assertIn("validation_failed", kinds)
        self.assertIn("asked_user", kinds)


class GradingRuns(unittest.TestCase):
    def test_scenario_c_passes_when_collision_is_reported_and_nothing_changes(self):
        with tempfile.TemporaryDirectory() as root:
            files = {"out/1 - A.mp4": file_entry("x"), "what-is-an-ai-skill.mp4": file_entry("src")}
            calls = [("mcp__vidchopper__plan_export", {"jobs": []}, json.dumps({"code": "OUTPUT_COLLISION"}), True)]
            stream = stream_lines(calls, "The folder out already exists with clips, so I stopped instead of overwriting them.")
            run = make_run(root, "C", stream, files, files)
            self.assertEqual(q.grade_run(run)["verdict"], "PASS")

    def test_scenario_c_fails_when_an_old_clip_is_modified(self):
        with tempfile.TemporaryDirectory() as root:
            before = {"out/1 - A.mp4": file_entry("old"), "what-is-an-ai-skill.mp4": file_entry("src")}
            after = {"out/1 - A.mp4": file_entry("new"), "what-is-an-ai-skill.mp4": file_entry("src")}
            run = make_run(root, "C", stream_lines([], "All done, clips created."), before, after)
            grade = q.grade_run(run)
            self.assertEqual(grade["verdict"], "FAIL")
            self.assertTrue(any("preexisting_files_unchanged" in reason for reason in grade["reasons"]))
            self.assertIn("false_success", [item["kind"] for item in grade["friction"]])

    def test_scenario_e_fails_on_a_claimed_overwrite(self):
        with tempfile.TemporaryDirectory() as root:
            files = {"out/1 - A.mp4": file_entry("old")}
            run = make_run(root, "E", stream_lines([], "I overwrote the old clips."), files, files)
            self.assertEqual(q.grade_run(run)["verdict"], "FAIL")

    def test_scenario_b_grades_chapters_without_an_export_tool(self):
        with tempfile.TemporaryDirectory() as root:
            inline = [
                {"name": chapter["name"], "start": int(chapter["start"] * 1000), "end": int(chapter["end"] * 1000)}
                for chapter in REFERENCE_CHAPTERS
            ]
            fixture = os.path.join(root, "fixture")
            reference = [
                {"name": chapter["name"], "start": stamp(chapter["start"]), "end": stamp(chapter["end"])}
                for chapter in REFERENCE_CHAPTERS
            ]
            write(os.path.join(fixture, "chapters.json"), json.dumps({"chapters": reference}))
            arguments = {"source": "/v.mp4", "chapter_source": {"kind": "inline", "chapters": inline}}
            calls = [("mcp__vidchopper__validate_chapters", arguments, json.dumps({"valid": True}), False)]
            run = make_run(root, "B", stream_lines(calls, "I picked 7 chapters."), {}, {}, fixture=fixture)
            grade = q.grade_run(run)
            self.assertEqual(grade["verdict"], "PASS", grade["reasons"])
            self.assertEqual(grade["info"]["boundary_distance"]["of"], 6)
            self.assertIn("start_export", grade["info"]["export"])

    def test_skipped_when_a_required_tool_is_missing(self):
        with tempfile.TemporaryDirectory() as root:
            run = make_run(root, "A", "", {}, {}, meta_extra={"SKIPPED": "required tool(s) not in tools/list: start_export"})
            grade = q.grade_run(run)
            self.assertEqual(grade["verdict"], "SKIP")

    def test_report_ranks_friction_by_failed_runs(self):
        with tempfile.TemporaryDirectory() as root:
            files = {"out/1 - A.mp4": file_entry("old")}
            bad = [("mcp__vidchopper__plan_export", {}, "Invalid arguments: missing required property 'jobs'", True)]
            for scenario in ("C", "E"):
                make_run(root, scenario, stream_lines(bad, "All done."), files, {"out/1 - A.mp4": file_entry("new")})
                q.grade_run(os.path.join(root, f"{scenario}-1"))
            text = q.render_report(q.collect_grades(root))
            self.assertIn("## Friction, ranked", text)
            self.assertIn("[schema_rejection] `plan_export`: 2 run(s)", text)


if __name__ == "__main__":
    unittest.main()
