"""Insert DXE Core diagnostics only for the duration of a trial build."""

from contextlib import ExitStack, contextmanager
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


MEMORY_MARKER_FALLBACK = "PABL_NP05J_TRIAL_ALLOW_MISSING_MEMORY_MARKER"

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


DISPATCH_TRACE = r"""#ifdef PABL_NP05J_DXE_TRIAL
#include <Library/Np05jDxeTrialDiagnostics.h>
#define NP05J_DXE_TRIAL_DISPATCH_IMAGE(Driver) \
  Np05jDxeTrialStartImage ((Driver)->ImageHandle, &(Driver)->FileName)
#else
#define NP05J_DXE_TRIAL_DISPATCH_IMAGE(Driver) \
  CoreStartImage ((Driver)->ImageHandle, NULL, NULL)
#endif

"""

IMAGE_TRACE = """#ifdef PABL_NP05J_DXE_TRIAL
#include <Library/Np05jDxeTrialDiagnostics.h>

EFI_STATUS
EFIAPI
Np05jDxeTrialStartImage (
  IN EFI_HANDLE      ImageHandle,
  IN CONST EFI_GUID  *FileGuid
  )
{
  LOADED_IMAGE_PRIVATE_DATA  *Image;
  EFI_STATUS                 Status;
  UINT64                     Number;
  UINT64                     Sp;

  // Use the loader's relocated addresses, without reading image bytes.
  Image = CoreLoadedImageInfo (ImageHandle);
  __asm__ __volatile__ ("mov %0, sp" : "=r" (Sp) :: "memory");
  Number = Np05jDxeTrialRecordStart (
             FileGuid,
             (Image != NULL) ? (UINTN)Image->Info.ImageBase : 0,
             (Image != NULL) ? (UINTN)Image->EntryPoint : 0,
             Sp
             );
  Status = CoreStartImage (ImageHandle, NULL, NULL);
  __asm__ __volatile__ ("mov %0, sp" : "=r" (Sp) :: "memory");
  Np05jDxeTrialRecordDone (Number, Status, Sp);
  return Status;
}
#endif
"""


class AnchorError(ValueError):
    """A source anchor could not be identified reliably."""


def require_one(text: str, pattern: str, site: str, *, first_line: int = 1) -> re.Match:
    matches = list(re.finditer(pattern, text, re.MULTILINE))
    if len(matches) != 1:
        lines = ", ".join(str(first_line + text.count("\n", 0, match.start())) for match in matches)
        locations = f" (candidate lines: {lines})" if lines else ""
        raise AnchorError(f"{site}: expected one source anchor, found {len(matches)}{locations}")
    return matches[0]


def mask_non_code(text: str) -> str:
    # Retain offsets and line numbers while ignoring examples in comments and literals.
    def blank(match: re.Match) -> str:
        return re.sub(r"[^\n]", " ", match[0])

    comments_or_literals = (
        r"//(?:\\\n|[^\n])*|/\*[\s\S]*?\*/"
        r"""|"(?:\\[\s\S]|[^"\\\n])*"|'(?:\\[\s\S]|[^'\\\n])*'"""
    )
    code = re.sub(comments_or_literals, blank, text)
    return re.sub(r"^[ \t]*#(?:\\\n|[^\n])*", blank, code, flags=re.MULTILINE)


def function_body(text: str, name: str, source: Path) -> re.Match:
    pattern = rf"^{name}\s*\([^;{{}}]*\)\s*\{{\n(?P<body>(?s:.*?))^\}}"
    return require_one(text, pattern, f"{source}: {name}")


def add_before_includes(text: str, addition: str) -> str:
    include = re.search(r"^#include[ \t]", text, re.MULTILINE)
    if include is None:
        raise ValueError("Expected a DXE Core source include before adding diagnostics")
    return text[:include.start()] + addition + text[include.start():]


