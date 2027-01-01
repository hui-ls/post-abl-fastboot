#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
DEVICE_SPEC="sm8750/nubia-np05j"
DEVICE="nubia-np05j"
WORK_DIR="${WORK_DIR:-$HOME/edkii_tb522_work}"
PYTHON="${WORK_DIR}/venv/bin/python3"

if [ "${1:-}" = "--help" ] || [ "${1:-}" = "-h" ]; then
    cat <<EOF
Usage: bash scripts/build_np05j_firmware.sh [--unverified-trial] [--system-memory-size <bytes>] [--preflight-only]

Runs only the NP05J firmware target (clean nosb_debug build). Strict mode
still requires every NP05J evidence gate and runs the full image verifier.
The explicit --unverified-trial mode builds the NP05J-only DXE_TRIAL:
it omits the NP05J DSDT, Linux firmware DTB and RamPartitionDxe FDF members, uses a
trial-only PcdSystemMemorySize candidate, and skips strict image verification.
It never builds ota_module, creates a Draft Release, or syncs update.json.

The default trial PcdSystemMemorySize candidate is 0x300000000 (12 GiB); it is
not a verified NP05J RAM size. --system-memory-size changes that local trial
value and is accepted only with --unverified-trial.
Use --preflight-only to exit after preflight without dispatching the build.
EOF
    exit 0
fi

UNVERIFIED_TRIAL=0
PREFLIGHT_ONLY=0
SYSTEM_MEMORY_SIZE="0x300000000"
SYSTEM_MEMORY_SIZE_SET=0
unset PABL_NP05J_UNVERIFIED_TRIAL
unset PABL_NP05J_TRIAL_SYSTEM_MEMORY_SIZE
while [ "$#" -gt 0 ]; do
    case "$1" in
        --unverified-trial)
            UNVERIFIED_TRIAL=1
            ;;
        --system-memory-size)
            if [ "$#" -lt 2 ]; then
                echo "ERROR: --system-memory-size requires a byte count (for example 0x300000000)." >&2
                exit 2
            fi
            SYSTEM_MEMORY_SIZE="$2"
            SYSTEM_MEMORY_SIZE_SET=1
            shift
            ;;
        --preflight-only)
            PREFLIGHT_ONLY=1
            ;;
        *)
            echo "ERROR: Expected --unverified-trial, --system-memory-size <bytes>, and/or --preflight-only." >&2
            exit 2
            ;;
    esac
    shift
done

if [ "${SYSTEM_MEMORY_SIZE_SET}" -eq 1 ] && [ "${UNVERIFIED_TRIAL}" -ne 1 ]; then
    echo "ERROR: --system-memory-size is a trial-only override; add --unverified-trial." >&2
    exit 2
fi

if [ "${UNVERIFIED_TRIAL}" -eq 1 ]; then
    export PABL_NP05J_UNVERIFIED_TRIAL=1
    export PABL_NP05J_TRIAL_SYSTEM_MEMORY_SIZE="${SYSTEM_MEMORY_SIZE}"
    echo "DXE_TRIAL: NP05J DSDT.aml, Linux firmware DTB and RamPartitionDxe FDF members will be omitted."
    echo "UNVERIFIED_TRIAL: PcdSystemMemorySize candidate=${SYSTEM_MEMORY_SIZE} (not validated for NP05J)."
fi

if [ ! -x "${PYTHON}" ]; then
    echo "ERROR: Missing isolated EDK2 Python venv at ${PYTHON}." >&2
    exit 1
fi

"${PYTHON}" - "${REPO_ROOT}" "${DEVICE_SPEC}" "${UNVERIFIED_TRIAL}" "${SYSTEM_MEMORY_SIZE}" <<'PY'
import json
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
device_spec = sys.argv[2]
unverified_trial = sys.argv[3] == "1"
trial_system_memory_size_raw = sys.argv[4]
soc, device = device_spec.split("/", 1)
config_path = root / "config" / "devices" / soc / f"{device}.json"
overlay = root / "src_overlay" / "Platforms" / "PakalaPkg" / "Device" / device
cache = root / "extracted" / soc / device
fdf_path = root / "src_overlay" / "Platforms" / "PakalaPkg" / "Pakala.fdf"

