# Clash Royale: dated notes from AGENTS.md

These notes stood at the top of `AGENTS.md` until 2026-12-21 and are kept here word for word, newest
first. They record what was true on their date. The owner's standing rules for the original training are
still in [`AGENTS.md`](../../AGENTS.md#clash-royale).

November 10 update. [Spell Lab](SPELL_LAB_2026-11-10.md) documents the guest spell controls, save compatibility and native battle checks. [Sandbox roadmap](SANDBOX_ROADMAP_2026-11-10.md) includes custom music import.

November 9 current: [Card behavior + custom PNG images](MOD_CUSTOMIZATION_2026-11-09.md) records the Spawns controls, MCH1 optional profile, ART1 image packs, 67 focused checks, native two-troop deployment, image battle/relaunch and retained-file fallback. Overrides must match bundled res/sc source assets, never decompressed swfcache/sc files. PNG import currently uses the computer packer; static troop art and phone qualification limits are explicit. Keep original training and definition-linked saves intact.

November 8 current: [CARD_FORGE_2026-11-08.md](CARD_FORGE_2026-11-08.md) records the working guest creator/loader, CRG2+FGR1 save contract, 59 focused tests, native creation/tuning/Use/battle/relaunch and save-preserving corruption guards. Branch `codex/clash-forge-runtime` starts at main `588eebb`; #366/#381 were closed and integrated through #382. Preserve newer engine/audio fixes. Main runtime gates: 682 fulltest/26 Test Lab. Phone creation and remaining mod/visual/performance work stay unqualified. Keyboard accessory follow-up is #390; its inherited skipped test must run before a Done claim.

Custom keyboard continuation (November 7): read [KEYBOARD_COMPATIBILITY_2026-11-07.md](../investigations/KEYBOARD_COMPATIBILITY_2026-11-07.md) for the owner-confirmed missing-keyboard symptom, custom UIView/UIKeyInput bridge, composed-character deletion, fail-before cases and exact native/host/device limits. The offline guest/editor is separate on PR #366. Preserve original training and source saves; do not turn Linux input callbacks into a phone-keyboard claim.

November 7 custom-card foundation: [CUSTOM_CARDS.md](CUSTOM_CARDS.md) records the append-only definition generator, save-prefix identity checks, 51 focused tests and native component probes. Generated Forge Knight data/name/ownership resolve; discovery achievements settle after relaunch. The end-user forge, mandatory guest registry/loader and custom-card battle qualification remain pending. Keep private probe saves away from the normal guest.

November 7 host follow-up: [PR #381](https://github.com/lawsharley0-cyber/HydrogenVM/pull/381) contains the custom UIKeyInput/composed-deletion fix on current main. Clean integrated gates: 657 runtime checks, 26 Test Lab cases, no harness regressions; actual native clan typing/edit/send/save/clean quit/relaunch passes. Phone keyboard/accessory presentation and macOS CI remain separate checks. This guest branch retains its own engine baseline; do not blindly merge host main. [MOD_LAB.md](MOD_LAB.md) records exact evidence and the still-unimplemented custom cards/visual sizing.

Latest owner-prioritized modding continuation: [MOD_LAB.md](MOD_LAB.md) records the guest editor prototype, native wallet/relaunch/backup checks, reversible unit tuning and 45 focused tests. Custom cards and independent weapon/projectile visual size remain pending. The owner confirms the iPhone keyboard never appears; current main's custom UIKeyInput gap is documented for a shared-runtime fix. This supersedes earlier modding-after-playability scheduling; original training stays protected.

Owner priority override, November 6: modding is now the current requested task,
including an in-game settings editor, card/custom-card behavior, sizes/speeds
and player currencies. Earlier "modding afterward" scheduling is superseded.
Investigate the reported iPhone keyboard not appearing in Clash. Keep original
training intact by default and preserve a pre-mod save before applying edits.

Latest November 6 draw continuation: [DRAW_CHECKPOINTS.md](DRAW_CHECKPOINTS.md)
records the new native draw save path, battle-avatar wallet correction, 41
focused checks and a controlled original 0–0 draw followed by two unchanged
production relaunches. Natural/nonzero-crown draws and partial-crown losses
remain unqualified; all-six-arena and remaining full-game audit limits still
apply. Active draft PR is #366; optional modding remains after playability.

Clash November 6 continuation: read [PLAYABILITY_2026-11-06.md](PLAYABILITY_2026-11-06.md) for current all-six-arena content/entry qualification and remaining draw/earned-win/full-audit gaps. The owner wants optional modding considered after reliable playability and bug fixes. Preserve original training and advanced battle-AI deferral.
