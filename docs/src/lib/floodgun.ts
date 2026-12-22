/** The gameplay video on the home page. Its pictures were made from these exact frames. */
export const framesPerSecond = 60000 / 1001;
export const frameCount = 7958;

export const chapterNames = [
  "Flood Gorge",
  "Mecha Heron",
  "Ember Quarry",
  "Drill Moth",
  "Salt Relay",
  "Relay Interceptor",
  "Night Foundry",
  "Furnace Dreadnought",
] as const;

export const startingCuts = [1173, 1891, 2906, 3681, 4696, 5672, 6687] as const;

const everyHalfSecond = Array.from({ length: Math.floor((frameCount - 60) / 30) }, (_, index) => (index + 1) * 30);
const besideEachCut = startingCuts.flatMap((cut) => Array.from({ length: 25 }, (_, index) => cut - 12 + index));

/** Every place a cut can be: each frame close to where the chapters change, and twice a second elsewhere. */
export const stops = [...new Set([...everyHalfSecond, ...besideEachCut])].sort((a, b) => a - b);

export function nearestStop(frame: number, low: number, high: number) {
  let best: number | undefined;
  for (const stop of stops) {
    if (stop < low || stop > high) continue;
    if (best === undefined || Math.abs(stop - frame) < Math.abs(best - frame)) best = stop;
  }
  return best;
}

export function stepStop(frame: number, by: number, low: number, high: number) {
  const next = stops[stops.indexOf(frame) + by];
  return next === undefined || next < low || next > high ? frame : next;
}

const pictures = import.meta.glob<string>("../assets/demo/*.avif", {
  eager: true,
  import: "default",
  query: "?url",
});

export function pictureOf(frame: number) {
  return pictures[`../assets/demo/${frame}.avif`];
}

/** A frame's time, rounded down to the millisecond as the app does. */
export function formatTime(frame: number, milliseconds = true) {
  const total = Math.floor((frame / framesPerSecond) * 1000);
  const seconds = String(Math.floor(total / 1000) % 60).padStart(2, "0");
  const time = `${Math.floor(total / 60000)}:${seconds}`;
  return milliseconds ? `${time}.${String(total % 1000).padStart(3, "0")}` : time;
}