errors = []
if unverified_trial:
    print(
        "UNVERIFIED_TRIAL mode: strict evidence approval is not implied; "
        "build_ready remains false."
    )
    print(
        "UNVERIFIED_TRIAL: ACPI/DSDT.aml is not validated and its NP05J FDF "
        "member will be omitted; no replacement table is created."
    )
    print(
        "UNVERIFIED_TRIAL: DeviceTreeBlob/Linux/linux-np05j.dtb will be "
        "omitted from its NP05J FDF freeform; no replacement DTB is created."
    )
    try:
        trial_system_memory_size = int(trial_system_memory_size_raw, 0)
        if not (0 < trial_system_memory_size <= 0xFFFFFFFFFFFFFFFF):
            raise ValueError("outside UINT64 range")
        if trial_system_memory_size % 0x1000:
            raise ValueError("not page-aligned")
    except ValueError as exc:
        errors.append(f"invalid trial PcdSystemMemorySize {trial_system_memory_size_raw!r}: {exc}")
    else:
        print(
            "UNVERIFIED_TRIAL: PcdSystemMemorySize candidate="
            f"0x{trial_system_memory_size:X}; this is a local trial value, not a verified RAM size."
        )
if not config_path.is_file():
    errors.append(f"missing device profile: {config_path}")
    cfg = {}
else:
    cfg = json.loads(config_path.read_text(encoding="utf-8"))

def parse_int(value):
    return int(value, 0) if isinstance(value, str) else int(value)

bootshim = cfg.get("bootshim") or {}
if parse_int(bootshim.get("uefi_base", "0")) != 0xE4C00000:
    errors.append("bootshim.uefi_base must be the isolated NP05J candidate 0xE4C00000")
if parse_int(bootshim.get("uefi_size", "0")) != 0x00400000:
    errors.append("bootshim.uefi_size must be 0x00400000")
release = cfg.get("release") or {}
if release.get("generate_update_json") is not False:
    errors.append("release.generate_update_json must be explicitly false")

bootimg = cfg.get("bootimg") or {}
if bootimg.get("header_version") != 4:
    errors.append("bootimg.header_version must be 4")
if bootimg.get("output_image_name") != "uefi_np05j_nosb_v4.img":
    errors.append("bootimg.output_image_name must be uefi_np05j_nosb_v4.img")
if bootimg.get("intermediate_fd_name") != "SM8750_EFI_NP05J_NOSB.fd":
    errors.append("bootimg.intermediate_fd_name must be SM8750_EFI_NP05J_NOSB.fd")

ext = cfg.get("firmware_extract") or {}
if unverified_trial and (ext.get("status") or {}).get("build_ready") is not False:
    errors.append("UNVERIFIED_TRIAL requires firmware_extract.status.build_ready to remain false")
for key in (
    "baseline_version",
    "uefi_elf_sha256",
    "expected_raw_files_count",
):
    if key not in ext or ext[key] in ("", None, {}):
        errors.append(f"missing firmware_extract.{key}")

for key in ("android_dtb_sha256", "patched_dxe_sha256"):
    value = ext.get(key)
    missing = key not in ext or value in ("", None, {})
    if unverified_trial:
        print(
            f"UNVERIFIED_TRIAL: firmware_extract.{key} is not established by "
            "this preflight; its configured value is left unchanged."
        )
    if missing:
        if unverified_trial:
            print(
                f"UNVERIFIED_TRIAL: firmware_extract.{key} is unset/empty; "
                "no value was synthesized."
            )
        else:
            errors.append(f"missing firmware_extract.{key}")

for key in ("uefi_elf_sha256", "android_dtb_sha256"):
    value = str(ext.get(key) or "")
    if value and not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        errors.append(f"firmware_extract.{key} must be a 64-hex SHA-256")
raw_count = ext.get("expected_raw_files_count")
if isinstance(raw_count, bool) or not isinstance(raw_count, int) or raw_count <= 0:
    errors.append("firmware_extract.expected_raw_files_count must be a positive integer")