def add_markers(text: str, markers: list[tuple[int, str]]) -> str:
    for offset, label in reversed(markers):
        text = text[:offset] + f'  NP05J_DXE_TRIAL_MARK ("{label}");\n' + text[offset:]
    return add_before_includes(text, MARKER_MACRO)


def mark_dxe_main(text: str, source: Path) -> tuple[str, str | None]:
    function = function_body(mask_non_code(text), "DxeMain", source)
    start = function.start("body")
    first_line = text.count("\n", 0, start) + 1
    body = text[start:function.end("body")]
    vectors = require_one(
        body, r"^  (?:Status\s*=\s*)?InitializeCpuExceptionHandlers\s*\([^;{}]*\);[ \t]*\n",
        f"{source}: DxeMain vector installation", first_line=first_line,
    )
    dispatch = require_one(
        body, r"^  (?:Status\s*=\s*)?CoreDispatcher[ \t]*\([ \t]*\);[ \t]*$",
        f"{source}: DxeMain dispatcher", first_line=first_line,
    )
    if vectors.end() > dispatch.start():
        raise AnchorError(f"{source}: DxeMain dispatcher precedes vector installation")

    # This call is only an order check. Match the callee regardless of how its
    # result is used; the marker itself still belongs on the success return.
    memory_site = f"{source}: DxeMain memory services (CoreInitializeMemoryServices)"
    memory_issue = None
    try:
        memory = require_one(
            function["body"], r"\bCoreInitializeMemoryServices\s*\(",
            memory_site, first_line=first_line,
        )
        if not vectors.end() <= memory.start() < dispatch.start():
            line = first_line + body.count("\n", 0, memory.start())
            raise AnchorError(f"{memory_site}: call at line {line} must follow vector installation and precede CoreDispatcher")
    except AnchorError as exc:
        memory_issue = str(exc)

    patched = add_markers(text, [
        (start, "1/4 DxeMain entry"),
        (start + vectors.end(), "2/4 DXE Core vectors installed"),
        (start + dispatch.start(), "4/4 before CoreDispatcher"),
    ])
    return patched, memory_issue


def mark_memory_ready(text: str, source: Path) -> str:
    # Mark the existing success path; the caller's ASSERT_EFI_ERROR can return.
    function = function_body(mask_non_code(text), "CoreInitializeMemoryServices", source)
    start = function.start("body")
    body = function["body"]
    status = r"(?:EFI_SUCCESS|RETURN_SUCCESS)"
    success = require_one(
        body, rf"\breturn\b\s*(?:{status}|\(\s*{status}\s*\))\s*;",
        f"{source}: CoreInitializeMemoryServices success return",
        first_line=text.count("\n", 0, start) + 1,
    )
    offset = start + success.start()
    line_start = text.rfind("\n", 0, offset) + 1
    previous = body[:success.start()].rstrip()
    # Inserting a statement before an unbraced if/else/loop would change control flow.
    if text[line_start:offset].strip() or (previous and previous[-1] not in ";{}"):
        line = text.count("\n", 0, offset) + 1
        raise AnchorError(f"{source}:{line}: CoreInitializeMemoryServices success return is not a standalone statement")
    return add_markers(text, [(line_start, "3/4 memory services ready")])


def mark_dispatcher(text: str, source: Path) -> str:
    function = function_body(mask_non_code(text), "CoreDispatcher", source)
    start = function.start("body")
    site = f"{source}: CoreDispatcher driver CoreStartImage"
    call = require_one(
        function["body"],
        r"\bCoreStartImage\s*\(\s*(?P<driver>[A-Za-z_]\w*)\s*->\s*ImageHandle\s*,\s*NULL\s*,\s*NULL\s*\)",
        site, first_line=text.count("\n", 0, start) + 1,
    )
    begin, end = start + call.start(), start + call.end()
    if re.search(r"^[ \t]*#", text[begin:end], re.MULTILINE):
        raise AnchorError(f"{site}: cannot wrap a call containing preprocessor directives")
    # Substitute only the call expression, preserving the surrounding control flow.
    patched = text[:begin] + f"NP05J_DXE_TRIAL_DISPATCH_IMAGE ({call['driver']})" + text[end:]
    return add_before_includes(patched, DISPATCH_TRACE)


