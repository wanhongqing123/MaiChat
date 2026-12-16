"""Offline checks for the official standalone Codex release contract."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile


script = Path(__file__).resolve().parents[1] / "scripts/build-windows-connector.py"
spec = importlib.util.spec_from_file_location("connector_release", script)
connector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(connector)


class WindowsConnectorReleaseTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.archive = self.root / (connector.TAG + ".zip")
        self.source = self.root / "stage"

    def sample_zip(self, revision):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            archive.comment = revision.encode()
            archive.writestr(f"codex-{connector.TAG}/codex-rs/vendor/bubblewrap/COPYING", "license")
        return data.getvalue()

    def test_official_download_and_verified_cache(self):
        data = self.sample_zip(connector.RELEASE["commit"])
        def download(args, check):
            self.assertTrue(check)
            self.assertEqual(args[-1], f"https://codeload.github.com/openai/codex/zip/refs/tags/{connector.TAG}")
            Path(args[args.index("--output") + 1]).write_bytes(data)

        with patch.dict(connector.RELEASE, archive_sha256=hashlib.sha256(data).hexdigest()), \
                patch.object(connector.subprocess, "run", side_effect=download) as get:
            connector.extract(self.root, self.source)
            connector.extract(self.root, self.source)
            self.assertEqual(get.call_count, 1)
            self.archive.write_bytes(data + b"x")
            with self.assertRaisesRegex(RuntimeError, "Wrong Codex source"):
                connector.extract(self.root, self.source)

    def test_wrong_commit_is_rejected_before_extraction(self):
        data = self.sample_zip("a" * 40)
        self.archive.write_bytes(data)
        with patch.dict(connector.RELEASE, archive_sha256=hashlib.sha256(data).hexdigest()):
            with self.assertRaisesRegex(RuntimeError, "Unexpected Codex commit"):
                connector.extract(self.root, self.source)
        self.assertFalse(self.source.exists())

    def test_placeholder_workspace_and_unreviewed_lock_are_rejected(self):
        manifest = self.root / "Cargo.toml"
        manifest.write_text('[workspace.package]\nversion = "0.0.0"')
        with self.assertRaisesRegex(RuntimeError, "workspace version"):
            connector.prepare_workspace(self.root, [])
        manifest.write_text(f'[workspace.package]\nversion = "{connector.VERSION}"')
        (self.root / "Cargo.lock").write_bytes(b"unexpected")
        with patch.object(connector.subprocess, "run"), self.assertRaisesRegex(RuntimeError, "Cargo.lock"):
            connector.prepare_workspace(self.root, [])

    def test_wrong_helper_version_fails_before_compilation(self):
        (self.root / "Cargo.toml").write_text(f'[workspace.package]\nversion = "{connector.VERSION}"')
        (self.root / "Cargo.lock").write_bytes(b"lock")
        packages = [{"version": connector.VERSION, "targets": [{"name": name, "kind": ["bin"]}]}
                    for name in connector.BINS]
        packages[1]["version"] = "0.0.0"
        with patch.dict(connector.RELEASE, workspace_lock_sha256=hashlib.sha256(b"lock").hexdigest()), \
                patch.object(connector.subprocess, "run"), \
                patch.object(connector.subprocess, "check_output", return_value=json.dumps({"packages": packages})):
            with self.assertRaisesRegex(RuntimeError, connector.BINS[1]):
                connector.prepare_workspace(self.root, [])

    def test_only_exact_official_cli_version_passes(self):
        exe = self.root / "codex.exe"
        expected = f"codex-cli {connector.VERSION}"
        with patch.object(connector.subprocess, "check_output", return_value=expected + "\r\n") as check:
            self.assertEqual(connector.verify_version(exe), expected)
            self.assertEqual(check.call_args.args[0], [str(exe), "--version"])
            for value in ("", "codex-cli 0.0.0", "codex-cli 0.177.3", expected + "+custom", expected + "-alpha.1"):
                check.return_value = value
                with self.assertRaises(RuntimeError):
                    connector.verify_version(exe)


if __name__ == "__main__":
    unittest.main()
