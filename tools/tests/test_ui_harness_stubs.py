"""The simulator UI-test app (tools/tests/swiftui) compiles the real player screens against small
stand-ins for the engine bridge. A member the real code uses and a stand-in lacks stops that app from
compiling, so none of its save-editor and player tests run. Only the macOS "editor" job compiles it,
after about 25 minutes; this check says the same thing on any machine in under a second."""

import re
import unittest
from pathlib import Path

HARNESS = Path(__file__).resolve().parent / "swiftui"


def without_comments(source):
    """Source without comments or plain string literals ("session.hvmrec" is a file name, not a member)."""
    source = re.sub(r'"(?:[^"\\\n]|\\[^(\n])*"', '""', source)
    return re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", source, flags=re.S))


def type_body(source, name):
    """The text between the braces of `name`'s declaration."""
    match = re.search(r"\b(?:class|enum|struct)\s+%s\b[^{]*\{" % name, source)
    if not match:
        return None
    depth, start = 1, match.end()
    for at in range(start, len(source)):
        depth += {"{": 1, "}": -1}.get(source[at], 0)
        if depth == 0:
            return source[start:at]
    return None


def members(body):
    names = set()
    for keyword, rest in re.findall(r"\b(func|var|let|case)\s+([^\n={(]+)", body):
        names.update(re.findall(r"\w+", rest) if keyword == "case" else re.findall(r"\w+", rest)[:1])
    return names


def used_members(sources):
    """Every member the shared app sources use on a type the harness replaces."""
    used = {name: set() for name in ("AppIcon", "HVMEngine", "HVMCrashJournal", "HVMSession")}
    for source in sources:
        for name, found in used.items():
            found.update(re.findall(r"\b%s\.(\w+)" % name, source))
        # Instances of the session: `let s = HVMSession(...)`, `session: HVMSession`.
        holders = set(re.findall(r"\b(?:let|var)\s+(\w+)\s*(?:=\s*HVMSession\(|:\s*HVMSession\b)", source))
        for holder in holders:
            used["HVMSession"].update(re.findall(r"(?<![\w.])%s[?!]?\.(\w+)" % holder, source))
    return used


def shared_sources():
    listed = re.findall(r"-\s+(\.\./\.\./\.\./app/HydrogenVM/\S+\.swift)", (HARNESS / "project.yml").read_text())
    return [without_comments((HARNESS / path).resolve().read_text()) for path in listed]


class HarnessStandIns(unittest.TestCase):
    def test_every_member_the_player_uses_exists_in_the_stand_ins(self):
        sources = shared_sources()
        self.assertGreater(len(sources), 20, "the project file no longer lists the app sources")
        stand_ins = without_comments((HARNESS / "PlayerHarness.swift").read_text())
        used = used_members(sources)
        self.assertIn("useGPU", used["HVMSession"], "the session settings are no longer being found")
        for name, needed in used.items():
            with self.subTest(type=name):
                body = type_body(stand_ins, name)
                self.assertIsNotNone(body, f"PlayerHarness.swift has no stand-in for {name}")
                self.assertEqual(sorted(needed - members(body)), [],
                                 f"add these to {name} in tools/tests/swiftui/PlayerHarness.swift")


if __name__ == "__main__":
    unittest.main()
