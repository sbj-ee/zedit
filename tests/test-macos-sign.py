#!/usr/bin/env python3
"""Tests for Developer ID signing that run without Apple secrets.
The signing-order test uses fake macOS tools, so it runs on Linux and macOS."""
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "macos_sign_notarize.sh"
SECRETS = [
    "MACOS_CERT_P12_BASE64",
    "MACOS_CERT_PASSWORD",
    "APPLE_TEAM_ID",
    "ASC_KEY_ID",
    "ASC_ISSUER_ID",
    "ASC_KEY_P8_BASE64",
]

FAKE_FILE = """#!/usr/bin/env python3
import sys
data = open(sys.argv[-1], "rb").read(7)
print("Mach-O 64-bit executable arm64" if data == b"EXECMAC" else
      "Mach-O 64-bit dynamically linked" if data == b"LIBMACO" else "ASCII text")
"""
FAKE_CODESIGN = """#!/usr/bin/env python3
import json, os, sys
with open(os.environ["CODESIGN_LOG"], "a") as f:
    print(json.dumps(sys.argv[1:]), file=f)
"""


class MacOSSignTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.env = {k: v for k, v in os.environ.items() if k not in SECRETS}
        self.env["RUNNER_TEMP"] = str(self.dir / "runner")
        bindir = self.dir / "bin"
        bindir.mkdir()
        for name, content in (("file", FAKE_FILE), ("codesign", FAKE_CODESIGN)):
            p = bindir / name
            p.write_text(content)
            p.chmod(0o755)
        self.env["PATH"] = str(bindir) + os.pathsep + self.env["PATH"]
        self.log = self.dir / "codesign.log"
        self.env["CODESIGN_LOG"] = str(self.log)

    def run_script(self, *args, env=None):
        return subprocess.run(["bash", str(SCRIPT), *args], env=env or self.env,
                              text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def full_env(self):
        env = dict(self.env)
        for i, name in enumerate(SECRETS):
            env[name] = "private-test-value-%d" % i
        return env

    def test_all_secrets_present(self):
        r = self.run_script("detect", env=self.full_env())
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertNotIn("private-test-value", r.stdout + r.stderr)

    def test_every_missing_secret_fails(self):
        for name in SECRETS:
            with self.subTest(name=name):
                env = self.full_env()
                env[name] = ""
                for command in ("detect", "setup-keychain"):
                    r = self.run_script(command, env=env)
                    self.assertNotEqual(r.returncode, 0)
                    self.assertIn("::error::", r.stderr)
                    self.assertIn(name, r.stderr)
                    self.assertNotIn("private-test-value", r.stdout + r.stderr)
                self.assertFalse((self.dir / "runner" / "zedit-notarize").exists())

    def test_no_secrets_names_all(self):
        r = self.run_script("detect")
        self.assertNotEqual(r.returncode, 0)
        for name in SECRETS:
            self.assertIn(name, r.stderr)

    def test_notarize_requires_notary_secrets(self):
        dmg = self.dir / "test.dmg"
        dmg.write_text("dmg")
        r = self.run_script("notarize-dmg", str(dmg), str(self.dir))
        self.assertNotEqual(r.returncode, 0)
        for name in SECRETS[3:]:
            self.assertIn(name, r.stderr)

    def test_signs_inside_out_with_hardened_runtime(self):
        app = self.dir / "ze.app"
        files = {
            "Contents/MacOS/ze": b"EXECMAC",
            "Contents/MacOS/helper": b"EXECMAC",
            "Contents/Frameworks/libtest.dylib": b"LIBMACO",
            "Contents/Frameworks/Outer.framework/Versions/A/Outer": b"LIBMACO",
            "Contents/Frameworks/Outer.framework/Versions/A/Frameworks/Inner.framework/Inner": b"LIBMACO",
            "Contents/PlugIns/plugin.bundlefile": b"LIBMACO",
            "Contents/Resources/note.txt": b"text",
            "Contents/CodeResources": b"ticket",
        }
        for name, data in files.items():
            p = app / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        link = app / "Contents/Frameworks/Outer.framework/Versions/Current"
        link.symlink_to("A")
        r = self.run_script("sign-app", str(app), "TESTIDENTITY")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()]
        signs = [c for c in calls if "--sign" in c]
        targets = [str(Path(c[-1]).relative_to(app)) if c[-1] != str(app) else "." for c in signs]
        expected = [
            "Contents/Frameworks/libtest.dylib",
            "Contents/PlugIns/plugin.bundlefile",
            "Contents/Frameworks/Outer.framework/Versions/A/Frameworks/Inner.framework",
            "Contents/Frameworks/Outer.framework",
            "Contents/MacOS/helper",
            ".",
        ]
        self.assertEqual([targets.index(e) for e in expected],
                         sorted(targets.index(e) for e in expected))
        self.assertEqual(targets[-1], ".")
        self.assertNotIn("Contents/Resources/note.txt", targets)
        self.assertNotIn("Contents/CodeResources", targets)
        for c in signs:
            self.assertIn("--timestamp", c)
            self.assertEqual(c[c.index("--options") + 1], "runtime")
            self.assertNotIn("--deep", c)
            self.assertNotIn("--entitlements", c)
        self.assertEqual(calls[-1], ["--verify", "--deep", "--strict", "--verbose=2", str(app)])

    def test_cleanup_removes_key_files(self):
        state = self.dir / "runner" / "zedit-notarize"
        state.mkdir(parents=True)
        for name in ("developer-id.p12", "AuthKey.p8", "keychain-pass", "identity"):
            (state / name).write_text("test")
        for _ in range(2):
            r = self.run_script("cleanup")
            self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(list(state.iterdir()), [])

    def test_only_release_workflow_uses_apple_secrets(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text()
        release = (ROOT / ".github/workflows/release.yml").read_text()
        mac = release[release.index("\n  macos:\n"):release.index("\n  publish:\n")]
        self.assertNotIn("environment:", mac)
        for name in SECRETS:
            self.assertNotIn(name, ci)
            self.assertIn("secrets." + name, mac)


if __name__ == "__main__":
    unittest.main()
