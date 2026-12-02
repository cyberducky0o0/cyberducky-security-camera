"""Regression tests for accidental publication, using synthetic values only."""
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_public as guard


def snapshot(**extra):
    files = {"README.md": b"Public source\n", **extra}
    files[guard.MANIFEST] = ("\n".join(sorted([*files, guard.MANIFEST])) + "\n").encode()
    return files


class PublicationTests(unittest.TestCase):
    def test_clean_snapshot(self):
        self.assertEqual(guard.check_snapshot(snapshot()), [])

    def test_unlisted_and_force_added_private_files(self):
        for name in ("sdkconfig", "sdkconfig.old", "build/config/sdkconfig.h",
                     ".env.local", ".vscode/settings.json", "firmware.bin", "notes.txt"):
            with self.subTest(name=name):
                files = snapshot()
                files[name] = b"private"
                self.assertTrue(guard.check_snapshot(files))

    def test_manifest_cannot_opt_in_private_paths(self):
        for name in ("../outside", "/absolute", "build-debug/app.elf", "sdkconfig",
                     ".github/skills/private.md"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                guard.manifest_names(name.encode())

    def test_low_entropy_config_and_kconfig_default(self):
        config_name = b"CONFIG_" + b"ESP32CAM_WIFI_PASSWORD"
        data = config_name + b'="' + b"test-only-value" + b'"\n'
        self.assertTrue(guard.check_content("README.md", data, ()))
        kconfig = b"menu test\n config " + config_name[7:] + b'\n string "Wi-Fi"\n default "' + b"test-only-value" + b'"\n'
        self.assertTrue(guard.check_content("Kconfig.projbuild", kconfig, ()))
        self.assertEqual(guard.check_content("Kconfig.projbuild", kconfig.replace(b"test-only-value", b""), ()), [])

    def test_known_value_is_detected_in_binary(self):
        value = b"synthetic" + b"-private-value"
        self.assertTrue(guard.check_content("hardware/preview/test.png", b"\0" + value, {value}))

    def test_metadata_and_personal_path(self):
        import struct
        data = b"\x89PNG\r\n\x1a\n" + struct.pack(">I", 0) + b"eXIf" + b"\0" * 4
        self.assertTrue(guard.check_content("test.png", data, ()))
        home_path = b"/Users/" + b"example-person/private"
        self.assertTrue(guard.check_content("README.md", home_path, ()))

    def test_staged_bytes_not_clean_working_copy(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            files = snapshot()
            for name, data in files.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            staged = b"CONFIG_" + b"ESP32CAM_STREAM_KEY" + b'="' + b"synthetic-key" + b'"'
            (root / "README.md").write_bytes(staged)
            subprocess.run(["git", "-C", str(root), "add", "."], check=True)
            (root / "README.md").write_text("Clean working copy")
            indexed = guard.collect_index(root)
            self.assertEqual(indexed["README.md"], staged)
            self.assertTrue(guard.check_snapshot(indexed))

    def test_symlink_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            (root / "tools").mkdir()
            (root / guard.MANIFEST).write_text("README.md\n" + guard.MANIFEST + "\n")
            (root / "private.txt").write_text("synthetic")
            (root / "README.md").symlink_to("private.txt")
            with self.assertRaises(ValueError):
                guard.collect_worktree(root)

    def test_export_contains_only_checked_bytes(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "sdkconfig").write_text("local only")
            files = snapshot()
            with zipfile.ZipFile(guard.export_zip(root, files)) as archive:
                self.assertEqual(set(archive.namelist()), {"cyberducky-vision/" + name for name in files})
                for name, data in files.items():
                    self.assertEqual(archive.read("cyberducky-vision/" + name), data)


if __name__ == "__main__":
    unittest.main()