verify = cfg.get("verify") or {}
for key in ("expected_resolution", "apriori_order", "dxe_binary_patches", "memory_map_checks"):
    missing = key not in verify or verify[key] in ("", None, {}, [])
    if missing:
        if unverified_trial and key in ("dxe_binary_patches", "memory_map_checks"):
            if key == "dxe_binary_patches":
                print(
                    "UNVERIFIED_TRIAL: verify.dxe_binary_patches is empty/unset; "
                    "no patch offsets or expected bytes are synthesized."
                )
            elif key == "memory_map_checks":
                print(
                    "UNVERIFIED_TRIAL: verify.memory_map_checks is empty/unset; "
                    "no ABL handoff-safe ranges are asserted."
                )
        else:
            errors.append(f"missing verify.{key}")

patches = verify.get("dxe_binary_patches")
if patches is None:
    patches = {}
patch_hashes = ext.get("patched_dxe_sha256")
if patch_hashes is None:
    patch_hashes = {}
if not isinstance(patches, dict):
    errors.append("verify.dxe_binary_patches must be an object")
    patches = {}
if not isinstance(patch_hashes, dict):
    errors.append("firmware_extract.patched_dxe_sha256 must be an object")
    patch_hashes = {}
if set(patches) != set(patch_hashes):
    errors.append("verify.dxe_binary_patches keys must match firmware_extract.patched_dxe_sha256")
for name, value in patch_hashes.items():
    if not re.fullmatch(r"[0-9a-fA-F]{64}", str(value)):
        errors.append(f"firmware_extract.patched_dxe_sha256[{name!r}] must be a 64-hex SHA-256")

raw_memory_checks = verify.get("memory_map_checks")
memory_checks_unset = "memory_map_checks" not in verify or raw_memory_checks is None
memory_checks_empty = isinstance(raw_memory_checks, list) and not raw_memory_checks
if unverified_trial and (memory_checks_unset or memory_checks_empty):
    print(
        "UNVERIFIED_TRIAL: verify.memory_map_checks is empty/unset; "
        "the E4C candidate is not asserted to be available or handoff-safe."
    )
    memory_checks = []
elif memory_checks_unset:
    memory_checks = []
else:
    if not isinstance(raw_memory_checks, list):
        errors.append("verify.memory_map_checks must be an array")
        memory_checks = []
    else:
        memory_checks = raw_memory_checks
    uefi_regions = []
    for region in memory_checks:
        if not isinstance(region, dict):
            errors.append(f"invalid memory_map_checks entry: {region!r}")
            continue
        if region.get("name") == "UEFI FD":
            try:
                uefi_regions.append((parse_int(region["addr"]), parse_int(region["length"])))
            except (KeyError, TypeError, ValueError):
                errors.append("verify.memory_map_checks has an invalid UEFI FD entry")
    if uefi_regions != [(0xE4C00000, 0x00400000)]:
        errors.append("verify.memory_map_checks must map UEFI FD to [0xE4C00000, 0xE5000000)")
    for region in memory_checks:
        if not isinstance(region, dict) or region.get("name") == "UEFI FD":
            continue
        try:
            start = parse_int(region["addr"])
            end = start + parse_int(region["length"])
        except (KeyError, TypeError, ValueError):
            errors.append(f"invalid memory_map_checks entry: {region!r}")
            continue
        if start < 0xE5000000 and 0xE4C00000 < end:
            errors.append(f"memory region {region.get('name')!r} overlaps the NP05J FD window")

required_overlay = (
    "APRIORI.inc",
    "Defines.dsc.inc",
    "DXE.dsc.inc",
    "DXE.inc",
    "PcdsFixedAtBuild.dsc.inc",
    "Library/PlatformConfigurationMapLib/PlatformConfigurationMapLib.c",
    "Library/PlatformConfigurationMapLib/PlatformConfigurationMapLib.inf",
    "Library/PlatformMemoryMapLib/PlatformMemoryMapLib.c",
    "Library/PlatformMemoryMapLib/PlatformMemoryMapLib.inf",
)
if unverified_trial:
    for rel in ("ACPI/DSDT.aml", "DeviceTreeBlob/Linux/linux-np05j.dtb"):
        state = "present but omitted" if (overlay / rel).is_file() else "missing and omitted"
        print(f"UNVERIFIED_TRIAL: {rel}: {state} by the explicit NP05J trial path.")
