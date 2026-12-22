#!/usr/bin/env python3
"""Configure an OptiScaler.ini for AMD DLSS 5 (DLSS-NR) routes.

Leaves the repository's NVIDIA OptiScaler.ini and configure_optiscaler_v08.py
untouched. Point this script at a copy of OptiScaler.ini in your game bin/
directory (for example SlopRay v0.7.9-dev STEP 6 / F5 0.1.38 or v0.8.10).

Profiles:
  rdna4         AMD RX 9000 (RDNA4), Linux/Proton & Windows, AnomalyDX12.exe
                (Overclockers/DLSSNR-AMD + OptiScaler-DLSSNR-PreSR-Multipass)
  windows_nh    AMD RDNA4 / RDNA3 / RDNA2, Windows 11, AnomalyDX12.exe
                (danielblnc/DLSS-NR-on-AMD v0.8.0 / NeuralHub)
  dx11_fallback AMD AnomalyDX11AVX.exe (DX11-on-12 bridge + FakeNVAPI)

Section-scoped, idempotent, preserves CRLF/LF line endings, and refuses to
write if any required key is missing. Optional keys (such as WhitePointSource
on older OptiScaler builds) emit a warning instead of aborting.

Usage:
    python3 configure_optiscaler_amd.py --os linux path/to/OptiScaler.ini
    python3 configure_optiscaler_amd.py --os windows path/to/OptiScaler.ini
    python3 configure_optiscaler_amd.py --profile rdna4 path/to/OptiScaler.ini
    python3 configure_optiscaler_amd.py --profile windows_nh --dry-run path/to/OptiScaler.ini
    python3 configure_optiscaler_amd.py --profile dx11_fallback --use-dlss12 path/to/OptiScaler.ini
"""

from __future__ import annotations

import argparse
import io
import sys
from typing import List, Tuple

Setting = Tuple[str, str, str, bool]  # (section, key, value, required)

COMMON_FG_OFF: List[Setting] = [
    # Engine owns frame generation (FSR FG / Streamline); OptiScaler FG crashes GAMMA.
    ("FrameGen", "Enabled", "false", True),
    ("FrameGen", "FGInput", "nofg", True),
    ("FrameGen", "FGOutput", "nofg", True),
]

COMMON_LOG_OFF: List[Setting] = [
    ("Log", "LogToFile", "false", True),
    ("Log", "LogLevel", "2", True),
]

COMMON_DLSSNR_PRESR: List[Setting] = [
    ("DlssNr", "Enabled", "true", True),
    ("DlssNr", "RunBeforeSR", "true", True),
    ("DlssNr", "Passes", "1", True),
    ("DlssNr", "UnlockPasses", "false", True),
    ("DlssNr", "SkinProtection", "false", True),
    # Slop-Ray sets IsHDR | AutoExposure with NO pInExposureTexture.
    # WhitePointSource=3 selects automatic HDR exposure (never 1 = game exposure).
    ("DlssNr", "WhitePointSource", "3", False),
]

COMMON_BARRIERS_AUTO: List[Setting] = [
    # Keep auto by default (Slop-Ray is DX11/D3D11on12, not UE5).
    # Only set ColorResourceBarrier=4 / MotionVectorResourceBarrier=8 if rainbow artifacts appear.
    ("Hotfix", "ColorResourceBarrier", "auto", True),
    ("Hotfix", "MotionVectorResourceBarrier", "auto", True),
]

PROFILES = {
    "rdna4": [
        ("Upscalers", "Dx12Upscaler", "ffx", True),
        ("Upscalers", "Dx11Upscaler", "ffx_12", True),
        *COMMON_FG_OFF,
        ("Spoofing", "StreamlineSpoofing", "false", True),
        ("Spoofing", "Dxgi", "false", True),
        ("FSR", "UpscalerIndex", "0", True),  # 0 = FSR 4
        ("Inputs", "EnableFfxInputs", "true", True),
        ("Inputs", "EnableDlssInputs", "true", True),
        *COMMON_LOG_OFF,
        *COMMON_DLSSNR_PRESR,
        *COMMON_BARRIERS_AUTO,
    ],
    "windows_nh": [
        ("Upscalers", "Dx12Upscaler", "ffx", True),
        *COMMON_FG_OFF,
        ("Spoofing", "StreamlineSpoofing", "false", True),
        ("Spoofing", "Dxgi", "false", True),
        ("Inputs", "EnableFfxInputs", "true", True),
        ("Inputs", "EnableDlssInputs", "true", True),
        *COMMON_LOG_OFF,
        *COMMON_DLSSNR_PRESR,
        *COMMON_BARRIERS_AUTO,
    ],
    "dx11_fallback": [
        ("Upscalers", "Dx11Upscaler", "ffx_12", True),
        *COMMON_FG_OFF,
        ("Spoofing", "StreamlineSpoofing", "false", True),
        ("Spoofing", "Dxgi", "true", True),
        ("Spoofing", "SpoofedVendorId", "0x10de", True),
        ("Inputs", "EnableDlssInputs", "true", True),
        ("fakenvapi", "UseFakenvapi", "true", True),
        ("Dx11withDx12", "DontUseNTShared", "true", True),
        *COMMON_LOG_OFF,
        *COMMON_DLSSNR_PRESR,
        *COMMON_BARRIERS_AUTO,
    ],
}


