"""Check a signed MaiChat development build. Only --install changes the phone."""

import argparse
from datetime import datetime, timezone
import hashlib
import mmap
from pathlib import Path
import plistlib
import subprocess


BUNDLE = "com.kongshang.maichat"


def require(condition, message):
    # Installation checks must also run under python -O.
    if not condition:
        raise SystemExit(message)


def check(app, device, team, build):
    info = plistlib.loads((app / "Info.plist").read_bytes())
    require(info["CFBundleIdentifier"] == BUNDLE and info["CFBundleVersion"] == build,
            "Unexpected MaiChat bundle or build")
    profile = plistlib.loads(subprocess.check_output(
        ["security", "cms", "-D", "-i", app / "embedded.mobileprovision"]))
    signed = plistlib.loads(subprocess.check_output(
        ["codesign", "-d", "--entitlements", ":-", app], stderr=subprocess.DEVNULL))
    require(device in profile["ProvisionedDevices"] and
            profile["ExpirationDate"] > datetime.now(timezone.utc).replace(tzinfo=None),
            "Profile expired or device missing")
    for source, grants in (("profile", profile["Entitlements"]), ("signature", signed)):
        require(grants.get("application-identifier") == f"{team}.{BUNDLE}" and
                grants.get("com.apple.developer.team-identifier") == team,
                f"Unexpected team or app in {source}")
        require(grants.get("aps-environment") == "development",
                f"Missing development APNs entitlement in {source}")

    # codesign requirements use SHA-1 certificate fingerprints. Check membership
    # without exporting any certificates or printing provisioning data.
    allowed = [f'certificate leaf = H"{hashlib.sha1(cert).hexdigest()}"'
               for cert in profile["DeveloperCertificates"]]
    require(allowed, "No signing certificates in profile")
    subprocess.run(["codesign", "--verify", "--deep", "--strict",
                    "-R", "=" + " or ".join(allowed), app], check=True)

    # Re-signing alone cannot enable the Swift delegate. Check the app executable
    # itself, since unrelated frameworks can also implement APNs callbacks.
    with (app / info["CFBundleExecutable"]).open("rb") as file, \
            mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as binary:
        for marker in (b"SessionPushDelegate", b"registerForRemoteNotifications",
                       b"application:didRegisterForRemoteNotificationsWithDeviceToken:"):
            require(binary.find(b"\0" + marker + b"\0") >= 0,
                    "Missing session push code. Check MAICHAT_SESSION_APNS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--device", required=True, help="iPhone provisioning UDID")
    parser.add_argument("--team", required=True)
    parser.add_argument("--build", required=True)
    parser.add_argument("--install", action="store_true", help="Install in place after checks")
    args = parser.parse_args()
    check(args.app, args.device, args.team, args.build)
    print(f"MaiChat {args.build} development APNs preflight passed", flush=True)
    if args.install:
        subprocess.run(["xcrun", "devicectl", "device", "install", "app",
                        "--device", args.device, args.app], check=True)
