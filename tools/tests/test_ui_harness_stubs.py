"""The simulator UI-test app (tools/tests/swiftui) compiles the real player screens against small
stand-ins for the engine bridge and the library. A member the real code uses and a stand-in lacks, or a
file that is missing from its project.yml, stops that app from compiling, so none of its save-editor and
player tests run. Only the macOS "editor" job compiles it; this check says the same thing on any machine
in under a second."""

import re
import unittest
from pathlib import Path

HARNESS = Path(__file__).resolve().parent / "swiftui"
APP = HARNESS.parents[2] / "app/HydrogenVM"
# Written at the start of a line: not inside another type. A private one belongs to its file.
TOP_LEVEL = r"^(?:@\w+ )*(?:(?:final|public|nonisolated|indirect) )*(?:class|struct|enum|protocol|actor|typealias) (\w+)"
ANY_LEVEL = r"\b(?:class|struct|enum|protocol|actor|typealias|associatedtype)\s+(\w+)"


def without_comments(source):
    """Source without comments or plain string literals ("session.hvmrec" is a file name, not a member)."""
    source = re.sub(r'"(?:[^"\\\n]|\\[^(\n])*"', '""', source)
    return re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", source, flags=re.S))


def without_strings(source):
    """Source without what its strings say, but with the code inside them: `"Still \\(count)"` is no `Still`."""
    return re.sub(r'"(?:[^"\\\n]|\\.)*"', lambda match: " ".join(re.findall(r"\\\((.*?)\)", match[0])), source)


def in_braces(source, start):
    """The text from `start`, just after a "{", to the "}" that closes it."""
    depth = 1
    for at in range(start, len(source)):
        depth += {"{": 1, "}": -1}.get(source[at], 0)
        if depth == 0:
            return source[start:at]
    return None


def type_body(source, name):
    """The text between the braces of `name`'s declaration."""
    match = re.search(r"\b(?:class|enum|struct)\s+%s\b[^{]*\{" % name, source)
    return in_braces(source, match.end()) if match else None


def extensions(source):
    """Pairs of a type and what an extension adds to it. A private one belongs to its file."""
    for match in re.finditer(r"^extension (\w+)[^{]*\{", source, re.M):
        for name in members(in_braces(source, match.end()) or ""):
            yield match[1], name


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


def members_of_instances(sources, name):
    """What the sources use on a variable or parameter that they declare as a `name`."""
    used = set()
    for source in sources:
        for holder in set(re.findall(r"\b(\w+)\s*:\s*%s\b(?!\?)" % name, source)):
            used.update(re.findall(r"(?<![\w.])%s\.(\w+)" % holder, source))
    return used


def shared_files():
    listed = re.findall(r"-\s+(\.\./\.\./\.\./app/HydrogenVM/\S+\.swift)", (HARNESS / "project.yml").read_text())
    return [(HARNESS / path).resolve() for path in listed]


def shared_sources():
    sources = [without_comments(path.read_text()) for path in shared_files()]
    # Only the real app is ever built with this.
    return [re.sub(r"#if COLD_START_URL_TEST.*?#endif", "", source, flags=re.S) for source in sources]


def stand_ins():
    return "\n".join(without_comments((HARNESS / name).read_text()) for name in ("EditorHarness.swift", "PlayerHarness.swift"))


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

    def test_every_member_the_pages_use_exists_in_the_stand_ins(self):
        sources, text = shared_sources(), stand_ins()
        used = {name: {member for source in sources for member in re.findall(r"\b%s(?:\.shared)?\.(?!shared\b)(\w+)" % name, source)}
                for name in ("LibraryStore", "BackupFolder")}
        used["InstalledApp"] = members_of_instances(sources, "InstalledApp")
        used["HarnessAppInfo"] = {member for source in sources for member in re.findall(r"\bapp\.info\.(\w+)", source)}
        self.assertIn("info", used["InstalledApp"], "what is used of a game is no longer being found")
        for name, needed in used.items():
            with self.subTest(type=name):
                body = type_body(text, name)
                self.assertIsNotNone(body, f"there is no stand-in for {name}")
                self.assertTrue(needed, f"nothing uses {name} any more")
                # What an extension in one of the app's own files adds is there too.
                has = members(body) | {member for source in sources for of, member in extensions(source) if of == name}
                self.assertEqual(sorted(needed - has), [], f"add these to {name} in tools/tests/swiftui")

    def test_everything_the_app_files_use_is_compiled_too(self):
        sources, listed = shared_sources(), set(shared_files())
        here = without_strings("\n".join(sources) + stand_ins())
        known, words = set(re.findall(ANY_LEVEL, here)), set(re.findall(r"\b[A-Z]\w+", here))
        named, asked = members(here), set(re.findall(r"\.(\w+)", here))
        missing, others = [], 0
        for path in sorted(APP.rglob("*.swift")):
            if path.resolve() not in listed:
                source = without_comments(path.read_text())
                types = re.findall(TOP_LEVEL, source, re.M)
                others += len(types)
                missing += [f"{name} ({path.name})" for name in types if name in words - known]
                missing += [f"{of}.{name} ({path.name})" for of, name in sorted(set(extensions(source))) if name in asked - named]
        self.assertGreater(others, 20, "the app's other types are no longer being found")
        self.assertEqual(missing, [], "add these files to tools/tests/swiftui/project.yml, or a stand-in")


if __name__ == "__main__":
    unittest.main()
