# Documentation

Start with the row that matches what you want to do. Notes about one game are in [games/](games/), and
old plans and handoffs are in [archive/](archive/README.md).

## Using HydrogenVM

| You want to | Read |
|---|---|
| Install the app on an iPhone | [SIDELOAD.md](SIDELOAD.md) |
| Test games on the phone and share the results | [DEVICE_TESTING.md](DEVICE_TESTING.md) |
| Run games on a Windows or Linux PC | [LOCAL_TESTING.md](LOCAL_TESTING.md) |
| See how known games are doing | [COMPAT.md](COMPAT.md), then the game's page in [games/](games/) |
| See ideas for new player features | [PLAYER_FEATURES.md](PLAYER_FEATURES.md) |

## Working on it

| You want to | Read |
|---|---|
| Know the rules and the test commands | [AGENTS.md](../AGENTS.md) |
| **What is open now**, for whoever takes over (Astra) | [HANDOFF_ASTRA.md](HANDOFF_ASTRA.md) |
| What to improve in the Android engine, from Android's own source | [ANDROID_ENGINE_PLAN.md](ANDROID_ENGINE_PLAN.md) |
| Why the home screen pages, status bar and improvement packs are as they are (done) | [HANDOFF_HOME_SCREEN_AND_PACKS.md](HANDOFF_HOME_SCREEN_AND_PACKS.md) |
| Pick work | [EXPANSION_PLAN.md](EXPANSION_PLAN.md), the current plan; [PLAN.md](PLAN.md) has the working rules for several agents |
| Get a change merged | [MERGING.md](MERGING.md) |
| Understand the engine | [ARCHITECTURE.md](ARCHITECTURE.md), then [dev-system/ARCHITECTURE_MAP.md](dev-system/ARCHITECTURE_MAP.md) for who owns which files |
| Understand the Android side | [research/android-support.md](research/android-support.md) |
| Write or run a Test Lab case | [TEST_LAB.md](TEST_LAB.md) |
| Make one game playable | [IPA_PLAYABILITY_LOOP.md](IPA_PLAYABILITY_LOOP.md) |
| Measure speed | [PERFORMANCE.md](PERFORMANCE.md) |
| Build and release the app | [DEVELOPMENT_AND_RELEASE.md](DEVELOPMENT_AND_RELEASE.md) |
| Find the right script | [tools/README.md](../tools/README.md) |
| Coordinate the project | [HEAD_ENGINEER_HANDOFF.md](HEAD_ENGINEER_HANDOFF.md); [HEAD_ENGINEER_PROMPT.md](HEAD_ENGINEER_PROMPT.md) is the prompt `tools/fix_agent.py` gives other models |

## Folders

| Folder | What is in it |
|---|---|
| [games/](games/) | One page per game: what was fixed, what still blocks it, how it was tested |
| [clash-royale/](clash-royale/README.md) | The Clash Royale restoration and mod work |
| [dev-system/](dev-system/) | Status, backlog, the compatibility harness, and the baselines and reports the tools read |
| [investigations/](investigations/) | How single hard bugs were traced |
| [research/](research/) | Studies: other emulators, performance, Android, compatibility strategy |
| [testing/](testing/) | The scripted game smoke tests |
| [server-packs/](server-packs/) | Data for local stand-ins of game servers that have closed |
| [archive/](archive/README.md) | Superseded plans, handoffs and designs |

`tools/tests/test_doc_links.py` fails when a link here, or a document named in code, stops existing.