def mark_image_start(text: str, source: Path) -> str:
    # Keep access to CoreLoadedImageInfo local to the loader's translation unit.
    end = function_body(mask_non_code(text), "CoreStartImage", source).end()
    line_end = text.find("\n", end)
    if line_end == -1:
        return text + "\n\n" + IMAGE_TRACE
    return text[:line_end + 1] + "\n" + IMAGE_TRACE + text[line_end + 1:]


def declare_dependencies(text: str) -> str:
    for section, entry in (
        ("Packages", "AndromedaPkg/AndromedaPkg.dec"),
        ("LibraryClasses", "SerialPortLib"),
        ("LibraryClasses", "DefaultExceptionHandlerLib"),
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


def read_source(path: Path) -> tuple[bytes, str]:
    original = path.read_bytes()
    text = original.decode("utf-8").replace("\r\n", "\n")
    if "NP05J_DXE_TRIAL_MARK" in text or "Np05jDxeTrialDiagnostics.h" in text:
        raise ValueError(f"{path}: already contains DXE_TRIAL markers; expected unmodified source")
    return original, text


def main(command: list[str]) -> int:
    if not command:
        raise ValueError("Expected the platform build command")
    fallback = os.environ.get(MEMORY_MARKER_FALLBACK, "0")
    if fallback not in ("0", "1"):
        raise ValueError(f"{MEMORY_MARKER_FALLBACK} must be 0 or 1")

    core = Path("MU_BASECORE/MdeModulePkg/Core/Dxe").resolve()
    dxe_main = core / "DxeMain/DxeMain.c"
    gcd = core / "Gcd/Gcd.c"
    inf = core / "DxeMain.inf"
    # Validate all anchors before staging any source in the build workspace.
    original_main, main_text = read_source(dxe_main)
    patched_main, memory_issue = mark_dxe_main(main_text, dxe_main)
    edits = [(dxe_main, original_main, patched_main.encode("utf-8"))]
    try:
        original_gcd, gcd_text = read_source(gcd)
        if memory_issue is None:
            patched_gcd = mark_memory_ready(gcd_text, gcd)
            edits.append((gcd, original_gcd, patched_gcd.encode("utf-8")))
    except AnchorError as exc:
        memory_issue = str(exc)
    except FileNotFoundError:
        if memory_issue is None:
            memory_issue = f"{gcd}: memory-service source file not found"
    if memory_issue is not None:
        if fallback == "0":
            raise AnchorError(f"{memory_issue}; set {MEMORY_MARKER_FALLBACK}=1 to skip marker 3/4 on anchor mismatch")
        print(
            f"WARNING: DXE_TRIAL progress markers: {memory_issue}; "
            "skipping 3/4 memory services ready; continuing with markers 1/4, 2/4 and 4/4.",
            file=sys.stderr,
            flush=True,
        )
    for name, transform in (
        ("Dispatcher/Dispatcher.c", mark_dispatcher),
        ("Image/Image.c", mark_image_start),
    ):
        path = core / name
        original, text = read_source(path)
        edits.append((path, original, transform(text, path).encode("utf-8")))
    original_inf, inf_text = read_source(inf)
    patched_inf = declare_dependencies(inf_text).encode("utf-8")
    if patched_inf != original_inf:
        edits.append((inf, original_inf, patched_inf))
    with ExitStack() as staged:
        for edit in edits:
            staged.enter_context(stage_source(*edit))
        return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, ValueError) as exc:
        sys.exit(f"ERROR: DXE_TRIAL progress markers: {exc}")