OS_TO_PROFILE = {
    "linux": "rdna4",
    "windows": "windows_nh",
}


def build_targets(profile: str, spoof_dxgi: bool, use_dlss12: bool) -> List[Setting]:
    targets = list(PROFILES[profile])

    def set_override(section: str, key: str, value: str, required: bool = True) -> None:
        for idx, (sec, k, _val, _req) in enumerate(targets):
            if sec == section and k == key:
                targets[idx] = (section, key, value, required)
                return
        targets.append((section, key, value, required))

    if use_dlss12:
        set_override("Upscalers", "Dx11Upscaler", "dlss_12", True)

    if spoof_dxgi:
        set_override("Spoofing", "Dxgi", "true", True)
        set_override("Spoofing", "SpoofedVendorId", "0x10de", True)

    return targets


def apply_settings(path: str, targets: List[Setting], dry_run: bool) -> int:
    try:
        with io.open(path, encoding="utf-8", errors="surrogateescape", newline="") as fh:
            lines = fh.read().split("\n")
    except OSError as exc:
        print(f"error: cannot read {path}: {exc}", file=sys.stderr)
        return 1

    section = None
    done = set()
    changed = 0

    for i, line in enumerate(lines):
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            section = s[1:-1]
            continue
        if "=" not in s or s.startswith(";"):
            continue
        key = s.split("=", 1)[0].strip()
        for sec, k, val, _req in targets:
            if section != sec or key != k or (sec, k) in done:
                continue
            eol = "\r" if line.endswith("\r") else ""
            cur = s.split("=", 1)[1].strip()
            if cur != val:
                lines[i] = f"{k}={val}{eol}"
                print(f"set      [{sec}] {k}: {cur} -> {val}")
                changed += 1
            else:
                print(f"already  [{sec}] {k}={val}")
            done.add((sec, k))

    missing_required = [(s, k) for s, k, _v, req in targets if req and (s, k) not in done]
    missing_optional = [(s, k) for s, k, _v, req in targets if not req and (s, k) not in done]

    for sec, k in missing_optional:
        print(f"warning  [{sec}] {k} not found (optional; skipped)")

    if missing_required:
        print(f"key(s) not found, nothing written: {missing_required}", file=sys.stderr)
        return 1

    if dry_run:
        print(f"\ndry-run: {changed} change(s) planned for {path} (nothing written)")
        return 0

    with io.open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as fh:
        fh.write("\n".join(lines))
    print(f"\nwrote {path} ({changed} change(s))")
    return 0


def parse_args(argv: List[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Apply AMD DLSS 5 (DLSS-NR) settings to a copy of OptiScaler.ini."
    )
    target_group = parser.add_mutually_exclusive_group()
    target_group.add_argument(
        "--profile",
        choices=sorted(PROFILES.keys()),
        default=None,
        help="Target AMD runtime profile (default: rdna4).",
    )
    target_group.add_argument(
        "--os",
        choices=sorted(OS_TO_PROFILE.keys()),
        default=None,
        help="Convenience OS selector: linux -> rdna4, windows -> windows_nh.",
    )
    parser.add_argument(
        "--spoof-dxgi",
        action="store_true",
        help="Enable [Spoofing] Dxgi=true and SpoofedVendorId=0x10de (e.g. for dlss_12 on AMD).",
    )
    parser.add_argument(
        "--use-dlss12",
        action="store_true",
        help="Set [Upscalers] Dx11Upscaler=dlss_12 instead of ffx_12.",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Show changes without modifying the INI file.",
    )
    parser.add_argument(
        "ini_path",
        nargs="?",
        default="OptiScaler.ini",
        help="Path to the target OptiScaler.ini file.",
    )
    return parser.parse_args(argv)


def main(argv: List[str] | None = None) -> int:
    args = parse_args(argv)
    profile = OS_TO_PROFILE[args.os] if args.os else (args.profile or "rdna4")
    targets = build_targets(
        profile=profile,
        spoof_dxgi=args.spoof_dxgi,
        use_dlss12=args.use_dlss12,
    )
    print(f"profile  {profile}")
    return apply_settings(args.ini_path, targets, dry_run=args.dry_run)


if __name__ == "__main__":
    raise SystemExit(main())
