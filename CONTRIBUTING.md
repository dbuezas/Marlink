# Contributing

## Before you open a pull request

1. **Get an independent review of the whole change, and fix what it finds.** If you work with AI, let a separate agent do it, one that starts fresh and did not write the code: give it the diff and this file, not your conclusions. If you do not use AI, ask another person or review it yourself on another day.
2. Run `bun run check`. If you changed `firmware/`, also run `bun run build:esp32`.
3. In the pull request, say who or what reviewed it, what the review found, and what you tested on a real printer. "Not tested on a printer" is a fine answer, a missing one is not.

You are responsible for every line you send, also for those an AI wrote. Keep each pull request to one topic.

## Single source of truth

This is the most important rule for the code. Every fact lives in one place, and everything else is derived from it.

- **The printer owns its state.** Marlink shows what Marlin reports. It does not assume that a command worked.
- **The firmware owns what the web UI shows.** It always sends the whole state, never changes to it. A button sends a command and changes nothing on the screen by itself: the next state does.
- **The protocol is defined only in [`protocol/protocol.ts`](protocol/protocol.ts).** The TypeScript types and the C++ code come from it. Never write either by hand.
- **Do not store what you can derive.** If it is slow to derive, memoize it with all its inputs.
- **Do not keep copies in sync by hand.** When something can change over time, keep what is wanted in one place, and let one function compare it with reality and act. `Marlink::poll()` is an example: it asks for whatever is too old, whatever the reason.
- **Test the real thing.** `bun dev` and the tests run the firmware's own core, not a second version of it.

## Keep it simple

- Everything in the repository is in English: code, comments, documentation, commits.
- A new option needs a strong reason. A good default for everybody is better.
- Never lock anybody out. A new firmware runs on trial, and the old one comes back unless the new one can be reached over the network (`firmware/esp32/guard.cpp`). The offsets in `firmware/partitions.csv` never change.
- Users choose a board, never pins. To add one: its name in `firmware/boards.h`, its pins in `firmware/esp32/pins.hpp`, and a line in the table of the README. Say whether you tested it.
- Code about Marlin goes in `firmware/core/`, without platform code, so that it runs on every board and in the tests.
- The web UI has a budget of 50 KB gzipped, and the build fails above it. Think twice before adding a dependency.
- Solid stays at 1.9: version 2 is about 11 KB bigger, for features Marlink does not need.
- Formatting and linting are done by Oxfmt and Oxlint: `bun run format`, `bun run lint`.
