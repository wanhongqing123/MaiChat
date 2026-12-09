"""Run an explicitly selected isolated native keyboard control or IME diagnostic.

This entry never builds/replaces the product APK, reads normal app data, changes
the device IME, or treats an input-delivery failure as a skipped test.
"""
from pathlib import Path
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import time

TARGET = "com.kongshang.maichat.isolated"
TEST = TARGET + ".test"
NORMAL = "com.kongshang.maichat"
RUNNER = "androidx.test.runner.AndroidJUnitRunner"
CONTROL_CASES = {"passive-remeasure", "explicit-rectangle", "changed-selection",
                 "descendant-accessibility", "public-window-component-dpad-not-broker",
                 "owned-non-ime-system-broker"}
DIAGNOSTIC_CASES = {"default-ime-window-system-broker-diagnostic"}


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--adb", required=True, type=Path)
    parser.add_argument("--aapt2", required=True, type=Path)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--expected-model", required=True)
    parser.add_argument("--test-apk", required=True, type=Path)
    parser.add_argument("--expected-test-sha256", required=True)
    parser.add_argument("--expected-target-sha256", required=True)
    parser.add_argument("--expected-current-test-sha256", required=True,
                        help="Exact installed isolated test SHA, or 'absent' for first installation")
    parser.add_argument("--expected-normal-sha256", required=True)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--mode", choices=("controls", "default-ime-diagnostic"), default="controls")
    return parser.parse_args(argv)


