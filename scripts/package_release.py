#!/usr/bin/env python3
"""Stage and package AOSP-style product outputs into a clean release dist bundle."""

from __future__ import annotations

import argparse
import hashlib
import json
import shlex
import shutil
import subprocess
import sys
import zipfile
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))
import device_config  # noqa: E402
FIXED_ZIP_TIME = (2026, 1, 1, 0, 0, 0)
NP05J_DXE_HANDOFF_MARKER = b"NP05J DXE_TRIAL: loading DXE core"
NP05J_DXE_ENTRY_MARKER = b"NP05J DXE_TRIAL: DXE base="
UNVERIFIED_TRIAL_NOTICE = (
    "DXE_TRIAL (UNVERIFIED_TRIAL)\n"
    "NP05J-only exploratory build. The NP05J DSDT.aml, Linux firmware DTB and RamPartitionDxe FDF members were omitted; "
    "no replacement ACPI table or DTB is supplied.\n"
    "The full strict image verifier was not run. build_ready remains false.\n"
    "This diagnostic proceeds to DXE and targets only the PABL Fastboot menu and read-only USB getvar.\n"
    "DXE patch/hash, Android DTB identity, and ABL memory-map checks remain unverified; no evidence was synthesized.\n"
    "PcdSystemMemorySize candidate: {trial_system_memory_size}; this is not a verified NP05J RAM size.\n"
    "UEFI FD candidate: [0xE4C00000, 0xE5000000); not proven available by the ABL handoff map.\n"
    "Runtime DXE behavior is unverified. Not eligible for release/update.json.\n"
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def git_short_sha(repo_root: Path) -> str:
    try:
        return subprocess.check_output(
            ["git", "-C", str(repo_root), "-c", f"safe.directory={repo_root}", "rev-parse", "--short=7", "HEAD"],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
    except Exception:
        return "unknown"


def write_deterministic_zip(zip_path: Path, entries: list[tuple[str, bytes]]) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for arcname, data in sorted(entries, key=lambda x: x[0]):
            zi = zipfile.ZipInfo(filename=arcname, date_time=FIXED_ZIP_TIME)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = 0o644 << 16
            zf.writestr(zi, data)


def compute_sha256sums(dist_dir: Path, exclude_names: set[str]) -> str:
    lines: list[str] = []
    for p in sorted(dist_dir.iterdir(), key=lambda x: x.name):
        if not p.is_file() or p.name in exclude_names:
            continue
        lines.append(f"{sha256_file(p)}  {p.name}")
    return "\n".join(lines) + ("\n" if lines else "")


def unverified_trial_notice(system_memory_size: int) -> bytes:
    return UNVERIFIED_TRIAL_NOTICE.format(
        trial_system_memory_size=f"0x{system_memory_size:X}"
    ).encode("utf-8")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Package product build outputs or an isolated NP05J trial artifact.")
    parser.add_argument("--device-spec", default="", help="Device profile '<soc>/<device>' (overrides --soc/--device)")
    parser.add_argument("--soc", default="sm8750", help="Target SoC directory under output/target/product/")
    parser.add_argument("--device", default="lenovo-tb522", help="Target device directory")
    parser.add_argument("--variant", help="Target build variant directory")
    parser.add_argument("--product-tag", default="", help="Product tag used in release asset names (default from device profile or TB522)")
    parser.add_argument("--image-name", default="", help="Built image filename under images/ (default from device profile)")
    parser.add_argument(
        "--build-date",
        default=datetime.now(timezone.utc).strftime("%Y%m%d"),
        help="Build date stamp YYYYMMDD (default: UTC today)",
    )
    parser.add_argument("--output-root", default=str(ROOT / "output"), help="Root output directory")
    parser.add_argument("--dist-dir", default="", help="Destination directory (trial uses a dedicated DXE_TRIAL subdirectory)")
    parser.add_argument("--module-zip", default="", help="Optional path to pabl_ota_bridge.zip")
    parser.add_argument("--tag", default="", help="Optional Git release tag for update.json")
    parser.add_argument("--generate-update-json", action="store_true", help="Generate update.json in dist-dir")
    parser.add_argument(
        "--include-gpt-tool",
        action=argparse.BooleanOptionalAction,
        default=None,
        help="Copy scripts/gpt_tool.py into dist-dir (default from device profile)",
    )
    parser.add_argument("--llvm-version", default="", help="LLVM version metadata string")
    parser.add_argument("--gcc-version", default="", help="AArch64 GCC version metadata string")
    parser.add_argument(
        "--build-timestamp",
        default=datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        help="UTC build timestamp",
    )
    parser.add_argument("--short-sha", default="", help="Git short SHA")
    parser.add_argument("--meta-out", default="", help="Optional path to write shell-sourceable BUILD_META.env")
    parser.add_argument(
        "--unverified-trial",
        action="store_true",
        help="Package a strictly isolated NP05J UNVERIFIED_TRIAL artifact (no release/update.json)",
    )
    parser.add_argument(
        "--trial-system-memory-size",
        default="0x300000000",
        help="Trial-only PcdSystemMemorySize candidate in bytes (default: 0x300000000)",
    )
    args = parser.parse_args(argv)
    if args.variant is None:
        args.variant = "nosb_debug_dxe_trial" if args.unverified_trial else "nosb_debug"

    if args.device_spec.strip():
        parts = [p for p in args.device_spec.strip().split("/") if p]
        if len(parts) != 2:
            raise SystemExit(f"ERROR: Invalid --device-spec {args.device_spec!r}; expected <soc>/<device>")
        args.soc, args.device = parts

    cfg = None
    try:
        cfg = device_config.load_device_config(args.soc, args.device)
    except FileNotFoundError:
        cfg = None

    if args.unverified_trial:
        if (args.soc, args.device) != ("sm8750", "nubia-np05j"):
            parser.error("--unverified-trial is restricted to sm8750/nubia-np05j")
        if cfg is None:
            parser.error("--unverified-trial requires the NP05J device profile")
        profile_status = (cfg.get("firmware_extract") or {}).get("status") or {}
        if profile_status.get("build_ready") is not False:
            parser.error("--unverified-trial requires firmware_extract.status.build_ready=false")
        if args.generate_update_json:
            parser.error("--unverified-trial cannot generate update.json")
        try:
            trial_system_memory_size = int(args.trial_system_memory_size, 0)
        except ValueError:
            parser.error("--trial-system-memory-size must be an integer byte count")
        if (
            trial_system_memory_size <= 0
            or trial_system_memory_size > 0xFFFFFFFFFFFFFFFF
            or trial_system_memory_size % 0x1000
        ):
            parser.error("--trial-system-memory-size must be a positive page-aligned UINT64")

    product_tag = args.product_tag.strip() or (cfg["product_tag"] if cfg else "TB522")
    img_filename = args.image_name.strip() or (cfg["bootimg"]["output_image_name"] if cfg else "uefi_tb522_nosb_v4.img")
    if args.unverified_trial:
        img_path = Path(img_filename)
        if args.image_name.strip() and not img_path.stem.endswith("_DXE_TRIAL"):
            parser.error("--image-name for --unverified-trial must end in _DXE_TRIAL before the extension")
        if not args.image_name.strip():
            img_filename = f"{img_path.stem}_DXE_TRIAL{img_path.suffix}"
    include_gpt_tool = (
        args.include_gpt_tool
        if args.include_gpt_tool is not None
        else (bool(cfg["release"].get("include_gpt_tool", True)) if cfg else True)
    )
    if args.unverified_trial:
        include_gpt_tool = False

    out_root = Path(args.output_root)
    product_out = out_root / "target" / "product" / args.soc / args.device / args.variant
    images_dir = product_out / "images"
    interm_dir = product_out / "intermediates"
    default_dist_dir = out_root / "dist" / args.soc / args.device
    if args.unverified_trial:
        default_dist_dir = default_dist_dir / "DXE_TRIAL"
    dist_dir = Path(args.dist_dir) if args.dist_dir else default_dist_dir
    if args.unverified_trial:
        if dist_dir.is_symlink():
            parser.error("--unverified-trial refuses a symlink --dist-dir")
        if (
            dist_dir.name != "DXE_TRIAL"
            or dist_dir.resolve().parent != default_dist_dir.resolve().parent
        ):
            parser.error(
                "--unverified-trial requires its isolated output-root/dist/<soc>/<device>/DXE_TRIAL directory"
            )
        if args.meta_out and Path(args.meta_out).resolve() != (dist_dir / "BUILD_META.env").resolve():
            parser.error("--meta-out for --unverified-trial must be inside the isolated trial dist directory")

    v4_img = images_dir / img_filename
    if not v4_img.is_file():
        raise SystemExit(f"ERROR: Missing built boot image: {v4_img}")

    trial_build_meta = None
    if args.unverified_trial:
        trial_meta_path = product_out / "DXE_TRIAL_BUILD.json"
        if not trial_meta_path.is_file():
            raise SystemExit(
                f"ERROR: Missing NP05J trial build metadata: {trial_meta_path}; "
                "build with scripts/build_np05j_firmware.sh --unverified-trial first"
            )
        try:
            trial_build_meta = json.loads(trial_meta_path.read_text(encoding="utf-8"))
            recorded_size = int(
                trial_build_meta["trial_system_memory_size_candidate"],
                0,
            )
        except (json.JSONDecodeError, KeyError, TypeError, ValueError) as exc:
            raise SystemExit(f"ERROR: Invalid NP05J trial build metadata: {trial_meta_path}: {exc}")
        if trial_build_meta.get("artifact_status") != "UNVERIFIED_TRIAL":
            raise SystemExit(f"ERROR: Trial build metadata has an unexpected status: {trial_meta_path}")
        if trial_build_meta.get("trial_stage") != "DXE_TRIAL":
            raise SystemExit(f"ERROR: Expected DXE_TRIAL build metadata: {trial_meta_path}")
        if trial_build_meta.get("build_ready") is not False:
            raise SystemExit(f"ERROR: Trial build metadata must preserve build_ready=false: {trial_meta_path}")
        if trial_build_meta.get("strict_image_verification") != "SKIPPED":
            raise SystemExit(f"ERROR: Trial metadata does not record skipped strict verification: {trial_meta_path}")
        fd_candidate = trial_build_meta.get("trial_uefi_fd_candidate") or {}
        if (
            fd_candidate.get("base") != "0xE4C00000"
            or fd_candidate.get("size") != "0x00400000"
            or fd_candidate.get("end_exclusive") != "0xE5000000"
            or fd_candidate.get("status") != "UNVERIFIED_TRIAL"
        ):
            raise SystemExit(f"ERROR: Trial metadata has an unexpected UEFI FD candidate: {trial_meta_path}")
        if trial_build_meta.get("omitted_fdf_members") != [
            "NP05J DSDT.aml",
            "NP05J Linux firmware DTB",
            "RamPartitionDxe",
        ]:
            raise SystemExit(f"ERROR: Trial metadata has an unexpected FDF omission list: {trial_meta_path}")
        if recorded_size != trial_system_memory_size:
            raise SystemExit(
                "ERROR: --trial-system-memory-size does not match the candidate used by the build "
                f"(metadata=0x{recorded_size:X}, argument=0x{trial_system_memory_size:X})"
            )

        # Reject artifacts built without the checked DXE handoff.
        from verify_rebuilt_images import check_bootshim, check_dxe_core_entry, extract_inner_fv, parse_bootimg

        fd_name = Path(cfg["bootimg"]["intermediate_fd_name"])
        fd_path = interm_dir / f"{fd_name.stem}_DXE_TRIAL{fd_name.suffix}"
        if not fd_path.is_file():
            raise SystemExit(f"ERROR: Missing NP05J trial FD: {fd_path}")
        fd_bytes = fd_path.read_bytes()
        if len(fd_bytes) != 0x00400000 or any(
            marker not in fd_bytes for marker in (NP05J_DXE_HANDOFF_MARKER, NP05J_DXE_ENTRY_MARKER)
        ):
            raise SystemExit("ERROR: NP05J trial FD has the wrong size or lacks checked DXE handoff markers; rebuild it")
        boot = parse_bootimg(v4_img)
        if boot["header_version"] != 4 or boot["payload"][0x70:] != fd_bytes:
            raise SystemExit("ERROR: Expected a v4 image containing the matching DXE_TRIAL FD")
        check_bootshim(boot["payload"][:0x70], 0xE4C00000, 0x00400000)
        _, inner, _ = extract_inner_fv(fd_bytes)
        modules = {entry["ui"]: entry for entry in inner["files"]}
        required = {
            "DxeCore", "LinuxLoader", "SimpleFbDxe", "DisplayDxe", "ButtonsDxe",
            "NubiaBoardDxe", "UsbPwrCtrlDxe", "UsbfnDwc3Dxe", "UsbConfigDxe", "AcpiTables",
        }
        if missing := required - modules.keys():
            raise SystemExit(f"ERROR: DXE_TRIAL FD is missing: {', '.join(sorted(missing))}")
        entry_rva = check_dxe_core_entry(modules["DxeCore"])
        print(f"DXE_TRIAL: AArch64 DXE Core entry RVA = 0x{entry_rva:X} (executable section)")
        if {"RamPartitionDxe", "FirmwareDeviceTree"} & modules.keys() or any(
            section["type"] == 0x19 and section["data"].startswith(b"DSDT")
            for section in modules["AcpiTables"]["sections"]
        ):
            raise SystemExit("ERROR: DXE_TRIAL FD contains a member that should have been omitted")
        if not any(
            section["type"] in (0x10, 0x12) and b"DXE_TRIAL: getvar only" in section["data"]
            for section in modules["LinuxLoader"]["sections"]
        ):
            raise SystemExit("ERROR: DXE_TRIAL LinuxLoader lacks the USB diagnostic restriction")

    if dist_dir.exists():
        shutil.rmtree(dist_dir)
    dist_dir.mkdir(parents=True, exist_ok=True)

    trial_suffix = "_DXE_TRIAL" if args.unverified_trial else ""
    img_name = f"PABL-FB_{product_tag}_{args.build_date}{trial_suffix}.img"
    interm_zip_name = f"PABL-FB_{product_tag}_{args.build_date}{trial_suffix}_intermediates.zip"
    short_sha = args.short_sha.strip() or git_short_sha(ROOT)

    shutil.copy2(v4_img, dist_dir / img_name)
    if args.unverified_trial:
        (dist_dir / "DXE_TRIAL.txt").write_bytes(
            unverified_trial_notice(trial_system_memory_size)
        )

    # Collect intermediates + build metadata into a single deterministic archive
    meta_obj = {
        "soc": args.soc,
        "device": args.device,
        "variant": args.variant,
        "product_tag": product_tag,
        "build_date": args.build_date,
        "build_timestamp_utc": args.build_timestamp,
        "short_sha": short_sha,
        "img_name": img_name,
        "img_sha256": sha256_file(dist_dir / img_name),
        "llvm_version": args.llvm_version,
        "gcc_version": args.gcc_version,
    }
    if args.unverified_trial:
        meta_obj.update(
            {
                "artifact_status": "UNVERIFIED_TRIAL",
                "trial_stage": "DXE_TRIAL",
                "build_ready": False,
                "strict_image_verification": "SKIPPED",
                "release_eligible": False,
                "trial_system_memory_size_candidate": f"0x{trial_system_memory_size:X}",
                "omitted_fdf_members": trial_build_meta.get("omitted_fdf_members", []),
                "trial_uefi_fd_candidate": {
                    "base": "0xE4C00000",
                    "size": "0x00400000",
                    "end_exclusive": "0xE5000000",
                    "status": "UNVERIFIED_TRIAL",
                },
            }
        )
    raw_interm_files: list[tuple[str, bytes]] = []
    if interm_dir.is_dir():
        for p in sorted(interm_dir.iterdir(), key=lambda x: x.name):
            if p.is_file() and not (
                args.unverified_trial
                and p.name in {
                    "verification_report.json",
                    "build_meta.json",
                    "DXE_TRIAL.txt",
                    "INTERMEDIATES_SHA256SUMS.txt",
                }
            ):
                raw_interm_files.append((p.name, p.read_bytes()))
    raw_interm_files.append(
        ("build_meta.json", (json.dumps(meta_obj, indent=2) + "\n").encode("utf-8"))
    )
    if args.unverified_trial:
        raw_interm_files.append(
            (
                "DXE_TRIAL_BUILD.json",
                (json.dumps(trial_build_meta, indent=2) + "\n").encode("utf-8"),
            )
        )
        raw_interm_files.append(
            ("DXE_TRIAL.txt", unverified_trial_notice(trial_system_memory_size))
        )

    interm_sums = [
        f"{hashlib.sha256(data).hexdigest()}  {name}"
        for name, data in sorted(raw_interm_files, key=lambda x: x[0])
    ]
    raw_interm_files.append(
        ("INTERMEDIATES_SHA256SUMS.txt", ("\n".join(interm_sums) + "\n").encode("utf-8"))
    )
    write_deterministic_zip(dist_dir / interm_zip_name, raw_interm_files)

    # Optional Android OTA module ZIP
    mod_zip = Path(args.module_zip) if args.module_zip else (out_root / "target" / "common" / "pabl_ota_bridge.zip")
    if mod_zip.is_file() and not args.unverified_trial:
        shutil.copy2(mod_zip, dist_dir / "pabl_ota_bridge.zip")

    # Optional GPT4 helper script
    if include_gpt_tool:
        gpt_tool_src = SCRIPTS_DIR / "gpt_tool.py"
        if not gpt_tool_src.is_file():
            raise SystemExit(f"ERROR: Missing {gpt_tool_src}")
        shutil.copy2(gpt_tool_src, dist_dir / "gpt_tool.py")

    # Bundle LICENSE and THIRD_PARTY_NOTICES.md alongside release artifacts
    for legal_name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        legal_src = ROOT / legal_name
        if legal_src.is_file():
            shutil.copy2(legal_src, dist_dir / legal_name)

    # Optional update.json
    if args.generate_update_json:
        cmd = [
            sys.executable,
            str(SCRIPTS_DIR / "generate_update_json.py"),
            "--pabl-img",
            str(dist_dir / img_name),
            "--pabl-img-name",
            img_name,
            "--module-zip-name",
            "pabl_ota_bridge.zip",
            "--out",
            str(dist_dir / "update.json"),
        ]
        if cfg is not None:
            cmd.extend(["--device-spec", f"{args.soc}/{args.device}"])
        if args.tag.strip():
            cmd.extend(["--tag", args.tag.strip()])
        subprocess.run(cmd, check=True)

    sums_text = compute_sha256sums(dist_dir, exclude_names={"SHA256SUMS.txt", "BUILD_META.env"})
    (dist_dir / "SHA256SUMS.txt").write_bytes(sums_text.encode("utf-8"))

    if args.meta_out or args.unverified_trial:
        meta_path = Path(args.meta_out) if args.meta_out else dist_dir / "BUILD_META.env"
        meta_path.parent.mkdir(parents=True, exist_ok=True)
        gen_update = "1" if (cfg and cfg["release"].get("generate_update_json", False)) else "0"
        env_items = [
            ("DEVICE_SPEC", f"{args.soc}/{args.device}"),
            ("SOC", args.soc),
            ("DEVICE", args.device),
            ("VARIANT", args.variant),
            ("PRODUCT_TAG", product_tag),
            ("GENERATE_UPDATE_JSON", gen_update),
            ("IMG_NAME", img_name),
            ("INTERMEDIATES_ZIP", interm_zip_name),
            ("LLVM_VERSION", args.llvm_version),
            ("GCC_VERSION", args.gcc_version),
            ("BUILD_DATE_UTC", args.build_timestamp),
            ("SHORT_SHA", short_sha),
        ]
        if args.unverified_trial:
            env_items.extend(
                [
                    ("BUILD_STATUS", "UNVERIFIED_TRIAL"),
                    ("TRIAL_STAGE", "DXE_TRIAL"),
                    ("BUILD_READY", "0"),
                    ("STRICT_IMAGE_VERIFICATION", "SKIPPED"),
                    ("RELEASE_ELIGIBLE", "0"),
                    ("TRIAL_PCD_SYSTEM_MEMORY_SIZE", f"0x{trial_system_memory_size:X}"),
                    ("TRIAL_UEFI_FD_BASE", "0xE4C00000"),
                    ("TRIAL_UEFI_FD_SIZE", "0x00400000"),
                    ("TRIAL_UEFI_FD_END_EXCLUSIVE", "0xE5000000"),
                ]
            )
        env_lines = [f"{k}={shlex.quote(v)}" for k, v in env_items]
        meta_path.write_bytes(("\n".join(env_lines) + "\n").encode("utf-8"))

    if args.unverified_trial:
        print(f"Staged DXE_TRIAL artifacts in {dist_dir} (runtime unverified; no release/update.json).")
    else:
        print(f"Staged release artifacts in {dist_dir}:")
    for p in sorted(dist_dir.iterdir(), key=lambda x: x.name):
        if p.is_file():
            print(f"  - {p.name} ({p.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
