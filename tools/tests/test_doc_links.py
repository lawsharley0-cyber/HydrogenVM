"""Every relative link in the repository's Markdown files, and every docs/ path named in code, CI and
tools, points at a file that exists. Moving or renaming a document without its references fails here."""

import re
import subprocess
import unittest
from pathlib import Path
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[2]
LINK = re.compile(r"\]\(\s*<?([^)\s>]+)>?(?:\s+\"[^\"]*\")?\s*\)")
DOC_PATH = re.compile(r"(?<![\w/.-])docs/[\w./-]*\w\.(?:md|json)\b")


def tracked(*patterns):
    out = subprocess.run(["git", "ls-files", "-co", "--exclude-standard", "-z", "--", *patterns], cwd=ROOT, check=True,
                         stdout=subprocess.PIPE).stdout.decode()
    return [ROOT / name for name in out.split("\0") if name and (ROOT / name).is_file()]


def broken_links(path, text):
    """Relative links of one Markdown file whose target is missing."""
    prose = re.sub(r"^(```|~~~).*?^\1", "", text, flags=re.S | re.M)
    prose = re.sub(r"`[^`\n]*`", "", prose)
    for target in LINK.findall(prose):
        name = unquote(target.split("#")[0].split("?")[0])
        if not name or re.match(r"[a-z][a-z0-9+.-]*:|/", name, re.I):
            continue
        if not (path.parent / name).exists():
            yield target


class DocLinks(unittest.TestCase):
    def test_relative_links_resolve(self):
        broken = [f"{path.relative_to(ROOT)} -> {target}" for path in tracked("*.md")
                  for target in broken_links(path, path.read_text(encoding="utf-8"))]
        self.assertEqual(broken, [])

    def test_docs_named_in_code_exist(self):
        # docs/dev-system holds recorded runs and logs, which name files as they were at the time.
        files = [f for f in tracked("*.py", "*.sh", "*.yml", "*.yaml", "*.cpp", "*.hpp", "*.m", "*.mm", "*.swift",
                                    "*.json", "CLAUDE.md", "AGENTS.md", "README.md", ".github/*.md", ".claude/*.md")
                 if "docs/dev-system" not in f.as_posix() and f != Path(__file__)]
        missing = sorted({f"{path.relative_to(ROOT)} -> {name}" for path in files
                          for name in DOC_PATH.findall(path.read_text(encoding="utf-8", errors="replace"))
                          if not (ROOT / name).exists()})
        self.assertEqual(missing, [])


if __name__ == "__main__":
    unittest.main()