def run(args):
    for path in (args.adb, args.aapt2, args.test_apk):
        if not path.is_file():
            raise ValueError("Required tool/APK does not exist: " + str(path))
    for value in (args.expected_test_sha256, args.expected_target_sha256, args.expected_normal_sha256):
        if not re.fullmatch(r"[0-9a-f]{64}", value):
            raise ValueError("Expected APK identity must be a lowercase SHA256")
    previous = args.expected_current_test_sha256
    if previous != "absent" and not re.fullmatch(r"[0-9a-f]{64}", previous):
        raise ValueError("Invalid previous isolated test APK identity")
    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=False)

    def command(argv, timeout=60):
        return subprocess.run([str(x) for x in argv], stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=timeout, check=False)

    def adb(*argv, timeout=60):
        return command((args.adb, "-s", args.serial, *argv), timeout)

    def query(*argv):
        reply = adb(*argv)
        reply.check_returncode()
        return reply.stdout.decode("utf8", errors="strict").strip()

    def apk_hash(package, allow_absent=False):
        reply = adb("shell", "pm", "path", package)
        lines = reply.stdout.decode("utf8", errors="strict").strip().splitlines()
        if allow_absent and not lines:
            return None
        reply.check_returncode()
        if len(lines) != 1 or not lines[0].startswith("package:/data/app/"):
            raise RuntimeError("Expected exactly one installed base APK for " + package)
        remote = lines[0].removeprefix("package:")
        digest = query("shell", "sha256sum", remote).split()[0]
        if not re.fullmatch(r"[0-9a-f]{64}", digest):
            raise RuntimeError("Invalid installed APK digest")
        return digest

    frozen_test = out / "input-test.apk"
    shutil.copyfile(args.test_apk, frozen_test)
    record = {"mode": args.mode, "serial": args.serial, "productPackage": TARGET,
              "testAPK": str(args.test_apk.resolve()), "testSHA256": sha256(args.test_apk),
              "frozenTestAPK": str(frozen_test),
              "normalAccountChatClipboardRead": False, "productAPKReplaced": False,
              "globalImeChanged": False, "passed": False, "evidence": []}
    record["runnerSHA256"] = sha256(Path(__file__))
    record["defaultImeDiagnosticRequested"] = args.mode == "default-ime-diagnostic"
    record["scope"] = "Isolated native views only; not normal product/physical keyboard acceptance"
    instrumentation_started = False
    started = time.time()
    try:
        if sha256(frozen_test) != args.expected_test_sha256 or record["testSHA256"] != args.expected_test_sha256:
            raise RuntimeError("Test APK does not match the frozen build receipt")
        if query("get-state") != "device" or query("shell", "getprop", "ro.product.model") != args.expected_model:
            raise RuntimeError("The explicitly selected owned device is not ready")
        record["deviceSdk"] = query("shell", "getprop", "ro.build.version.sdk")
        badging = command((args.aapt2, "dump", "badging", frozen_test))
        badging.check_returncode()
        text = badging.stdout.decode("utf8")
        if not re.search(r"^package: name='" + re.escape(TEST) + r"'", text, re.M):
            raise RuntimeError("Refuse an APK outside the isolated test package")
        manifest = command((args.aapt2, "dump", "xmltree", "--file", "AndroidManifest.xml", frozen_test))
        manifest.check_returncode()
        tree = manifest.stdout.decode("utf8")
        sections = list(re.finditer(r"(?m)^([ \t]*)E: instrumentation\b[^\n]*\n", tree))
        if len(sections) != 1:
            raise RuntimeError("Expected one instrumentation declaration")
        header = sections[0]
        indentation = len(header[1].expandtabs())
        attributes = []
        for line in tree[header.end():].splitlines():
            if line.lstrip().startswith("E:") and len(line.expandtabs()) - len(line.expandtabs().lstrip()) <= indentation:
                break
            attributes.append(line)
        section = "\n".join(attributes)
        if not re.search(r':targetPackage\([^)]*\)="' + re.escape(TARGET) + '"', section) \
                or not re.search(r':name\([^)]*\)="' + re.escape(RUNNER) + '"', section):
            raise RuntimeError("Refuse an instrumentation targeting another application")
        if apk_hash(TARGET) != args.expected_target_sha256 or apk_hash(NORMAL) != args.expected_normal_sha256:
            raise RuntimeError("Product/normal APK changed; do not operate a different task")
        before_test = apk_hash(TEST, allow_absent=True)
        if before_test != (None if previous == "absent" else previous):
            raise RuntimeError("Isolated test APK belongs to a different task")
        record["normalBeforeSHA256"] = args.expected_normal_sha256
        record["targetBeforeSHA256"] = args.expected_target_sha256
        metadata = query("shell", "dumpsys", "package", TARGET)
        version = re.search(r"\bversionCode=(\d+)", metadata)
        record["installedIsolatedVersionCode"] = int(version[1]) if version else None
        install = adb("install", "-r", "-t", str(frozen_test), timeout=180)
        (out / "install.log").write_bytes(install.stdout + install.stderr)
        install.check_returncode()
        if b"Success" not in install.stdout or apk_hash(TEST) != record["testSHA256"]:
            raise RuntimeError("Isolated test installation did not match its input")
        diagnostic = args.mode == "default-ime-diagnostic"
        selected = "com.kongshang.maichat." + (
            "HistoryScrollViewDefaultImeDiagnosticTest" if diagnostic else "HistoryScrollViewInstrumentedTest")
        argv = ["shell", "am", "instrument", "-w", "-r", "-e", "class", selected]
        if diagnostic:
            argv += ["-e", "runDefaultImeKeyboardDiagnostic", "true"]
        argv += [TEST + "/" + RUNNER]
        record["selectedClass"] = selected
        instrumentation_started = True
        native = adb(*argv, timeout=180)
        raw = native.stdout + native.stderr
        (out / "native.log").write_bytes(raw)
        text = raw.decode("utf8", errors="replace")
        expected = 1 if diagnostic else 6
        record["expectedTests"] = expected
        record["adbExitCode"] = native.returncode
        case_results = []
        for directory in dict.fromkeys(re.findall(r"historyScrollEvidence=([^\r\n]+)", text)):
            if not re.fullmatch(re.escape("/storage/emulated/0/Android/data/" + TARGET +
                    "/files/history-scroll-controls/owned-history-scroll-") + r"[0-9a-f-]{36}", directory):
                raise RuntimeError("Unexpected evidence directory")
            for name in query("shell", "ls", "-1", directory).splitlines():
                if not re.fullmatch(r"[a-z0-9_-]{1,128}\.(?:png|json)", name):
                    raise RuntimeError("Unexpected owned evidence filename")
                reply = adb("exec-out", "cat", directory + "/" + name)
                reply.check_returncode()
                data = reply.stdout
                if name.endswith(".png"):
                    if len(data) > 20 * 1024 * 1024 or not data.startswith(b"\x89PNG\r\n\x1a\n"):
                        raise RuntimeError("Invalid owned screenshot")
                else:
                    if len(data) > 256 * 1024:
                        raise RuntimeError("Owned JSON is over budget")
                    value = json.loads(data)
                    if name == "result.json":
                        if value.get("applicationId") != TARGET:
                            raise RuntimeError("Owned result belongs to another product")
                        case_results.append({"case": value.get("case"),
                                             "assertionsPassed": value.get("assertionsPassed") is True})
                path = out / "evidence" / (directory.rsplit("/", 1)[-1] + "-" + name)
                path.parent.mkdir(exist_ok=True)
                path.write_bytes(data)
                record["evidence"].append({"path": str(path.relative_to(out)), "sha256": sha256(path)})
        success = "OK (" + str(expected) + (" test)" if expected == 1 else " tests)")
        record["caseResults"] = case_results
        expected_cases = DIAGNOSTIC_CASES if diagnostic else CONTROL_CASES
        complete_cases = len(case_results) == expected and {row["case"] for row in case_results} == expected_cases \
            and all(row["assertionsPassed"] for row in case_results)
        # AndroidJUnitRunner reports assumptions as -4, not just Ignore's -3.
        # The summary alone can say OK even when every method was skipped.
        record["passed"] = native.returncode == 0 and success in text and "FAILURES!!!" not in text \
            and not re.search(r"INSTRUMENTATION_STATUS_CODE: -[1-4]\b", text) and complete_cases
    except subprocess.TimeoutExpired as failure:
        # Only the explicitly owned fixture may be stopped after our timed-out run.
        if instrumentation_started:
            try:
                adb("shell", "am", "force-stop", TARGET)
            except Exception as cleanup_failure:
                record["timeoutCleanupError"] = str(cleanup_failure)
        record["error"] = str(failure)
    except Exception as failure:
        record["error"] = str(failure)
    finally:
        if "normalBeforeSHA256" in record:
            try:
                record["normalAfterSHA256"] = apk_hash(NORMAL)
                record["targetAfterSHA256"] = apk_hash(TARGET)
                if record["normalAfterSHA256"] != args.expected_normal_sha256 \
                        or record["targetAfterSHA256"] != args.expected_target_sha256:
                    record["passed"] = False
                    record["error"] = "An installed product APK changed"
            except Exception as failure:
                record["passed"] = False
                record["postCheckError"] = str(failure)
        record["seconds"] = time.time() - started
        (out / "receipt.json").write_text(json.dumps(record, indent=2), encoding="utf8")
        print(json.dumps({k: v for k, v in record.items() if k != "evidence"}), flush=True)
    return 0 if record["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(run(arguments()))