else:
    required_overlay += (
        "ACPI/DSDT.aml",
        "DeviceTreeBlob/Linux/linux-np05j.dtb",
    )

missing_overlay = [rel for rel in required_overlay if not (overlay / rel).is_file()]
if missing_overlay:
    errors.append("missing NP05J overlay files: " + ", ".join(missing_overlay))
if unverified_trial:
    for rel in ("APRIORI.inc", "DXE.dsc.inc", "DXE.inc"):
        manifest_path = overlay / rel
        if not manifest_path.is_file():
            continue
        entries = {
            line.strip().split("/")[-1]
            for line in manifest_path.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.lstrip().startswith("#")
        }
        required_dx = {
            "DisplayDxe.inf", "ButtonsDxe.inf", "UsbPwrCtrlDxe.inf",
            "UsbfnDwc3Dxe.inf", "UsbConfigDxe.inf", "NubiaBoardDxe.inf",
        }
        if missing := required_dx - entries:
            errors.append(f"DXE_TRIAL: missing drivers in {rel}: {', '.join(sorted(missing))}")
    pcd_path = overlay / "PcdsFixedAtBuild.dsc.inc"
    pcd_text = pcd_path.read_text(encoding="utf-8") if pcd_path.is_file() else ""
    if not re.search(
        r"(?mi)^\s*gArmTokenSpaceGuid\.PcdSystemMemorySize\s*\|"
        r"\$\(PABL_NP05J_TRIAL_SYSTEM_MEMORY_SIZE\)\s*$",
        pcd_text,
    ):
        errors.append(
            "NP05J PcdsFixedAtBuild.dsc.inc must use the trial-only "
            "PABL_NP05J_TRIAL_SYSTEM_MEMORY_SIZE override"
        )
if (overlay / "Binaries").exists():
    errors.append("proprietary Binaries/ must be extracted locally, not stored under src_overlay")
if not (cache / ".extract_stamp.json").is_file() or not (cache / "Binaries").is_dir():
    errors.append(f"missing verified local DXE extraction cache: {cache}")

fdf = fdf_path.read_text(encoding="utf-8") if fdf_path.is_file() else ""
if not re.search(
    r"(?m)^\s*BaseAddress\s*=\s*\$\(FD_BASE_ADDRESS\)\s*\|\s*"
    r"gArmTokenSpaceGuid\.PcdFdBaseAddress\b",
    fdf,
):
    errors.append("Pakala.fdf must source PcdFdBaseAddress from the FD_BASE_ADDRESS macro")
if "nubia-np05j" in fdf or "0xE4C00000" in fdf:
    errors.append("the NP05J FD candidate must live in its device-side Defines.dsc.inc, not Pakala.fdf")

for platform_dsc in ("Pakala.dsc", "PakalaNoSb.dsc"):
    platform_dsc_path = root / "src_overlay" / "Platforms" / "PakalaPkg" / platform_dsc
    platform_dsc_text = platform_dsc_path.read_text(encoding="utf-8") if platform_dsc_path.is_file() else ""
    if not re.search(
        r"(?mi)^\s*DEFINE\s+FD_BASE_ADDRESS\s*=\s*0xFF300000(?:\s*(?:#.*)?)$",
        platform_dsc_text,
    ):
        errors.append(f"{platform_dsc} must retain the shared 0xFF300000 FD base default")

device_defines_path = overlay / "Defines.dsc.inc"
device_defines_text = device_defines_path.read_text(encoding="utf-8") if device_defines_path.is_file() else ""
if not re.search(
    r"(?mi)^\s*DEFINE\s+FD_BASE_ADDRESS\s*=\s*0xE4C00000(?:\s*(?:#.*)?)$",
    device_defines_text,
):
    errors.append("NP05J Defines.dsc.inc must set FD_BASE_ADDRESS to the 0xE4C00000 candidate")

if errors:
    message = (
        "NP05J UNVERIFIED_TRIAL preflight failed:"
        if unverified_trial
        else "NP05J strict preflight failed:"
    )
    print(f"ERROR: {message}", file=sys.stderr)
    for error in errors:
        print(f"  - {error}", file=sys.stderr)
    raise SystemExit(1)
