"""Offline migration regression; all temporary inputs live under the required F-drive artifact root."""
import argparse
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest


kRepo = Path(__file__).resolve().parents[1]
kSpec = importlib.util.spec_from_file_location("asset_spelling_migration", kRepo / "Scripts/MigrateAssetSpellings.py")
kMigration = importlib.util.module_from_spec(kSpec)
kSpec.loader.exec_module(kMigration)
kArtifactRoot = None


class MigrationTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(dir=kArtifactRoot, prefix="migration-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def Invoke(self, *arguments):
        with contextlib.redirect_stdout(io.StringIO()):
            return kMigration.Main([str(argument) for argument in arguments])

    def test_all_old_names_keep_runtime_semantics_and_unrelated_fields(self):
        for old in ("kHard", "kSoft", "kEditorOnly"):
            original = ('{\n  "_header": {"_dependencies": [{"_guid":"unchanged", "_type":"' + old + '"},'
                        '{"_type":"kBuild"},{"_type":"kBuildAndRuntime"}]}, "_type":"kSoft", "name":"中文"\n}')
            changed, count = kMigration.MigrateDocument(original)
            self.assertEqual(count, 1)
            self.assertEqual(changed, original.replace('"_type":"' + old + '"', '"_type":"kRuntime"', 1))
            self.assertEqual(kMigration.MigrateDocument(changed), (changed, 0))

    def test_escaped_json_value_bom_and_crlf_preserved(self):
        original = b'\xef\xbb\xbf{\r\n "_header":{"_dependencies":[{"_type":"k\\u0053oft"}]}\r\n}\r\n'
        changed, counts = kMigration.MigrateBytes(Path("material.alasset"), original)
        self.assertEqual(changed, original.replace(b'"k\\u0053oft"', b'"kRuntime"'))
        self.assertEqual(counts["dependency_types"], 1)

    def test_shader_changes_only_active_metadata(self):
        original = ('/*\r\n//info bein\r\n//ZTest: Nevel\r\n*/\r\n'
                    '//ZTest: Nevel\r\n//info bein\r\n//pass begin::\r\n'
                    '//ZTest: nEvEl\r\n//Stencil: {Ref:1, Comp:Nevel, Pass:Keep}\r\n'
                    '//name: Nevel\r\n//pass end::\r\n//info end\r\nfloat Nevel = 1;\r\n')
        changed, markers, comparisons = kMigration.MigrateShader(original)
        self.assertEqual((markers, comparisons), (1, 2))
        self.assertTrue(changed.startswith('/*\r\n//info bein\r\n//ZTest: Nevel\r\n*/\r\n//ZTest: Nevel'))
        self.assertIn('//ZTest: Never\r\n', changed)
        self.assertIn('Comp:Never', changed)
        self.assertIn('//name: Nevel', changed)
        self.assertTrue(changed.endswith('float Nevel = 1;\r\n'))
        self.assertEqual(kMigration.MigrateShader(changed), (changed, 0, 0))

    def test_dry_run_apply_backup_and_idempotence(self):
        source = self.root / "source"
        source.mkdir()
        original = b'{"_header":{"_dependencies":[{"_type":"kHard"}]}}'
        asset = source / "source.alasset"
        asset.write_bytes(original)
        self.assertEqual(self.Invoke(source), 0)
        self.assertEqual(self.Invoke(source, "--check"), 1)
        self.assertEqual(asset.read_bytes(), original)
        backup = self.root / "backup"
        report = self.root / "report.json"
        self.assertEqual(self.Invoke(source, "--apply", "--backup-dir", backup, "--report", report), 0)
        self.assertEqual((backup / asset.name).read_bytes(), original)
        self.assertEqual(json.loads(report.read_text())["changed_files"], 1)
        self.assertEqual(self.Invoke(source, "--check"), 0)

    def test_malformed_candidate_prevents_all_writes(self):
        source = self.root / "source"
        source.mkdir()
        valid = source / "a.json"
        original = b'{"_header":{"_dependencies":[{"_type":"kSoft"}]}}'
        valid.write_bytes(original)
        (source / "b.json").write_text('{"_type":"kHard"')
        backup = self.root / "backup"
        self.assertEqual(self.Invoke(source, "--apply", "--backup-dir", backup), 2)
        self.assertEqual(valid.read_bytes(), original)
        self.assertFalse(backup.exists())

    def test_derived_and_third_party_directories_are_excluded(self):
        for directory in ("Ext", "Library", "Intermediate", "Build", "node_modules"):
            path = self.root / directory / "old.hlsl"
            path.parent.mkdir()
            path.write_text("//info bein\n")
        self.assertEqual(self.Invoke(self.root, "--check"), 0)

    def test_apply_rejects_existing_or_nested_backup(self):
        source = self.root / "source"
        source.mkdir()
        for backup in (self.root, source / "nested-backup"):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.Invoke(source, "--apply", "--backup-dir", backup)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True, type=Path)
    options, remaining = parser.parse_known_args()
    kArtifactRoot = options.artifact_root.resolve()
    base = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not kArtifactRoot.is_relative_to(base) or kArtifactRoot == base:
        raise ValueError("Use a fresh task directory under F:/AiluEngine/TestArtifacts")
    kArtifactRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__, *remaining])
