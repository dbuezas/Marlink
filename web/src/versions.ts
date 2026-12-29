const numbers = (version: string) => version.replace(/^v/, "").split(".").map(Number);
/** 0.10.0 is newer than 0.9.1. */
export function isNewer(version: string, than: string): boolean {
  const [a, b] = [numbers(version), numbers(than)];
  const at = a.findIndex((number, i) => number !== (b[i] ?? 0));
  return at >= 0 && a[at]! > (b[at] ?? 0);
}
