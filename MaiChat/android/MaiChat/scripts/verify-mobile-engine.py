"""Check the packaged Android local engine without rejecting remote IM vocabulary."""
import argparse
import zipfile
from pathlib import Path


def verify(apk):
    with zipfile.ZipFile(apk) as archive:
        entries = archive.namelist()
        errors = [name for name in entries if name.lower().startswith("assets/thirdpartylicenses/codex_")
                  or (name.startswith("lib/") and "codex" in name.lower())]
        # Old IDs are still valid history metadata. We must not ship weights or the installer.
        errors.extend(name for name in entries if name.lower().endswith(".gguf")
                      or name.lower().startswith("assets/mailocalmodels/"))
        dex = [name for name in entries if name.startswith("classes") and name.endswith(".dex")]
        if not dex:
            errors.append("missing application dex")
        for name in dex:
            data = archive.read(name)
            for owner in (b"MaiMobileCodexBridge", b"MaiCodexConversationPanel", b"MaiAndroidCodexBackend",
                          b"MaiBundledPrimaryModel"):
                if b"Lcom/kongshang/maichat/" + owner + b";" in data:
                    errors.append(f"{name} contains {owner.decode()}")
        for abi in ("arm64-v8a", "armeabi-v7a"):
            name = f"lib/{abi}/libmaichat_agent.so"
            if name not in entries:
                errors.append(f"missing {name}")
                continue
            native = archive.read(name)
            for symbol in (b"MaiAccountToolBridge_nativeAttachMaiAgent", b"MaiAccountToolBridge_nativeInvocationCurrent",
                           b"AIAssistantController_nativeCreate"):
                if symbol not in native:
                    errors.append(f"{abi} missing {symbol.decode()}")
            for symbol in (b"MaiMobileCodexBridge_native", b"maiMobileCodexCreate", b"libcodex_maichat_agent.so"):
                if symbol in native:
                    errors.append(f"{abi} contains {symbol.decode()}")
        if errors:
            raise SystemExit("\n".join(errors))
        print(f"{apk.name}: MaiAgent and account tools present for both ABIs, no local Codex runtime or bundled primary weights")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("apk", type=Path)
    verify(parser.parse_args().apk)
