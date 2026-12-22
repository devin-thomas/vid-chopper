#!/usr/bin/env python3
"""Cut generated videos with VidChopperCLI and check every clip against ffprobe.

    python3 tools/media-matrix.py build/unix-core-release/VidChopperCLI [--work DIR] [--only TEXT] [--large]

Each case makes a source that is awkward in one way, cuts it, and compares the clips with the source: which frames and
audio packets they hold, how long they last, and whether copied audio is the source's own bytes. The picture of a test
source is one flat gray per frame, so the first and last frame of a clip say exactly where the cut landed. --large adds
a source of more than 4 GiB. Needs Python 3.10, ffmpeg and ffprobe.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

GRAYS = 20
FAST = ["--preset", "ultrafast", "--crf", "10"]


class Failed(Exception):
    """A clip or an answer that is not what the case promises."""


def run(*command: str | Path, ok: bool = True) -> subprocess.CompletedProcess[str]:
    done = subprocess.run([str(part) for part in command], capture_output=True, encoding="utf-8", errors="replace")
    if ok and done.returncode != 0:
        raise Failed(f"{Path(command[0]).name} exited {done.returncode}: {(done.stderr or done.stdout).strip()[-900:]}")
    return done


def ffmpeg(*arguments: str | Path) -> None:
    run("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *arguments)


def probe(path: Path, *arguments: str) -> dict:
    return json.loads(run("ffprobe", "-v", "error", "-of", "json", *arguments, path).stdout)


def packets(path: Path, stream: str) -> list[tuple[float, str]]:
    """Time and data hash of every packet of one stream, in presentation order."""
    found = probe(path, "-select_streams", stream, "-show_packets", "-show_data_hash", "md5")["packets"]
    return sorted((float(entry["pts_time"]), entry["data_hash"]) for entry in found if "pts_time" in entry)


def frame_times(path: Path) -> list[float]:
    """Presentation times of the pictures, counted from the start of the file."""
    start = float(probe(path, "-show_entries", "format=start_time")["format"]["start_time"])
    return [time - start for time, _ in packets(path, "v:0")]


def gray_steps(path: Path) -> list[int]:
    """Which of the GRAYS each picture shows."""
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-map", "0:v:0", "-fps_mode", "passthrough", "-vf", "scale=1:1:flags=area,format=gray", "-f", "rawvideo", "-"], capture_output=True, check=True).stdout
    return [round((value - 26) / 11) % GRAYS for value in raw]


def gray_source(rate: str, size: str = "64x64") -> list[str]:
    """Input arguments for a picture whose gray steps up by one every frame."""
    return ["-f", "lavfi", "-i", f"color=c=black:s={size}:r={rate},geq=lum='26+11*mod(N,{GRAYS})':cb=128:cr=128"]


@dataclass
class Case:
    name: str
    make: Callable[[Path], Path]
    chapters: list[tuple[str, float, float]] | None = None
    checks: list[Callable[[Path, list[Path], list[tuple[str, float, float]]], None]] = field(default_factory=list)
    embedded: bool = False
    refused: str = ""
    options: list[str] = field(default_factory=lambda: list(FAST))


def check_duration(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    for clip, (name, start, end) in zip(clips, chapters):
        lasts = float(probe(clip, "-show_entries", "format=duration")["format"]["duration"])
        if abs(lasts - (end - start)) > 0.12:
            raise Failed(f"{name}: lasts {lasts:.3f} s, planned {end - start:.3f} s")


def check_subtitles(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    """Each subtitle that starts inside the chapter starts at its time in the clip, and none outlasts the clip.

    FFmpeg 6.1 moves a whole clip later by the 23 ms its AAC sound starts early, hence the tolerance."""

    def subtitles(path: Path) -> list[tuple[float, float]]:
        packets = probe(path, "-select_streams", "s", "-show_entries", "packet=pts_time,duration_time")["packets"]
        return [(float(packet["pts_time"]), float(packet["duration_time"])) for packet in packets]

    for clip, (name, start, end) in zip(clips, chapters):
        wanted = [(at - start, min(lasts, end - at)) for at, lasts in subtitles(source) if start <= at < end]
        found = subtitles(clip)
        if len(found) != len(wanted) or any(abs(a - b) > 0.03 for pair in zip(found, wanted) for a, b in zip(*pair)):
            raise Failed(f"{name}: subtitles at {found}, expected {wanted}")


def check_frames(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    """The clip holds exactly the source's pictures from start up to end, each at its own time."""
    times, grays = frame_times(source), gray_steps(source)
    for clip, (name, start, end) in zip(clips, chapters):
        wanted = [index for index, time in enumerate(times) if start - 0.0005 <= time < end - 0.0005]
        found, shown = frame_times(clip), gray_steps(clip)
        # FFmpeg places pictures on a grid that starts at the cut. When the cut falls between two of the source's, the
        # first picture of an MP4 is shown twice to fill the gap, or the last one rounds past the end and is left out.
        if shown[:2] == [grays[wanted[0]]] * 2 and len(found) == len(wanted) + 1:
            found, shown = found[1:], shown[1:]
        elif len(found) == len(wanted) - 1 and end - times[wanted[-1]] < times[wanted[-1]] - times[wanted[-2]]:
            wanted.pop()
        if len(found) != len(wanted):
            raise Failed(f"{name}: {len(found)} pictures, the source has {len(wanted)} from {start} to {end}: {shown}, expected {[grays[index] for index in wanted]}; source times {times[wanted[0]]}..{times[wanted[-1]]}")
        if shown != [grays[index] for index in wanted]:
            raise Failed(f"{name}: pictures {shown[:3]}..{shown[-3:]}, expected {[grays[i] for i in wanted[:3]]}..{[grays[i] for i in wanted[-3:]]}")
        drift = max(abs((found[place] - found[0]) - (times[index] - times[wanted[0]])) for place, index in enumerate(wanted))
        if drift > 0.002:
            raise Failed(f"{name}: a picture is {drift * 1000:.1f} ms away from its place")


