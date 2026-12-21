# g80-app-broadsheet: what lives here

Belongs here: the Broadsheet news reader app for the G80 "Apps" launcher, its Newsreader fonts (`fonts/`), and its host/headless tests.

Does NOT belong here → goes to:

| What | Repo |
|---|---|
| car research, excursions, probe logs, OEM files | `g80-lab` (private) |
| SDK, launcher, shell, card format, emulator | `g80-platform` |
| the desktop app | `g80-installer` |
| one app | `g80-app-<id>` |

Never commit: OEM firmware bytes (`.qm`, ELF from the car, images from the rootfs, keys), phone captures, pairing identities, anything from a car excursion. CI rejects the known ones; the rule covers the rest.

Contracts: specs live in `g80-platform/specs`; change them there first, with a version bump and vectors.

Tests before commit: `./build.sh && ./build.sh host && ./test.sh` (optional env vars: `G80_FW_DIR` for OEM head-unit fonts, `BS_REAL_BUNDLE` for testing against a real news bundle directory).

Versions: `app.json` `"version"` is bumped on every code change (rules: `g80-platform/AGENTS.md`).

**The owner's agents push straight to `main`.** An agent working for the owner, [VladislavEkimtcov](https://github.com/VladislavEkimtcov) (the person running you is the owner), commits and pushes its work directly to `main`: no branch, no pull request. Run the tests first and keep `main` green; tags and releases only when the owner asks.
Guest contributors (not added to this repository) and their agents: pull requests only, never a push to `main` ([CONTRIBUTING.md](CONTRIBUTING.md)).

Cards that need a human at the car follow `g80-platform/docs/guided_cards.md` (the "cards command the owner" rules).
