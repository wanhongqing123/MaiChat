"""Exercise the real build-time generator without changing repository outputs."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
OUTPUTS = {
    "desktop": "MaiChat/desktop/src/markdown/TypographyTokens.h",
    "android": "MaiChat/android/MaiChat/app/src/main/java/ui/com/kongshang/maichat/MaiChatTypographyTokens.java",
    "ios": "MaiChat/ios/MaiChat/MaiChatCore/Chat/AppTypographyTokens.swift",
}
ALL_OUTPUTS = {**OUTPUTS,
    "android_light": "MaiChat/android/MaiChat/app/src/main/res/values/presentation-generated.xml",
    "android_dark": "MaiChat/android/MaiChat/app/src/main/res/values-night/presentation-generated.xml",
}


class GeneratorTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        for name in ["MaiChat/scripts/generate-typography.py", "MaiChat/Presentation/typography.json",
                     "MaiChat/Presentation/appearance.json"]:
            target = self.root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)

    def run_generator(self, *args, success=True):
        result = subprocess.run([sys.executable, "-X", "utf8", str(self.root / "MaiChat/scripts/generate-typography.py"), *args],
                                capture_output=True, text=True, encoding="utf-8")
        if success:
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0)
        return result

    def configure(self, change):
        path = self.root / "MaiChat/Presentation/appearance.json"
        config = json.loads(path.read_text(encoding="utf-8"))
        change(config)
        path.write_text(json.dumps(config), encoding="utf-8")

    def output_bytes(self):
        return {name: (self.root / path).read_bytes() for name, path in ALL_OUTPUTS.items()}

    def test_classic_preserves_default_color_contract(self):
        self.run_generator()
        cpp = (self.root / OUTPUTS["desktop"]).read_text(encoding="utf-8")
        base = json.loads((ROOT / "MaiChat/Presentation/typography.json").read_text(encoding="utf-8"))
        for role, value in base["colors"].items():
            self.assertIn(f'k{role[0].upper() + role[1:]}Color = "{value}";', cpp)
        self.assertIn('kStyleId = "classic"', cpp)

    def test_four_presets_change_real_surface_or_contour_not_only_names(self):
        seen = {platform: set() for platform in OUTPUTS}
        markers = {"desktop": ["kPageColor", "kPopupBorderColor", "kPopupRadius"],
                   "ios": ["pageColor", "popupBorderColor", "popupRadius"],
                   "android": ["PAGE_COLOR", "POPUPBORDER_COLOR", "POPUP_RADIUS"]}
        for style in ["classic", "soft", "contrast", "redline"]:
            self.run_generator("--style", style)
            for platform, path in OUTPUTS.items():
                lines = (self.root / path).read_text(encoding="utf-8").splitlines()
                seen[platform].add(tuple(line for line in lines if any(m + " " in line or m + ":" in line for m in markers[platform])))
        for platform, values in seen.items():
            self.assertEqual(len(values), 4, platform)

    def test_platform_generation_does_not_touch_other_hosts(self):
        self.run_generator()
        original = self.output_bytes()
        self.configure(lambda c: c.update(selected_style="soft"))
        self.run_generator("--platform", "desktop")
        changed = self.output_bytes()
        self.assertNotEqual(original["desktop"], changed["desktop"])
        for platform in ALL_OUTPUTS:
            if platform != "desktop":
                self.assertEqual(original[platform], changed[platform])
        self.run_generator("--platform", "desktop", "--check")
        self.run_generator("--check", success=False)

    def test_invalid_configuration_fails_before_writing_any_output(self):
        self.run_generator()
        original = self.output_bytes()
        for change in [lambda c: c.update(selected_style="missing"),
                       lambda c: c["styles"]["classic"]["colors"].update(unknownRole="#ffffff"),
                       lambda c: c["styles"]["classic"]["colors"].update(panel="red"),
                       lambda c: c["styles"]["classic"].update(popup_border_width=0),
                       lambda c: c["styles"]["classic"]["colors"].update(text="#ffffff"),
                       lambda c: c["styles"]["classic"].update(title="Broken\u0001title"),
                       lambda c: c["styles"]["classic"].update(title="Broken\ud800title"),
                       lambda c: c.update(schema_version=2)]:
            shutil.copyfile(ROOT / "MaiChat/Presentation/appearance.json", self.root / "MaiChat/Presentation/appearance.json")
            self.configure(change)
            self.run_generator(success=False)
            self.assertEqual(original, self.output_bytes())

    def test_unknown_preview_style_fails_without_outputs(self):
        self.run_generator("--style", "missing", success=False)
        self.assertFalse(any((self.root / path).exists() for path in ALL_OUTPUTS.values()))

    def test_unchanged_generation_preserves_output_mtime(self):
        self.run_generator()
        before = {n: (self.root / p).stat().st_mtime_ns for n, p in ALL_OUTPUTS.items()}
        self.run_generator()
        self.assertEqual(before, {n: (self.root / p).stat().st_mtime_ns for n, p in ALL_OUTPUTS.items()})


if __name__ == "__main__":
    unittest.main()
