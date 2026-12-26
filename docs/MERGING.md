# How a change gets merged

The one description of the process. `AGENTS.md`, the skills in `.claude/`, Copilot's instructions and
CodeRabbit's settings follow this page; if one disagrees, fix it there.

## The path

1. **Branch from `main`,** one topic per branch.
2. **Open a draft pull request** and fill in the template. The checks below start by themselves.
3. **Run the gates** in [AGENTS.md](../AGENTS.md#build-and-test) and paste their output into the
   description. A new bug fix also needs a check that was seen to fail without it.
4. **Mark it ready** when the gates pass.
5. **Someone other than the author reviews it.** CodeRabbit comments first; a real finding is fixed, a
   wrong one gets a one-line answer. GitHub can't enforce this second reader while every pull request
   comes from one account; changing that rule is up to the owner.
6. **Merge when every check on the last commit is green.** Then do the steps under "Afterwards".

## Who merges

- Worker agents (Codex, Gemini, Copilot, Jules, Cursor) never merge, not even their own work.
- The owner merges, or the head-engineer session the owner gave that job to (see `CLAUDE.md`).
- Nobody merges on a check they haven't seen finish.

## The checks

| Check | What a green one tells you | Usual time | Runs on |
|---|---|---:|---|
| **Linux — tests, report, CoreMark** | The engine's tests, the sanitizer runs, the tools' tests and the Android Test Lab pass | 21 min | every pull request |
| **Linux headless harness** | The CPU and runtime suites match the recorded baseline | 9 min | every pull request |
| **ZIP + PCM + Mach-O ASan/UBSan** | Damaged game files can't corrupt memory | 2 min | every pull request |
| `audit` | No new function pretends to work ("honest stubs") | 5 min | every pull request |
| `Test Lab — Linux headless` | The iOS test game passes every case | 7 min | engine changes |
| `cpudiff` | The CPU matches an independent emulator | 6 min | CPU and memory changes |
| `Build Android APK` | The Android app builds | – | `android/` and `src/` changes |
| `editor` | The iPhone app compiles, and a walk through its screens works in a simulator | 35 min | `app/` changes |
| `crash journal` | The app says what happened after a game took it down (runs beside `editor`) | 30 min | `app/` changes |

GitHub blocks a merge on the three in bold. The others don't block it, so **look at them yourself**.

The iPhone package and the full Mac run are extra: start them with the `mac` label, with `[mac]` in the
pull request's title, or from the Actions tab (`ipa.yml` for just the package). They also run every
Monday.

## A red check

There are no checks to ignore. The `editor` check was listed as "known broken" until December 21, 2026,
although it had passed again since November 20. When it went red on #621 it was reporting a new fault:
the app's screen tests no longer compiled, so none of them had run.

- **Read the log first:** `gh api repos/lawsharley0-cyber/HydrogenVM/actions/jobs/<id>/logs`.
- **Fix the cause** in the same pull request.
- **It is GitHub's fault only when the log says so,** for example a stalled download in *Install
  toolchain*, or "The job was not acquired by Runner". Re-run it once, and merge on the green result.
- Never skip, loosen or delete a test to turn a check green.

## Merging

```
R=repos/lawsharley0-cyber/HydrogenVM
gh api $R/pulls/<n> --jq '{draft,mergeable_state,head:.head.sha}'
gh api "$R/commits/<sha>/check-runs?per_page=100" --jq '.check_runs[]|"\(.name): \(.status)/\(.conclusion)"' | sort -u
gh api -X PUT $R/pulls/<n>/merge -f merge_method=squash
```

- **Squash** a pull request with one topic. Use a **merge commit** when its commits are separate pieces
  of work worth keeping, or when another pull request is stacked on it.
- **Conflicts:** merge `main` into the branch. Never force-push someone else's branch.
- **"Blocked" although everything is green:** `main` asks for an approving review, and GitHub doesn't
  count the author's own. Every pull request here is opened from the owner's account, so the owner's
  account merges under the exception in the branch rule. That exception also skips the required checks,
  which is why step 6 above is done by hand.

## Afterwards

1. Close each issue the change fixes, with a comment naming the pull request. A game report stays open
   until someone has played the game.
2. Build the app from `main` (`/build-ipa`) and send the link with what to try on the phone.
3. Check that `main`'s own checks are green.
