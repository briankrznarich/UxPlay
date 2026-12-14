"""Exercise installer control flow with fake package managers/build tools only."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
STUB = r'''
import json, os, pathlib, sys
name = pathlib.Path(sys.argv[0]).name
args = sys.argv[1:]
with open(os.environ['FAKE_LOG'], 'a') as log:
    log.write(json.dumps([name, *args]) + '\n')
if name == 'id': print(os.environ.get('FAKE_UID', '1000'))
elif name == 'uname': print('Darwin')
elif name == 'brew':
    if args[0] == '--prefix':
        prefix = os.environ['FAKE_BREW_PREFIX']
        print(prefix + '/opt/openssl@3' if len(args) > 1 else prefix)
    elif args[:2] == ['list', '--versions']:
        sys.exit(0 if os.environ.get('FAKE_INSTALLED') == '1' else 1)
elif name == 'sudo':
    # Log the privileged command, without ever executing it.
    sys.exit(0)
elif name == 'gst-inspect-1.0':
    sys.exit(1 if args[0] == os.environ.get('FAKE_MISSING_PLUGIN') else 0)
elif name == 'cmake':
    if '--build' in args:
        if os.environ.get('FAKE_BUILD_FAIL'): sys.exit(42)
        binary = pathlib.Path(args[args.index('--build') + 1]) / 'uxplay'
        binary.write_text('#!/bin/sh\nexit 99\n')
        binary.chmod(0o755)
    elif '--fresh' in args:
        source = args[args.index('-S') + 1]
        build = pathlib.Path(args[args.index('-B') + 1])
        (build / 'CMakeCache.txt').write_text('CMAKE_HOME_DIRECTORY:INTERNAL=' + source + '\n')
'''


class SetupTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="uxplay-setup-test-")
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name).resolve()
        self.project = self.base / "repo with spaces '$"
        (self.project / "scripts").mkdir(parents=True)
        for name in ("setup-macos.sh", "setup-ubuntu.sh", "scripts/setup-common.sh"):
            shutil.copyfile(ROOT / name, self.project / name)
        (self.project / "CMakeLists.txt").write_text("# test source directory\n")
        self.prefix = self.base / "brew with spaces"
        self.bin = self.prefix / "bin"
        self.bin.mkdir(parents=True)
        stub = self.bin / "stub"
        stub.write_text("#!" + sys.executable + "\n" + STUB)
        stub.chmod(0o755)
        for name in ("id", "uname", "brew", "xcode-select", "xcrun", "cmake",
                     "pkg-config", "gst-inspect-1.0", "sudo", "systemctl"):
            (self.bin / name).symlink_to(stub)
        self.log = self.base / "commands.jsonl"
        self.env = os.environ.copy()
        self.env.update(PATH=str(self.bin) + ":/usr/bin:/bin:/usr/sbin:/sbin",
                        FAKE_LOG=str(self.log), FAKE_BREW_PREFIX=str(self.prefix),
                        TEST_PROJECT_DIR=str(self.project))

    def run_setup(self, *args, platform="macos", expected=0, **env):
        environment = dict(self.env, **env)
        if platform == "ubuntu":
            # Only replace host identification; all package/build logic runs.
            driver = '''set -euo pipefail
project_dir=$TEST_PROJECT_DIR
source "$project_dir/scripts/setup-common.sh"
setup_require_ubuntu() { :; }
setup_main ubuntu "$@"
'''
            command = ["/bin/bash", "-c", driver, "setup-test", *args]
        else:
            command = ["/bin/bash", str(self.project / "setup-macos.sh"), *args]
        result = subprocess.run(command, cwd=self.base, env=environment,
                                stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        return result, calls

    def test_macos_installs_missing_formulae_and_builds_from_any_directory(self):
        result, calls = self.run_setup("--yes", "--jobs", "2", "--build-dir", "build/custom dir")
        install = next(call for call in calls if call[:2] == ["brew", "install"])
        self.assertEqual(set(install[2:]), {"cmake", "pkgconf", "git", "openssl@3", "libplist", "glib", "gstreamer"})
        configure = next(call for call in calls if call[:2] == ["cmake", "--fresh"])
        for flag in ("-DENABLE_FLEETPOST=ON", "-DENABLE_MULTIDEVICE=ON", "-DUSE_DNS_SD=ON", "-DUSE_MDNS=OFF"):
            self.assertIn(flag, configure)
        self.assertIn(str(self.project / "build/custom dir"), configure)
        self.assertIn("-DOPENSSL_ROOT_DIR=" + str(self.prefix / "opt/openssl@3"), configure)
        self.assertTrue(any(arg.startswith("-DUXPLAY_PKG_CONFIG_PATH=") for arg in configure))
        self.assertIn(["cmake", "--build", str(self.project / "build/custom dir"), "--target", "uxplay", "--parallel", "2"], calls)
        self.assertIn("No receiver was started", result.stdout)

    def test_macos_reuses_installed_packages(self):
        _, calls = self.run_setup("--yes", FAKE_INSTALLED="1")
        self.assertFalse(any(call[:2] == ["brew", "install"] for call in calls))
        self.assertFalse(any(call[0] == "sudo" for call in calls))

    def test_skip_deps_builds_without_package_or_service_mutations(self):
        for platform in ("macos", "ubuntu"):
            with self.subTest(platform=platform):
                self.log.unlink(missing_ok=True)
                _, calls = self.run_setup("--skip-deps", platform=platform)
                self.assertFalse(any(call[0] == "sudo" or call[:2] == ["brew", "install"] for call in calls))
                self.assertTrue(any(call[:2] == ["cmake", "--build"] for call in calls))

    def test_ubuntu_installs_decoders_and_external_dns_sd(self):
        result, calls = self.run_setup("--yes", platform="ubuntu")
        install = next(call for call in calls if "libgstreamer1.0-dev" in call)
        for package in ("build-essential", "libssl-dev", "libplist-dev", "libglib2.0-dev",
                        "libavahi-compat-libdnssd-dev", "avahi-daemon", "gstreamer1.0-libav",
                        "gstreamer1.0-plugins-bad", "gstreamer1.0-gl"):
            self.assertIn(package, install)
        self.assertIn(["sudo", "add-apt-repository", "--yes", "universe"], calls)
        self.assertIn("Built:", result.stdout)

    def test_bad_arguments_root_and_missing_confirmation_stop_before_install(self):
        for args, env in [(["--jobs", "0"], {}), (["--jobs"], {}), (["--unknown"], {}),
                          (["--yes"], {"FAKE_UID": "0"}), ([], {})]:
            with self.subTest(args=args, env=env):
                self.log.unlink(missing_ok=True)
                _, calls = self.run_setup(*args, expected=1, **env)
                self.assertFalse(any(call[0] in ("sudo", "cmake") or call[:2] == ["brew", "install"] for call in calls))

    def test_help_requires_no_prerequisites(self):
        result, calls = self.run_setup("--help", FAKE_UID="0")
        self.assertIn("--skip-deps", result.stdout)
        self.assertEqual(calls, [])

    def test_foreign_cache_is_preserved(self):
        build = self.project / "build/fp"
        build.mkdir(parents=True)
        cache = build / "CMakeCache.txt"
        original = "CMAKE_HOME_DIRECTORY:INTERNAL=/some/other/project\n"
        cache.write_text(original)
        self.run_setup("--yes", expected=1)
        self.assertEqual(cache.read_text(), original)

    def test_missing_runtime_plugin_prevents_successful_build(self):
        result, calls = self.run_setup("--skip-deps", expected=1, FAKE_MISSING_PLUGIN="avdec_h264")
        self.assertIn("Missing GStreamer element avdec_h264", result.stderr)
        self.assertFalse(any(call[0] == "cmake" for call in calls))

    def test_build_failure_is_not_reported_as_success(self):
        result, _ = self.run_setup("--skip-deps", expected=42, FAKE_BUILD_FAIL="1")
        self.assertNotIn("Built:", result.stdout)


if __name__ == "__main__":
    unittest.main()
