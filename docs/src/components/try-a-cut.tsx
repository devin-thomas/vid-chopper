import { FileVideo } from "lucide-react";
import { type KeyboardEvent, type PointerEvent, useEffect, useRef, useState } from "react";
import filmstrip from "../assets/demo-strip.webp";
import { cn } from "../lib/cn";
import {
  chapterNames,
  formatTime,
  frameCount,
  framesPerSecond,
  nearestStop,
  pictureOf,
  startingCuts,
  stepStop,
} from "../lib/floodgun";

const shortestChapter = 60;
const stripColumns = 12;
const stripSeconds = 133;

function useWidth() {
  const ref = useRef<HTMLDivElement>(null);
  const [width, setWidth] = useState(0);
  useEffect(() => {
    const element = ref.current;
    if (element === null || !("ResizeObserver" in window)) return;
    const observer = new ResizeObserver(() => setWidth(element.offsetWidth));
    observer.observe(element);
    return () => observer.disconnect();
  }, []);
  return [ref, width] as const;
}

/** One chapter as small pictures. The filmstrip file has one tile per second of video. */
function Film({ from, to, width, height }: { from: number; to: number; width: number; height: number }) {
  const tile = (height * 4) / 3;
  return (
    <div aria-hidden className="absolute inset-0 flex overflow-hidden">
      {Array.from({ length: Math.ceil(width / tile) }, (_, index) => {
        // The first tile is inside the chapter, so a picture never shows what is across the cut.
        const frame = from + (index * tile * (to - from)) / width;
        const second = Math.min(
          stripSeconds - 1,
          Math.floor((to - 1) / framesPerSecond),
          Math.ceil(frame / framesPerSecond),
        );
        return (
          <div
            key={index}
            className="h-full shrink-0"
            style={{
              width: tile,
              backgroundImage: `url(${filmstrip})`,
              backgroundSize: `${stripColumns * tile}px ${stripColumns * height}px`,
              backgroundPosition: `-${(second % stripColumns) * tile}px -${Math.floor(second / stripColumns) * height}px`,
            }}
          />
        );
      })}
    </div>
  );
}

const percent = (frame: number) => `${(frame / frameCount) * 100}%`;

/** VidChopper's main idea, working on the page: move a cut, and see both sides of it and the files it makes. */
export function TryACut() {
  const [cuts, setCuts] = useState<readonly number[]>(startingCuts);
  const [selected, setSelected] = useState(1);
  const [strip, width] = useWidth();
  const held = useRef<number | null>(null);
  const edges = [0, ...cuts, frameCount];
  const edge = (index: number) => edges[index] ?? 0;
  const name = (index: number) => chapterNames[index] ?? "";
  const cut = edge(selected + 1);
  const height = width > 700 ? 96 : 64;

  const place = (index: number, frame: number | undefined) => {
    if (frame === undefined) return;
    setCuts((old) => old.map((value, position) => (position === index ? frame : value)));
  };
  const lowest = (index: number) => edge(index) + shortestChapter;
  const highest = (index: number) => edge(index + 2) - shortestChapter;

  const drag = (event: PointerEvent) => {
    const box = strip.current?.getBoundingClientRect();
    const index = held.current;
    if (index === null || box === undefined || box.width === 0) return;
    const frame = ((event.clientX - box.left) / box.width) * frameCount;
    place(index, nearestStop(frame, lowest(index), highest(index)));
  };
  const press = (event: KeyboardEvent, index: number) => {
    const by = event.key === "ArrowLeft" ? -1 : event.key === "ArrowRight" ? 1 : 0;
    if (by === 0) return;
    event.preventDefault();
    const times = event.shiftKey ? 10 : 1;
    let frame = edge(index + 1);
    for (let count = 0; count < times; ++count) frame = stepStop(frame, by, lowest(index), highest(index));
    place(index, frame);
  };

  return (
    <figure>
      <figcaption className="mb-4 text-sm text-dim">
        Drag a white line to move a cut. Below it are the two frames on either side.
      </figcaption>
      <div ref={strip} className="relative mb-5 touch-pan-y select-none" style={{ height }}>
        <div className="absolute inset-0 overflow-hidden rounded-md bg-panel">
          {chapterNames.map((chapter, index) => {
            const from = edge(index);
            const to = edge(index + 1);
            return (
              <div
                key={chapter}
                className="absolute inset-y-0 overflow-hidden"
                style={{ left: percent(from), width: percent(to - from) }}
              >
                {width > 0 && <Film from={from} to={to} width={((to - from) / frameCount) * width} height={height} />}
                {index !== selected && index !== selected + 1 && <div className="absolute inset-0 bg-black/55" />}
              </div>
            );
          })}
        </div>
        {cuts.map((frame, index) => (
          <div
            key={name(index)}
            role="slider"
            tabIndex={0}
            aria-label={`Cut between ${name(index)} and ${name(index + 1)}`}
            aria-valuemin={lowest(index)}
            aria-valuemax={highest(index)}
            aria-valuenow={frame}
            aria-valuetext={formatTime(frame)}
            onFocus={() => setSelected(index)}
            onKeyDown={(event) => press(event, index)}
            onPointerDown={(event) => {
              event.currentTarget.setPointerCapture(event.pointerId);
              held.current = index;
              setSelected(index);
            }}
            onPointerMove={drag}
            onPointerUp={() => (held.current = null)}
            onPointerCancel={() => (held.current = null)}
            className="absolute -inset-y-2 w-7 -translate-x-1/2 cursor-ew-resize touch-none rounded-sm md:w-11"
            style={{ left: percent(frame) }}
          >
            <span
              className={cn(
                "absolute inset-y-0 left-1/2 w-1 -translate-x-1/2 rounded-full bg-white outline outline-black/40",
                index === selected && "w-1.5 bg-accent-text",
              )}
            />
          </div>
        ))}
      </div>
      <div className="grid grid-cols-2 gap-2">
        {[
          { frame: cut - 1, text: `${name(selected)} ends` },
          { frame: cut, text: `${name(selected + 1)} starts` },
        ].map((side, index) => (
          <div key={index === 0 ? "before" : "after"}>
            <img
              src={pictureOf(side.frame)}
              alt={`The frame where ${side.text}`}
              width={480}
              height={360}
              draggable={false}
              className="block aspect-4/3 h-auto w-full bg-panel"
            />
            <p className="mt-2 flex flex-wrap justify-between gap-x-3 text-sm">
              <span>{side.text}</span>
              <span className="text-dim tabular-nums">{formatTime(side.frame)}</span>
            </p>
          </div>
        ))}
      </div>
      <h2 className="mt-10 font-medium">The {chapterNames.length} files VidChopper would save</h2>
      <ol className="mt-3 grid gap-x-8 sm:grid-cols-2 lg:grid-cols-4">
        {chapterNames.map((chapter, index) => (
          <li
            key={chapter}
            className={cn(
              "flex items-center gap-2 border-b py-2 text-sm",
              index === selected || index === selected + 1 ? "text-text" : "text-dim",
            )}
          >
            <FileVideo aria-hidden className="size-4 shrink-0 text-faint" />
            <span className="min-w-0 flex-1 truncate">{`${String(index + 1).padStart(2, "0")} - ${chapter}.mp4`}</span>
            <span className="tabular-nums">{formatTime(edge(index + 1) - edge(index), false)}</span>
          </li>
        ))}
      </ol>
    </figure>
  );
}
