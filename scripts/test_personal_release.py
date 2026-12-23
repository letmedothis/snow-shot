import hashlib
import json
import os
from pathlib import Path
import tempfile
import unittest

from personal_installer import generate
from personal_version import version_for

ROOT = Path(__file__).resolve().parents[1]


class PersonalReleaseTests(unittest.TestCase):
    def test_first_release_and_rebuilds(self):
        commits = ["build(release): start personal releases", "docs: update README", "test: add coverage"]
        self.assertEqual(version_for(commits), "2.0.0")
        self.assertEqual(version_for(commits + ["fix(ocr): handle empty input"]), "2.0.1")

    def test_version_resets(self):
        commits = ["fix: export", "feat(ocr): add Korean", "perf: capture", "refactor: simplify"]
        self.assertEqual(version_for(commits), "2.1.2")
        self.assertEqual(version_for(commits + ["feat!: redesign"]), "3.0.0")
        self.assertEqual(version_for(["fix(app): change layout\n\nBREAKING CHANGE: schema"]), "3.0.0")

    def test_personal_install_inventory(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory)
            (stage / "bin").mkdir()
            (stage / "bin/snow_shot.exe").touch()
            (stage / "bin/$file.txt").touch()
            nsi = generate(stage, "2.0.4", stage.parent / "offline.exe")
            self.assertIn(r'InstallDir "$LOCALAPPDATA\Programs\SnowShotPersonal"', nsi)
            self.assertIn('VIProductVersion "2.0.4.0"', nsi)
            self.assertIn('WriteRegStr HKCU', nsi)
            self.assertIn(r'Delete "$INSTDIR\bin\$$file.txt"', nsi)
            self.assertNotIn("RMDir /r", nsi)
            self.assertNotIn("updater", nsi)
            self.assertLess(nsi.index(r'Delete "$INSTDIR\bin\snow_shot.exe"'),
                            nsi.index(r'RMDir "$INSTDIR\bin"'))

    def test_pinned_ocr(self):
        assets = {}
        for path in (ROOT / "snow_shot/packaging").glob("snow-shot-ocr-asset-manifest*.json"):
            manifest = json.loads(path.read_text(encoding="utf-8"))
            files = [manifest["runtime"]["archive"]]
            for model in [*manifest["models"], manifest["paragraph_model"]]:
                files.extend(model["files"])
            for item in files:
                name = item["name"]
                base, filename = item["url"].rsplit("/", 1)
                self.assertRegex(base, r"^https://raw\.githubusercontent\.com/letmedothis/snow-shot/[a-f0-9]{40}$")
                self.assertEqual(filename, name)
                self.assertEqual(assets.setdefault(name, item), item)
        self.assertEqual(len(assets), 15)
        if "SNOW_TEST_OCR_ASSETS" in os.environ:
            for name, item in assets.items():
                path = Path(os.environ["SNOW_TEST_OCR_ASSETS"]) / name
                self.assertEqual(path.stat().st_size, item["size"])
                self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), item["sha256"])

    def test_qt_download_creates_parent_on_clean_runner(self):
        script = (ROOT / "scripts/build-static-qt.ps1").read_text(encoding="utf-8")
        self.assertLess(script.index("New-Item -ItemType Directory -Force -Path $sourceParent"),
                        script.index("Save-RemoteFile -Uri $sourceUrl"))


if __name__ == "__main__":
    unittest.main()
