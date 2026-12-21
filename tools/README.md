# Tools

Most scripts explain themselves at the top of the file, and the Python ones answer `--help`. Commands
that every change must pass are in [AGENTS.md](../AGENTS.md#build-and-test).

## Everyday

| You want to | Use |
|---|---|
| Play or test a game in a window on a PC | `desktop.py` |
| Run every test once | `run_tests.sh`, or `hvm_report.py` for a written report |
| Test the iOS side | `hvm_testlab.py` (needs Apple's linker: `build_cctools.sh`) |
| Test the Android side | `android_testlab.py --phone` |
| Compare with the recorded baseline | `hvm_compat.py` |
| Catch functions that pretend to work | `lint_stubs.py` ([STUB_HONESTY.md](STUB_HONESTY.md)) |
| Check that working games still work | `must_launch.py`, `smoke/` |

## Finding what games need

| You want to | Use |
|---|---|
| Launch and poke every game in a folder | `hvm_probe.py` |
| Scan games without running them | `hvm_scan.py`, `census.py`, `android_gaps.py` |
| Rank what is missing across games | `missing_ledger.py`, `ledger.py` |
| Read a phone's "Test All Games" export | `device_report.py` |
| Read a problem report sent from the phone | `phone_recording.py`, `triage.py` |
| Run the whole collection every night | `nightly/` ([CORPUS_TOOLS.md](CORPUS_TOOLS.md)) |

## Tracking down a bug

| You want to | Use |
|---|---|
| Find the commit that broke a game | `bisect_corpus.py` |
| Compare two builds on the same input | `ab_diff.py` |
| Compare the software and GPU pictures | `gpu_compare.py` |
| Check save files across relaunches | `hvm_relaunch.py` |
| Watch memory over a long session | `hvm_memory_soak.py`, `hvm_memory_report.py` |
| Check the CPU | `cpudiff/`, `decode_fuzz.py`, `check_macho.py` |
| Measure speed | `cm.sh`, `perf_summary.py`, `pairprof.py` |

## Building blocks

- **Generated code:** `gen_hostgl.py`, `gen_guest_sort.py`, `aot_pack.py`.
- **Test programs:** `build_tests.sh`, `ios_build.py`, `ios_tests.sh`, `dex_asm.py`, `build_guest_dylib_fixture.py`.
- **Packages:** `verify_ipa.py`, `pack_sign.py`, `server_pack.py`, `compat_site.py`.
- **CI only:** `publish_report.sh`, `sim_test.sh`, `annotate_xctest_failures.sh`, `fetch_private_fixtures.py`,
  `private_fixture_parity.py`, and the `test_*.sh` scripts.
- **Agents:** `agent_queue.py`, `fix_agent.py`.
- **Clash Royale:** every `clash*` file, `build_clash_guest.py` and `package_clash_offline.py`.
- **`tests/`:** unit tests for all of the above; `python3 -m unittest discover -s tools/tests`.
