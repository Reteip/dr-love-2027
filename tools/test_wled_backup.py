import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from wled_backup import backup


class WledBackupTests(unittest.TestCase):
    def test_backup_saves_both_json_files_without_exposing_contents(self) -> None:
        config = json.dumps({"um": {"DrLove Ladder": {"enabled": True}}}).encode()
        presets = json.dumps({"2": {"n": "Dr Love - Kloppend hart"}}).encode()

        with tempfile.TemporaryDirectory() as temp_dir:
            with patch("wled_backup.fetch", side_effect=[config, presets]) as fetch:
                target = backup("http://drlove.local/", Path(temp_dir))

            self.assertEqual(fetch.call_args_list[0].args[0], "http://drlove.local/json/cfg")
            self.assertIn("/edit?func=download&path=%2Fpresets.json", fetch.call_args_list[1].args[0])
            self.assertEqual((target / "cfg.json").read_bytes(), config)
            self.assertEqual((target / "presets.json").read_bytes(), presets)
            self.assertIn("cfg.json", (target / "manifest.txt").read_text())
            self.assertEqual((target.stat().st_mode & 0o777), 0o700)
            self.assertEqual(((target / "cfg.json").stat().st_mode & 0o777), 0o600)

    def test_invalid_json_does_not_create_backup_directory(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir) / "backups"
            with patch("wled_backup.fetch", side_effect=[b"not-json", b"{}"]):
                with self.assertRaises(RuntimeError):
                    backup("http://drlove.local", root)
            self.assertFalse(root.exists())


if __name__ == "__main__":
    unittest.main()