PY

if [ "${PREFLIGHT_ONLY}" -eq 1 ]; then
    if [ "${UNVERIFIED_TRIAL}" -eq 1 ]; then
        echo "NP05J UNVERIFIED_TRIAL preflight completed; strict image verification remains skipped. Build dispatch skipped."
    else
        echo "NP05J strict preflight passed; build dispatch skipped (--preflight-only)."
    fi
    exit 0
fi

export BUILD_TARGET=DEBUG
export BUILD_FLAVOR=nosb
export BUILD_VARIANT=nosb_debug
if [ "${UNVERIFIED_TRIAL}" -eq 1 ]; then
    export BUILD_VARIANT=nosb_debug_dxe_trial
fi
export GENERATE_UPDATE_JSON=0
export EXPORT_PATCH=0
bash "${SCRIPT_DIR}/build.sh" \
    --target "${DEVICE_SPEC}" \
    --clean \
    --fail-fast

PRODUCT_OUT="${REPO_ROOT}/output/target/product/sm8750/${DEVICE}/${BUILD_VARIANT}"
IMAGE="${PRODUCT_OUT}/images/uefi_np05j_nosb_v4.img"
FD="${PRODUCT_OUT}/intermediates/SM8750_EFI_NP05J_NOSB.fd"
if [ ! -s "${IMAGE}" ] || [ ! -s "${FD}" ]; then
    echo "ERROR: NP05J firmware image or intermediate FD is missing." >&2
    exit 1
fi

FD_SIZE="$(wc -c < "${FD}" | tr -d '[:space:]')"
if [ "${FD_SIZE}" -ne 4194304 ]; then
    echo "ERROR: NP05J FD size is ${FD_SIZE} bytes; expected 4194304." >&2
    exit 1
fi

if [ "${UNVERIFIED_TRIAL}" -eq 1 ]; then
    TRIAL_IMAGE="${PRODUCT_OUT}/images/uefi_np05j_nosb_v4_DXE_TRIAL.img"
    TRIAL_FD="${PRODUCT_OUT}/intermediates/SM8750_EFI_NP05J_NOSB_DXE_TRIAL.fd"
    mv -f "${IMAGE}" "${TRIAL_IMAGE}"
    mv -f "${FD}" "${TRIAL_FD}"
    IMAGE="${TRIAL_IMAGE}"
    FD="${TRIAL_FD}"
    "${PYTHON}" - "${PRODUCT_OUT}/DXE_TRIAL_BUILD.json" "${SYSTEM_MEMORY_SIZE}" <<'PY'
import json
import sys
from pathlib import Path

meta_path = Path(sys.argv[1])
memory_size = int(sys.argv[2], 0)
meta = {
    "artifact_status": "UNVERIFIED_TRIAL",
    "trial_stage": "DXE_TRIAL",
    "build_ready": False,
    "strict_image_verification": "SKIPPED",
    "trial_system_memory_size_candidate": f"0x{memory_size:X}",
    "trial_uefi_fd_candidate": {
        "base": "0xE4C00000",
        "size": "0x00400000",
        "end_exclusive": "0xE5000000",
        "status": "UNVERIFIED_TRIAL",
    },
    "omitted_fdf_members": [
        "NP05J DSDT.aml",
        "NP05J Linux firmware DTB",
        "RamPartitionDxe",
    ],
}
meta_path.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
PY
    echo "UNVERIFIED_TRIAL: full verify_rebuilt_images.py checks were intentionally not run."
    echo "UNVERIFIED_TRIAL: PcdSystemMemorySize=${SYSTEM_MEMORY_SIZE}; FD candidate=[0xE4C00000, 0xE5000000)."
    echo "=== NP05J UNVERIFIED_TRIAL artifacts (not verified for boot or flash) ==="
else
    "${PYTHON}" "${REPO_ROOT}/scripts/verify_rebuilt_images.py" \
        --device-spec "${DEVICE_SPEC}" \
        --variant nosb_debug \
        --output-root "${REPO_ROOT}/output"
    echo "=== NP05J firmware artifacts (verified) ==="
fi
wc -c "${IMAGE}" "${FD}"
sha256sum "${IMAGE}" "${FD}"
