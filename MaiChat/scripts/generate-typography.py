#!/usr/bin/env python3
"""Generate native presentation constants for the configured build-time style."""
import argparse
import copy
import json
import math
from pathlib import Path
import re
import sys
import unicodedata
from xml.sax.saxutils import escape


ROOT = Path(__file__).resolve().parents[2]
PLATFORM_OUTPUTS = {
    "ios": ["MaiChat/ios/MaiChat/MaiChatCore/Chat/AppTypographyTokens.swift"],
    "android": [
        "MaiChat/android/MaiChat/app/src/main/java/ui/com/kongshang/maichat/MaiChatTypographyTokens.java",
        "MaiChat/android/MaiChat/app/src/main/res/values/presentation-generated.xml",
        "MaiChat/android/MaiChat/app/src/main/res/values-night/presentation-generated.xml",
    ],
    "desktop": ["MaiChat/desktop/src/markdown/TypographyTokens.h"],
}
STYLE_KEYS = {"title", "description", "colors", "dark_colors", "popup_border_width", "popup_radius"}
banner = "// Generated from Presentation/typography.json and appearance.json; run generate-typography.py.\n"


def luminance(value):
    rgb = [int(value[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    linear = [v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in rgb]
    return sum(v * weight for v, weight in zip(linear, (0.2126, 0.7152, 0.0722)))


def validate_contrast(colors, context):
    for foreground, background, minimum in [
        ("text", "panel", 4.5), ("link", "panel", 4.5),
        ("onAccent", "accent", 4.5), ("onAccent", "danger", 4.5),
        ("popupBorder", "panel", 3.0),
    ]:
        lo, hi = sorted((luminance(colors[foreground]), luminance(colors[background])))
        ratio = (hi + 0.05) / (lo + 0.05)
        if ratio < minimum:
            raise ValueError(f"{context}: {foreground}/{background} contrast {ratio:.2f} is below {minimum}")


def resolve_style(spec, config, override=None):
    if not isinstance(config, dict) or set(config) != {"schema_version", "selected_style", "styles"}:
        raise ValueError("appearance.json requires only schema_version, selected_style and styles")
    if type(config["schema_version"]) is not int or config["schema_version"] != 1:
        raise ValueError("unsupported appearance schema_version (expected 1)")
    styles = config["styles"]
    if not isinstance(styles, dict) or not 3 <= len(styles) <= 5:
        raise ValueError("appearance.json must define 3 to 5 styles")
    selected = config["selected_style"]
    if not isinstance(selected, str) or selected not in styles:
        raise ValueError("selected_style must name an existing style")
    resolved = {}
    for name, style in styles.items():
        if not re.fullmatch(r"[a-z][a-z0-9_-]{0,31}", name):
            raise ValueError(f"invalid style id: {name!r}")
        if not isinstance(style, dict) or set(style) != STYLE_KEYS:
            raise ValueError(f"{name}: unexpected or missing style keys")
        if not isinstance(style["title"], str) or not style["title"].strip() or len(style["title"]) > 80:
            raise ValueError(f"{name}: title must be a short nonempty string")
        if any(unicodedata.category(char) in ("Cc", "Cs", "Zl", "Zp") for char in style["title"]):
            raise ValueError(f"{name}: title cannot contain controls, line separators or Unicode surrogates")
        if not isinstance(style["description"], str):
            raise ValueError(f"{name}: description must be a string")
        for metric, lower, upper in [("popup_border_width", 2, 4), ("popup_radius", 0, 32)]:
            value = style[metric]
            if type(value) not in (int, float) or not math.isfinite(value) or not lower <= value <= upper:
                raise ValueError(f"{name}: {metric} must be between {lower} and {upper}")
        result = copy.deepcopy(spec)
        for mode in ("colors", "dark_colors"):
            overrides = style[mode]
            if not isinstance(overrides, dict) or set(overrides) - set(spec[mode]):
                raise ValueError(f"{name}.{mode}: unknown color roles")
            result[mode].update(overrides)
            for role, value in result[mode].items():
                if not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
                    raise ValueError(f"{name}.{mode}.{role}: expected #RRGGBB")
                result[mode][role] = value.lower()
            validate_contrast(result[mode], f"{name}.{mode}")
        resolved[name] = result
    chosen = selected if override is None else override
    if chosen not in styles:
        raise ValueError(f"unknown style: {chosen}")
    return resolved[chosen], {**styles[chosen], "id": chosen}


def render(spec, style, base):
    roles, colors, spacing = spec["roles"], spec["colors"], spec["spacing"]
    dark_colors = spec["dark_colors"]

    swift = banner + "import Foundation\n\npublic enum AppTextRole: String, CaseIterable, Sendable {\n"
    swift += "    case " + ", ".join(roles) + "\n\n    public var points: Double {\n        switch self {\n"
    swift += "".join(f"        case .{k}: return {v * spec['mobile_body']:.3f}\n" for k, v in roles.items())
    swift += "        }\n    }\n}\n\npublic enum AppTextSize: String, CaseIterable, Sendable {\n"
    swift += "    case system, standard, large, extraLarge\n    public func scale(systemScale: Double = 1) -> Double {\n        switch self {\n"
    swift += "        case .system: return systemScale.isFinite && systemScale > 0 ? systemScale : 1\n"
    swift += "".join(f"        case .{k}: return {v}\n" for k, v in spec["presets"].items())
    swift += "        }\n    }\n}\n\npublic enum AppTypographyTokens {\n"
    swift += f"    public static let styleId = {json.dumps(style['id'])}\n"
    swift += f"    public static let styleTitle = {json.dumps(style['title'], ensure_ascii=False)}\n"
    swift += f"    public static let popupBorderWidth: Double = {style['popup_border_width']}\n"
    swift += f"    public static let popupRadius: Double = {style['popup_radius']}\n"
    swift += f"    public static let defaultPreset = AppTextSize.{spec['default_preset']}\n"
    swift += '    public static let preferenceKey = "maichat.preferences.text-size"\n'
    swift += "    public static func heading(_ level: Int) -> AppTextRole {\n        switch level {\n        case 1: return .heading1\n        case 2: return .heading2\n        case 3: return .heading3\n        default: return .body\n        }\n    }\n"
    swift += "".join(f'    public static let {k}Color: UInt32 = 0x{v[1:]}\n' for k, v in colors.items())
    swift += "".join(f'    public static let {k}DarkColor: UInt32 = 0x{v[1:]}\n' for k, v in dark_colors.items())
    swift += "".join(f"    public static let {k}Ratio: Double = {v}\n" for k, v in spacing.items()) + "}\n"

    java = banner + "package com.kongshang.maichat;\n\npublic final class MaiChatTypographyTokens {\n    private MaiChatTypographyTokens() {}\n"
    java += f'    public static final String STYLE_ID = {json.dumps(style["id"])};\n'
    java += f'    public static final String STYLE_TITLE = {json.dumps(style["title"], ensure_ascii=False)};\n'
    java += f'    public static final float POPUP_BORDER_WIDTH = {style["popup_border_width"]}f;\n'
    java += f'    public static final float POPUP_RADIUS = {style["popup_radius"]}f;\n'
    java += "    public enum Role {\n        " + ", ".join(f"{k.upper()}({v * spec['mobile_body']:.3f}f)" for k, v in roles.items()) + ";\n"
    java += "        public final float points;\n        Role(float points) { this.points = points; }\n    }\n"
    java += '    public static final String DEFAULT_PRESET = "' + spec["default_preset"] + '";\n'
    java += "    public static float scale(String preset, float systemScale) {\n        switch (preset) {\n"
    java += '            case "system": return Float.isFinite(systemScale) && systemScale > 0 ? systemScale : 1;\n'
    java += "".join(f'            case "{k}": return {v}f;\n' for k, v in spec["presets"].items())
    java += "            default: return 1;\n        }\n    }\n"
    java += "    public static float headingRatio(int level) {\n        return level == 1 ? " + str(roles["heading1"]) + "f : level == 2 ? " + str(roles["heading2"]) + "f : level == 3 ? " + str(roles["heading3"]) + "f : 1f;\n    }\n"
    java += "".join(f'    public static final int {k.upper()}_COLOR = 0xff{v[1:]};\n' for k, v in colors.items())
    java += "".join(f'    public static final int {k.upper()}_DARK_COLOR = 0xff{v[1:]};\n' for k, v in dark_colors.items())
    java += "".join(f"    public static final float {k.upper()}_RATIO = {v}f;\n" for k, v in spacing.items()) + "}\n"

    cpp = banner + "#pragma once\n\nnamespace TypographyTokens {\n"
    cpp += f'inline constexpr const char* kStyleId = {json.dumps(style["id"])};\n'
    cpp += f'inline constexpr const char* kStyleTitle = u8{json.dumps(style["title"], ensure_ascii=False)};\n'
    cpp += f'inline constexpr double kPopupBorderWidth = {style["popup_border_width"]};\n'
    cpp += f'inline constexpr double kPopupRadius = {style["popup_radius"]};\n'
    cpp += f"inline constexpr double kBody = {spec['desktop_body']}.0;\n"
    cpp += "".join(f"inline constexpr double k{k[0].upper() + k[1:]}Scale = {v};\n" for k, v in spec["presets"].items())
    cpp += "".join(f"inline constexpr double k{k[0].upper() + k[1:]}Ratio = {v};\n" for k, v in roles.items())
    cpp += "".join(f'inline constexpr const char* k{k[0].upper() + k[1:]}Color = "{v}";\n' for k, v in colors.items())
    cpp += "".join(f'inline constexpr const char* k{k[0].upper() + k[1:]}DarkColor = "{v}";\n' for k, v in dark_colors.items())
    cpp += "".join(f"inline constexpr double k{k[0].upper() + k[1:]}Ratio = {v};\n" for k, v in spacing.items())
    cpp += "}  // namespace TypographyTokens\n"

    # Font names and choices are data shared by native platform adapters.
    fonts = spec["font_families"]
    quote = lambda value: json.dumps(value, ensure_ascii=False)
    swift += "\npublic enum AppFontFamily: String, CaseIterable, Sendable {\n"
    swift += "    case " + ", ".join(f["id"] for f in fonts) + "\n"
    for name, key in [("title", "title"), ("familyName", "family"), ("regularName", "regular"), ("mediumName", "medium"), ("semiboldName", "semibold"), ("boldName", "bold")]:
        swift += "    public var " + name + ": String {\n        switch self {\n"
        swift += "".join("        case ." + f["id"] + ": return " + quote(f[key]) + "\n" for f in fonts)
        swift += "        }\n    }\n"
    swift += "    public var windowsOnly: Bool { self == .microsoftYaHei || self == .simSun }\n}\n"
    swift += "public enum AppFontFamilyTokens {\n    public static let preferenceKey = " + quote(spec["font_family_preference_key"]) + "\n"
    swift += "    public static let defaultFamily = AppFontFamily." + spec["default_font_family"] + "\n}\n"
    java += "\n" + "final class MaiChatFontFamilyTokens {\n    private MaiChatFontFamilyTokens() {}\n"
    java += "    static final String PREFERENCE_KEY = " + quote(spec["font_family_preference_key"]) + ";\n"
    java += "    enum Family {\n        " + ",\n        ".join(f["id"].upper() + "(" + ", ".join(quote(f[k]) for k in ["id", "title", "family", "regular", "medium", "semibold", "bold"]) + ", " + str(f.get("windows_only", False)).lower() + ")" for f in fonts) + ";\n"
    java += "        final String id, title, family, regular, medium, semibold, bold;\n        final boolean windowsOnly;\n"
    java += "        Family(String id, String title, String family, String regular, String medium, String semibold, String bold, boolean windowsOnly) {\n            this.id = id; this.title = title; this.family = family; this.regular = regular; this.medium = medium; this.semibold = semibold; this.bold = bold; this.windowsOnly = windowsOnly;\n        }\n"
    java += "        static Family fromId(String id) { for (Family family : values()) if (family.id.equals(id)) return family; return SYSTEM; }\n    }\n}\n"
    cpp += "\nnamespace TypographyTokens {\nstruct FontFamily {\n    const char* id;\n    const char* title;\n    const char* family;\n    const char* regular;\n    const char* medium;\n    const char* semibold;\n    const char* bold;\n    bool windowsOnly;\n};\n"
    cpp += "inline constexpr const char* kFontFamilyPreferenceKey = " + quote(spec["font_family_preference_key"]) + ";\n"
    cpp += "inline constexpr FontFamily kFontFamilies[] = {\n"
    cpp += "".join("    {" + ", ".join(("u8" if k == "title" else "") + quote(f[k]) for k in ["id", "title", "family", "regular", "medium", "semibold", "bold"]) + ", " + str(f.get("windows_only", False)).lower() + "},\n" for f in fonts)
    cpp += "};\n}  // namespace TypographyTokens\n"


    # Compatibility colors for app-owned legacy QSS. This resolves presentation
    # constants only; media/image pixels and fixed-dark video surfaces bypass it.
    legacy_roles = {
        "#ffffff": "panel", "#fafafa": "page", "#f5f5f5": "groupedPage",
        "#ededed": "accentSoft", "#f0f0f0": "outgoingBubble", "#dedede": "border",
        "#b3b3b3": "controlBorder", "#171717": "text", "#737373": "secondary",
        "#262626": "code", "#111111": "heading", "#525252": "quoteText",
        "#a3a3a3": "disabled", "#404040": "codeNumber", "#c62828": "danger", "#fff1f1": "dangerSoft",
    }
    cpp += "\nnamespace TypographyTokens {\nstruct LegacyUiColor { const char* source; const char* replacement; };\n"
    cpp += "inline constexpr LegacyUiColor kLegacyUiColors[] = {\n"
    cpp += "".join(f'    {{"{source}", "{colors[role]}"}},\n' for source, role in legacy_roles.items())
    cpp += "};\n}  // namespace TypographyTokens\n"

    def android_resources(palette, dark):
        text = '<?xml version="1.0" encoding="utf-8"?>\n<!-- Generated; edit Presentation/appearance.json, not this file. -->\n<resources>\n'
        for name, value in palette.items():
            snake = re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()
            text += f'    <color name="maichat_style_{snake}">{escape(value)}</color>\n'
        # Preserve the existing classic native button fill. Alternate styles use
        # the same neutral action surface as their programmatic controls.
        normal = "#404040" if dark and style["id"] == "classic" else palette["accentSoft"]
        text += f'    <color name="maichat_style_button_normal">{normal}</color>\n'
        # Mobile contours were 1.5dp/pt before presets; desktop's nominal 2px
        # metric is adapted at 0.75 to preserve each host's classic geometry.
        text += f'    <dimen name="maichat_style_popup_border_width">{style["popup_border_width"] * 0.75:g}dp</dimen>\n'
        text += f'    <dimen name="maichat_style_popup_radius">{style["popup_radius"]:g}dp</dimen>\n'
        return text + "</resources>\n"

    return {
        PLATFORM_OUTPUTS["ios"][0]: swift,
        PLATFORM_OUTPUTS["android"][0]: java,
        PLATFORM_OUTPUTS["desktop"][0]: cpp,
        PLATFORM_OUTPUTS["android"][1]: android_resources(colors, False),
        PLATFORM_OUTPUTS["android"][2]: android_resources(dark_colors, True),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--platform", choices=["all", *PLATFORM_OUTPUTS], default="all")
    parser.add_argument("--style", help="Preview override; normal builds use appearance.json selected_style")
    parser.add_argument("--output-root", type=Path, default=ROOT, help="Isolated generated output root")
    args = parser.parse_args()
    try:
        spec = json.loads((ROOT / "MaiChat/Presentation/typography.json").read_text(encoding="utf-8"))
        config = json.loads((ROOT / "MaiChat/Presentation/appearance.json").read_text(encoding="utf-8"))
        selected, style = resolve_style(spec, config, args.style)
        outputs = render(selected, style, spec)
        # Verify every output is encodable before opening even the first file.
        # Invalid Unicode in configuration must never truncate a prior output.
        for text in outputs.values():
            text.encode("utf-8")
    except (ValueError, OSError) as error:
        parser.exit(1, f"Presentation configuration error: {error}\n")
    chosen = set(outputs) if args.platform == "all" else set(PLATFORM_OUTPUTS[args.platform])
    stale = []
    # Validate and render everything before touching any output. Repeated builds
    # preserve identical-file mtimes, so generation does not force recompilation.
    for name in outputs:
        if name not in chosen:
            continue
        text = outputs[name]
        path = args.output_root / name
        old = path.read_text(encoding="utf-8") if path.exists() else None
        if args.check:
            if old != text:
                stale.append(name)
        elif old != text:
            path.parent.mkdir(parents=True, exist_ok=True)
            # Path.write_text(newline=...) needs Python 3.10; use the stream API
            # so the existing macOS Python 3.9 build environment also works.
            with path.open("w", encoding="utf-8", newline="\n") as stream:
                stream.write(text)
    if stale:
        parser.exit(1, "Regenerate presentation constants: " + ", ".join(stale) + "\n")
    print(f"Presentation style: {style['id']} ({args.platform}); " + ("verified" if args.check else "generated"))


if __name__ == "__main__":
    main()
