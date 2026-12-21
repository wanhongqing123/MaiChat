"""Offline checks for the official Windows package and its deployment."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch


script = Path(__file__).resolve().parents[1] / "scripts/stage-codex-connector.py"
spec = importlib.util.spec_from_file_location("connector_release", script)
connector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(connector)


class WindowsConnectorReleaseTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.cache = self.root / "cache"
        self.output = self.root / "connector"
        self.info = connector.release("windows")
        self.archive = self.cache / self.info["tag"] / self.info["asset"]
        self.archive.parent.mkdir(parents=True)
        self.files = {name: name.encode() for name in self.info["files"]}
        self.files["codex-package.json"] = json.dumps(dict(
            layoutVersion=1, version=self.info["version"], target=self.info["target"], variant="codex",
            entrypoint="bin/codex.exe", execServer="bin/codex-exec-server.exe",
            resourcesDir="codex-resources", pathDir="codex-path")).encode()
        hashes = {name: hashlib.sha256(data).hexdigest() for name, data in self.files.items()}
        self.info["files"] = hashes
        self.make_archive()

    def make_archive(self, extra=None):
        with tarfile.open(self.archive, "w:gz") as out:
            for name, data in self.files.items():
                member = tarfile.TarInfo(name)
                member.size = len(data)
                out.addfile(member, io.BytesIO(data))
            if extra:
                out.addfile(extra)
        self.info["archive_sha256"] = connector.sha256(self.archive)

    def test_complete_package_and_offline_reuse(self):
        data = self.archive.read_bytes()
        self.archive.unlink()

        def download(args, check):
            self.assertTrue(check)
            self.assertEqual(args[-1], f"https://github.com/openai/codex/releases/download/{self.info['tag']}/{self.info['asset']}")
            Path(args[args.index("--output") + 1]).write_bytes(data)

        with patch.object(connector.subprocess, "run", side_effect=download) as get:
            connector.stage(self.cache, self.output, self.info)
            connector.stage(self.cache, self.output, self.info)
            self.assertEqual(get.call_count, 1)
        connector.verify(self.output, self.info)
        for path in ("bin/codex.exe", "codex-path/rg.exe", "codex-resources/codex-command-runner.exe",
                     "codex-resources/voice/bin/codex-voice-host.exe", "codex-resources/voice/licenses/LGPL-2.1.txt"):
            self.assertTrue((self.output / path).is_file(), path)

    def test_corrupt_cache_cannot_replace_existing_build(self):
        self.output.mkdir()
        old = self.output / "codex.exe"
        old.write_bytes(b"old")
        self.archive.write_bytes(b"corrupt")
        with self.assertRaisesRegex(RuntimeError, "Corrupt Codex cache"):
            connector.stage(self.cache, self.output, self.info)
        self.assertEqual(old.read_bytes(), b"old")

    def test_missing_helper_or_changed_dll_is_repaired(self):
        connector.stage(self.cache, self.output, self.info)
        (self.output / "bin/codex-code-mode-host.exe").unlink()
        (self.output / "codex-resources/voice/bin/opus.dll").write_bytes(b"bad")
        connector.stage(self.cache, self.output, self.info)
        connector.verify(self.output, self.info)

    def test_incomplete_archive_fails_without_publishing(self):
        del self.files["codex-path/rg.exe"]
        self.make_archive()
        with self.assertRaisesRegex(RuntimeError, "file list differs"):
            connector.stage(self.cache, self.output, self.info)
        self.assertFalse(self.output.exists())

    def test_legacy_layout_is_replaced_and_unknown_files_are_preserved(self):
        self.output.mkdir()
        old = self.output / "codex.exe"
        old.write_bytes(b"old")
        connector.stage(self.cache, self.output, self.info)
        self.assertFalse(old.exists())
        unknown = self.output / "user.txt"
        unknown.write_text("keep")
        with self.assertRaises(RuntimeError):
            connector.stage(self.cache, self.output, self.info)
        self.assertEqual(unknown.read_text(), "keep")

    def test_links_duplicates_and_traversal_are_rejected(self):
        link = tarfile.TarInfo("bin/link")
        link.type = tarfile.SYMTYPE
        link.linkname = "../outside"
        for extra in (link, tarfile.TarInfo("bin/codex.exe"), tarfile.TarInfo("../outside")):
            self.make_archive(extra)
            with self.assertRaisesRegex(RuntimeError, "Unexpected Codex archive entry"):
                connector.stage(self.cache, self.output, self.info)
            self.assertFalse(self.output.exists())

    def test_placeholder_version_rejected_even_with_matching_hash(self):
        name = "codex-package.json"
        self.files[name] = self.files[name].replace(self.info["version"].encode(), b"0.0.0")
        self.info["files"][name] = hashlib.sha256(self.files[name]).hexdigest()
        self.make_archive()
        with self.assertRaisesRegex(RuntimeError, "layout or version"):
            connector.stage(self.cache, self.output, self.info)


if __name__ == "__main__":
    unittest.main()
