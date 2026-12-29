// Marlin's answer to M420 V, from the lines of the terminal:
//
//   Bilinear Leveling Grid:
//         0      1      2
//    0 +0.120 -0.035 =====
//    1 +0.080 -0.010 +0.045

/** The heights in mm by row, the front of the bed first. undefined: that point was never measured. */
export type Bed = (number | undefined)[][];

const TITLE = /Bilinear Leveling Grid:|Measured points:/;
const ROW = /^\D*(\d+)((?: +(?:[+-]\d+\.\d+|=+))+)$/;

/** The newest bed that is complete. "none": Marlin has not measured it. undefined: no answer (yet). */
export function bedOf(log: readonly string[]): Bed | "none" | undefined {
  const start = log.findLastIndex((line) => TITLE.test(line) || line.includes("Invalid mesh"));
  if (start < 0) return undefined;
  if (!TITLE.test(log[start]!)) return "none";
  const bed: Bed = [];
  for (const line of log.slice(start + 1)) {
    const [, number, points] = ROW.exec(line) ?? [];
    if (!points) {
      // The numbers of the columns, or somebody else's line in between. After a finer grid come no rows of this one.
      if (line.includes("Grid:")) break;
      continue;
    }
    if (Number(number) !== bed.length) break;
    bed.push(
      points
        .trim()
        .split(/ +/)
        .map((point) => (point[0] === "=" ? undefined : Number(point))),
    );
  }
  const width = bed[0]?.length ?? 0;
  return width > 1 && bed.length > 1 && bed.every((row) => row.length === width) ? bed : undefined;
}
