"""Insert four DXE Core progress messages only for the duration of a trial build."""

from contextlib import ExitStack, contextmanager
from pathlib import Path
import re
import subprocess
import sys
import tempfile


MARKER_MACRO = r"""#ifdef PABL_NP05J_DXE_TRIAL
#include <Uefi.h>
#include <Library/SerialPortLib.h>
#if defined (USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
#include <Library/FrameBufferSerialPortLib.h>
#define NP05J_DXE_TRIAL_WRITE  SerialPortWriteCritical
#else
#define NP05J_DXE_TRIAL_WRITE  SerialPortWrite
#endif
#define NP05J_DXE_TRIAL_MARK(Message) \
  ((VOID)NP05J_DXE_TRIAL_WRITE ( \
    (UINT8 *)("NP05J DXE_TRIAL: " Message "\r\n"), \
    sizeof ("NP05J DXE_TRIAL: " Message "\r\n") - 1))
#else
#define NP05J_DXE_TRIAL_MARK(Message)  ((VOID)0)
#endif

"""


def require_one(text: str, pattern: str, site: str) -> re.Match:
    matches = list(re.finditer(pattern, text, re.MULTILINE))
    if len(matches) != 1:
        raise ValueError(f"{site}: expected one source anchor, found {len(matches)}")
    return matches[0]


def function_body(text: str, name: str) -> re.Match:
    return require_one(text, rf"^{name}\s*\([^;{{}}]*\)\s*\{{\n(?P<body>(?s:.*?))^\}}", name)


def add_markers(text: str, markers: list[tuple[int, str]]) -> str:
    include = re.search(r"^#include[ \t]", text, re.MULTILINE)
    if include is None or "NP05J_DXE_TRIAL_MARK" in text:
        raise ValueError("Expected unmodified DXE Core source with an include")
    for offset, label in reversed(markers):
        text = text[:offset] + f'  NP05J_DXE_TRIAL_MARK ("{label}");\n' + text[offset:]
    return text[:include.start()] + MARKER_MACRO + text[include.start():]


def mark_dxe_main(text: str) -> str:
    function = function_body(text, "DxeMain")
    body = function["body"]
    vectors = require_one(
        body, r"^  (?:Status\s*=\s*)?InitializeCpuExceptionHandlers\s*\([^;{}]*\);[ \t]*\n",
        "DxeMain vector installation",
    )
    memory = require_one(
        body, r"^  Status\s*=\s*CoreInitializeMemoryServices\s*\(", "DxeMain memory services",
    )
    dispatch = require_one(
        body, r"^  (?:Status\s*=\s*)?CoreDispatcher[ \t]*\([ \t]*\);[ \t]*$", "DxeMain dispatcher",
    )
    if not vectors.end() <= memory.start() < dispatch.start():
        raise ValueError("Unexpected order of DXE Core initialization calls")

    start = function.start("body")
    return add_markers(text, [
        (start, "1/4 DxeMain entry"),
        (start + vectors.end(), "2/4 DXE Core vectors installed"),
        (start + dispatch.start(), "4/4 before CoreDispatcher"),
    ])


def mark_memory_ready(text: str) -> str:
    # Mark the existing success path; the caller's ASSERT_EFI_ERROR can return.
    function = function_body(text, "CoreInitializeMemoryServices")
    success = require_one(function["body"], r"^  return[ \t]+EFI_SUCCESS;[ \t]*$", "Memory-service success return")
    return add_markers(text, [
        (function.start("body") + success.start(), "3/4 memory services ready"),
    ])


def declare_dependencies(text: str) -> str:
    for section, entry in (
        ("Packages", "AndromedaPkg/AndromedaPkg.dec"),
        ("LibraryClasses", "SerialPortLib"),
    ):
        header = require_one(text, rf"^\[{section}\][ \t]*\n", f"DxeMain.inf [{section}]")
        rest = text[header.end():]
        entries = rest.split("\n[", 1)[0].splitlines()
        if entry not in (line.partition("#")[0].strip() for line in entries):
            text = text[:header.end()] + f"  {entry}\n" + rest
    return text


@contextmanager
def stage_source(path: Path, original: bytes, patched: bytes):
    with tempfile.TemporaryDirectory(prefix=".np05j-dxe-", dir=path.parent) as temp:
        replacement = Path(temp) / path.name
        mode = path.stat().st_mode
        replacement.write_bytes(patched)
        replacement.chmod(mode)
        if path.read_bytes() != original:
            raise ValueError(f"{path} changed before staging the DXE_TRIAL diagnostics")
        replacement.replace(path)
        try:
            yield
        finally:
            if path.read_bytes() != patched:
                raise ValueError(f"{path} changed during the build; keeping the current contents")
            replacement.write_bytes(original)
            replacement.chmod(mode)
            replacement.replace(path)


def main(command: list[str]) -> int:
    if not command:
        raise ValueError("Expected the platform build command")
    core = Path("MU_BASECORE/MdeModulePkg/Core/Dxe")
    edits = []
    # Validate all anchors before staging any source in the build workspace.
    for name, transform in (
        ("DxeMain/DxeMain.c", mark_dxe_main),
        ("Gcd/Gcd.c", mark_memory_ready),
        ("DxeMain.inf", declare_dependencies),
    ):
        path = core / name
        original = path.read_bytes()
        patched = transform(original.decode("utf-8").replace("\r\n", "\n")).encode("utf-8")
        if patched != original:
            edits.append((path, original, patched))
    with ExitStack() as staged:
        for edit in edits:
            staged.enter_context(stage_source(*edit))
        return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, ValueError) as exc:
        sys.exit(f"ERROR: DXE_TRIAL progress markers: {exc}")