def check_order(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    """The clip shows the source's pictures in order, none missing. FFmpeg repeats some of them to give an MP4 made from
    a variable rate MP4 a constant one."""
    times, grays = frame_times(source), gray_steps(source)
    for clip, (name, start, end) in zip(clips, chapters):
        wanted = [grays[index] for index, time in enumerate(times) if start - 0.0005 <= time < end - 0.0005]
        shown = gray_steps(clip)
        without_repeats = [gray for place, gray in enumerate(shown) if place == 0 or shown[place - 1] != gray]
        if without_repeats != wanted:
            raise Failed(f"{name}: pictures {without_repeats[:5]}..{without_repeats[-5:]}, expected {wanted[:5]}..{wanted[-5:]}")


def check_audio_copy(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    """The clip's audio is an unbroken run of the source's own packets, from the right place."""
    keys = "stream=codec_name,sample_rate,channels,channel_layout"
    original = probe(source, "-select_streams", "a:0", "-show_entries", keys)["streams"][0]
    origin = float(probe(source, "-show_entries", "format=start_time")["format"]["start_time"])
    whole = packets(source, "a:0")
    hashes = [data for _, data in whole]
    for clip, (name, start, end) in zip(clips, chapters):
        copied = probe(clip, "-select_streams", "a:0", "-show_entries", keys)["streams"]
        if not copied:
            raise Failed(f"{name}: the clip has no audio")
        if copied[0] != original:
            raise Failed(f"{name}: audio became {copied[0]}, the source has {original}")
        run_of = [data for _, data in packets(clip, "a:0")]
        places = [at for at in range(len(hashes) - len(run_of) + 1) if hashes[at : at + len(run_of)] == run_of]
        if not run_of or not places:
            raise Failed(f"{name}: its {len(run_of)} audio packets are not a run of the source's")
        near = min(abs(whole[at][0] - origin - start) for at in places)
        if near > 0.15:
            raise Failed(f"{name}: its audio starts {near:.3f} s away from {start}")


def check_streams_match(*kinds: str) -> Callable[[Path, list[Path], list[tuple[str, float, float]]], None]:
    def check(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
        for clip in clips:
            found = sorted(entry["codec_type"] for entry in probe(clip, "-show_entries", "stream=codec_type")["streams"])
            if found != sorted(kinds):
                raise Failed(f"{clip.name}: streams {found}, expected {sorted(kinds)}")

    return check


def check_decodes(source: Path, clips: list[Path], chapters: list[tuple[str, float, float]]) -> None:
    for clip in clips:
        run("ffmpeg", "-v", "error", "-xerror", "-i", clip, "-f", "null", "-")


def source(name: str, *arguments: str | Path) -> Callable[[Path], Path]:
    def make(folder: Path) -> Path:
        path = folder / name
        ffmpeg(*arguments, path)
        return path

    return make


def with_chapters(name: str, chapters: list[tuple[str | None, int, int]], seconds: float, rate: str = "25") -> Callable[[Path], Path]:
    """A video holding these chapters (title, start ms, end ms)."""

    def make(folder: Path) -> Path:
        text = ";FFMETADATA1\n"
        for title, start, end in chapters:
            text += f"[CHAPTER]\nTIMEBASE=1/1000\nSTART={start}\nEND={end}\n" + (f"title={title}\n" if title else "")
        (folder / "chapters.txt").write_text(text, encoding="utf-8")
        path = folder / name
        ffmpeg(*gray_source(rate), "-f", "lavfi", "-i", "sine", "-i", folder / "chapters.txt", "-map_metadata", "2", "-map_chapters", "2", "-map", "0:v", "-map", "1:a", "-t", str(seconds), "-c:v", "libx264", "-preset", "ultrafast", "-c:a", "aac", path)
        return path

    return make


def variable_rate(folder: Path) -> Path:
    """24, then 60, then 10 pictures a second."""
    path = folder / "variable.mkv"
    ffmpeg(*gray_source("60"), "-t", "12", "-vf", "select='if(lt(t,4),not(mod(n,5))+not(mod(n-2,5)),if(lt(t,8),1,not(mod(n,6))))'", "-fps_mode", "passthrough", "-c:v", "libx264", "-preset", "ultrafast", path)
    return path


def remuxed(path: Path, name: str) -> Path:
    ffmpeg("-i", path, "-c", "copy", path.with_name(name))
    return path.with_name(name)


def over_four_gibibytes(folder: Path) -> Path:
    path = folder / "large.mov"
    ffmpeg("-f", "lavfi", "-i", f"color=c=black:s=16x16:r=25,geq=lum='26+11*mod(N,{GRAYS})':cb=128:cr=128,scale=1920:1080:flags=neighbor", "-f", "lavfi", "-i", "sine", "-t", "60", "-pix_fmt", "uyvy422", "-c:v", "rawvideo", "-c:a", "aac", path)
    if path.stat().st_size <= 4 * 1024**3:
        raise Failed(f"the source is only {path.stat().st_size} bytes")
    return path


def deep_path(folder: Path) -> Path:
    """A path near the platform's limit of 4096 bytes, in folders whose names are not ASCII."""
    deep = folder
    while len(str(deep).encode()) < 3300:
        deep = deep / ("視頻-é-" + "x" * 180)
    deep.mkdir(parents=True)
    path = deep / "source.mp4"
    ffmpeg(*gray_source("25"), "-t", "4", "-c:v", "libx264", path)
    return path


X264 = ["-c:v", "libx264", "-preset", "ultrafast"]
THREE = [("One", 0.0, 2.5), ("Two", 2.5, 5.04), ("Three", 6.12, 9.96)]
EXACT = [check_duration, check_frames, check_audio_copy, check_decodes]
PICTURES = [check_duration, check_frames, check_decodes]


def audio(name: str, layout: str, codec: list[str], rate: int = 48000) -> Case:
    """One audio layout, codec and container."""
    return Case(
        f"audio {name}",
        source("audio" + (".mov" if "pcm" in name else ".mkv"), *gray_source("25"), "-f", "lavfi", "-i", f"anoisesrc=r={rate}:a=0.2,aformat=channel_layouts={layout}", "-t", "10", *X264, *codec),
        THREE,
        EXACT,
    )


CASES = [
    Case("constant 25 fps", source("plain.mp4", *gray_source("25"), "-f", "lavfi", "-i", "sine", "-t", "10", *X264, "-c:a", "aac"), THREE, EXACT),
    Case("23.976 fps", source("film.mp4", *gray_source("24000/1001"), "-f", "lavfi", "-i", "sine", "-t", "10", *X264, "-c:a", "aac"), [("One", 0.0, 1.001), ("Two", 1.001, 5.005), ("Three", 5.005, 9.9)], EXACT),
    Case("59.94 fps", source("sport.mkv", *gray_source("60000/1001"), "-f", "lavfi", "-i", "sine", "-t", "10", *X264, "-c:a", "aac"), THREE, EXACT),
    Case("variable frame rate", variable_rate, [("Slow to fast", 2.0, 6.0), ("Fast to slow", 7.0, 11.0)], PICTURES),
    Case("variable frame rate in MP4", lambda folder: remuxed(variable_rate(folder), "variable.mp4"), [("Slow to fast", 2.0, 6.0), ("Fast to slow", 7.0, 11.0)], [check_duration, check_order, check_decodes]),
    Case("one key frame in 40 s", source("gop.mp4", *gray_source("30"), "-f", "lavfi", "-i", "sine", "-t", "40", *X264, "-g", "9999", "-sc_threshold", "0", "-c:a", "aac"), [("Late", 31.3, 33.8), ("Last", 33.8, 39.5)], EXACT),
    Case("B-frames and open GOP", source("open.mkv", *gray_source("25"), "-f", "lavfi", "-i", "sine", "-t", "12", "-c:v", "libx264", "-x264-params", "open-gop=1:keyint=50:bframes=5", "-c:a", "aac"), THREE, EXACT),
    Case("timestamps that start at 1.4 s", source("late.mkv", *gray_source("25"), "-f", "lavfi", "-i", "sine", "-t", "10", *X264, "-c:a", "aac", "-output_ts_offset", "1.4"), THREE, PICTURES),
    Case("no audio", source("silent.mp4", *gray_source("25"), "-t", "10", *X264), THREE, [*PICTURES, check_streams_match("video")]),
    Case("audio shorter than the video", source("short-audio.mp4", *gray_source("25"), "-f", "lavfi", "-i", "sine=d=3", "-t", "10", *X264, "-c:a", "aac"), [("With", 0.0, 2.0), ("Without", 5.0, 8.0)], PICTURES),
    Case("ten-bit HEVC", source("ten.mkv", *gray_source("25", "128x128"), "-t", "10", "-pix_fmt", "yuv420p10le", "-c:v", "libx265", "-x265-params", "log-level=error"), THREE, PICTURES),
    Case("VP9 and Opus", source("web.mkv", *gray_source("25"), "-f", "lavfi", "-i", "sine", "-t", "10", "-c:v", "libvpx-vp9", "-deadline", "realtime", "-c:a", "libopus"), THREE, PICTURES),
    Case("text subtitles beside the video", lambda folder: subtitled(folder), THREE, [*PICTURES, check_subtitles]),
    Case("text subtitles in a clip longer than its start", lambda folder: subtitled(folder), [("Most of it", 1.5, 9.5)], [*PICTURES, check_subtitles]),
    audio("mono", "mono", ["-c:a", "aac"], 22050),
    audio("2.1", "2.1", ["-c:a", "flac"]),
    audio("quad", "quad", ["-c:a", "flac"]),
    audio("5.1 AC-3", "5.1(side)", ["-c:a", "ac3"]),
    audio("7.1 FLAC", "7.1", ["-c:a", "flac"]),
    audio("5.1 Opus", "5.1", ["-c:a", "libopus"]),
    audio("stereo pcm at 96 kHz", "stereo", ["-c:a", "pcm_s24le"], 96000),
    audio("vorbis", "stereo", ["-c:a", "libvorbis"], 44100),
    Case("path close to 4096 bytes", deep_path, [("One", 0.0, 2.0), ("Two", 2.0, 3.8)], PICTURES),
    Case("file name full of punctuation", source("a:b %d 'q' \"q\" $HOME `x` [1] #;&.mp4", *gray_source("25"), "-t", "4", *X264), [("50% 'off' $PATH", 0.0, 2.0), ("%d %source% \\ / :", 2.0, 3.8)], PICTURES),
    Case("file name that starts with a dash", source("-y.mp4", *gray_source("25"), "-t", "4", *X264), [("-i", 0.0, 2.0), ("-y", 2.0, 3.8)], PICTURES),
    Case("name that says already exists", source("File 'a' already exists. Exiting.mp4", *gray_source("25"), "-t", "4", *X264), [("File 'x' already exists. Exiting.", 0.0, 2.0)], PICTURES),
    Case("255 chapters", with_chapters("many.mkv", [(f"Part {n}", n * 1000, n * 1000 + 1000) for n in range(255)], 255, "5"), None, [check_duration], embedded=True, options=[*FAST, "--threads", "2"]),
    Case("256 chapters", with_chapters("too-many.mkv", [(f"Part {n}", n * 1000, n * 1000 + 1000) for n in range(256)], 256, "5"), None, embedded=True, refused="255 chapter limit"),
    Case("embedded chapters in MP4", with_chapters("ch.mp4", [("Ünï", 0, 3000), ("Two", 3000, 6000), (None, 6000, 10000)], 10), None, EXACT, embedded=True),
    Case("last chapter ends after the video", with_chapters("over.mkv", [("One", 0, 5000), ("Two", 5000, 10500)], 10), None, PICTURES, embedded=True),
    Case("a chapter with no length", with_chapters("zero.mkv", [("One", 0, 5000), ("Mark", 5000, 5000), ("Two", 5000, 10000)], 10), None, PICTURES, embedded=True),
]


def subtitled(folder: Path) -> Path:
    words = [(0.25, 9.0), (1.0, 9.0), (2.75, 3.5), (4.1, 8.8), (6.04, 6.5), (8.5, 9.9)]
    lines = [f"{n}\n00:00:{a:06.3f} --> 00:00:{b:06.3f}\nWords {n}\n".replace(".", ",") for n, (a, b) in enumerate(words, 1)]
    (folder / "words.srt").write_text("\n".join(lines), encoding="utf-8")
    path = folder / "subtitled.mkv"
    ffmpeg(*gray_source("25"), "-i", folder / "words.srt", "-t", "10", *X264, "-c:s", "srt", path)
    return path


def embedded_chapters(path: Path) -> list[tuple[str, float, float]]:
    """The chapters a clip is expected for: those with a length, cut to the video."""
    data = probe(path, "-show_chapters", "-show_entries", "format=duration")
    lasts = float(data["format"]["duration"])
    found = [(entry.get("tags", {}).get("title", f"Chapter {number}"), float(entry["start_time"]), min(float(entry["end_time"]), lasts)) for number, entry in enumerate(data["chapters"], 1)]
    return [chapter for chapter in found if chapter[2] > chapter[1]]


def check(case: Case, cli: Path, folder: Path) -> None:
    path = case.make(folder)
    command: list[str | Path] = [cli, path]
    if case.embedded:
        chapters = embedded_chapters(path)
        command.append("--embedded")
    else:
        chapters = case.chapters or []
        document = {"version": 1, "chapters": [{"name": name, "start": round(start * 1000), "end": round(end * 1000)} for name, start, end in chapters]}
        chapter_file = folder / "cut.json"
        chapter_file.write_text(json.dumps(document), encoding="utf-8")
        command.append(chapter_file)
    done = run(*command, *case.options, "--config", folder / "settings.ini", ok=False)
    if case.refused:
        if done.returncode == 0 or case.refused not in done.stderr:
            raise Failed(f"expected a refusal that says '{case.refused}', got exit {done.returncode}: {done.stderr.strip()[-300:]}")
        return
    if done.returncode != 0:
        raise Failed(f"the export exited {done.returncode}: {done.stderr.strip()[-900:]}")
    manifest = json.loads(next(path.parent.glob("*_chapters/vidchopper-manifest.json")).read_text(encoding="utf-8"))
    clips = [Path(segment["outputPath"]) for segment in manifest["segments"]]
    if len(clips) != len(chapters) or not all(clip.is_file() for clip in clips):
        raise Failed(f"{len(clips)} clips for {len(chapters)} chapters")
    for step in case.checks:
        step(path, clips, chapters)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("cli", type=Path)
    parser.add_argument("--work", type=Path, help="folder for the media (default: a temporary one)")
    parser.add_argument("--only", default="", help="run the cases whose name contains this")
    parser.add_argument("--large", action="store_true", help="add the source of more than 4 GiB")
    arguments = parser.parse_args()
    cases = [case for case in CASES if arguments.only in case.name]
    if arguments.large:
        cases.append(Case("more than 4 GiB", over_four_gibibytes, [("Across", 50.0, 54.0), ("End", 55.6, 59.6)], EXACT))
    failures = 0
    for case in cases:
        with tempfile.TemporaryDirectory(dir=arguments.work, prefix="media-matrix-") as folder:
            try:
                check(case, arguments.cli.resolve(), Path(folder))
                print(f"PASS  {case.name}", flush=True)
            except Failed as problem:
                failures += 1
                print(f"FAIL  {case.name}: {problem}", flush=True)
    print(f"{len(cases) - failures} of {len(cases)} cases passed")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
