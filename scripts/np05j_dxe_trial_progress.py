"""Insert DXE Core diagnostics only for the duration of a trial build."""

from contextlib import ExitStack, contextmanager
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


MEMORY_MARKER_FALLBACK = "PABL_NP05J_TRIAL_ALLOW_MISSING_MEMORY_MARKER"
PREPROCESSOR = re.compile(r"^[ \t]*#[ \t]*(\w*)(?:\\\n|[^\n])*", re.MULTILINE)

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


DISPATCH_TRACE = r"""#ifndef PABL_NP05J_DXE_TRIAL
#error "DXE_TRIAL Dispatcher.c was staged, but PABL_NP05J_DXE_TRIAL is not defined"
#endif
#include <Library/Np05jDxeTrialDiagnostics.h>

#if defined (USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1) && \
    defined (USE_MEMORY_FOR_SERIAL_OUTPUT) && (USE_MEMORY_FOR_SERIAL_OUTPUT == 0)
#include <Library/FrameBufferSerialPortLib.h>

STATIC inline VOID
Np05jDxeTrialRecordDispatcherEntry (VOID)
{
  STATIC CONST UINT8  Marker[] = "NP05J DXE_TRIAL: DISP_ENTER\r\n";
  BOOLEAN             FirstEntry;

  FirstEntry = (gNp05jDxeTrialDispatchStep == Np05jDxeTrialDispNone);
  Np05jDxeTrialRecordDispatchStep (Np05jDxeTrialDispEnter);
  if (FirstEntry) {
    SerialPortWriteRingOnly (Marker, sizeof (Marker) - 1);
  }
}
#else
#define Np05jDxeTrialRecordDispatcherEntry() \
  Np05jDxeTrialRecordDispatchStep (Np05jDxeTrialDispEnter)
#endif

#define NP05J_DXE_TRIAL_DISPATCH_IMAGE(Driver) \
  (Np05jDxeTrialRecordDispatchStep (Np05jDxeTrialDispPreStartImage), \
   Np05jDxeTrialStartImage ((Driver)->ImageHandle, &(Driver)->FileName))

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


def mask_non_code(text: str, *, keep_directives: bool = False) -> str:
    # Retain offsets and line numbers while ignoring examples in comments and literals.
    def blank(match: re.Match) -> str:
        return re.sub(r"[^\n]", " ", match[0])

    comments_or_literals = (
        r"//(?:\\\n|[^\n])*|/\*[\s\S]*?\*/"
        r"""|"(?:\\[\s\S]|[^"\\\n])*"|'(?:\\[\s\S]|[^'\\\n])*'"""
    )
    code = re.sub(comments_or_literals, blank, text)
    return code if keep_directives else PREPROCESSOR.sub(blank, code)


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
    body = function["body"]
    first_line = text.count("\n", 0, start) + 1
    call = require_one(
        body,
        r"\bCoreStartImage\s*\(\s*(?P<driver>[A-Za-z_]\w*)\s*->\s*ImageHandle\s*,\s*NULL\s*,\s*NULL\s*\)",
        f"{source}: CoreDispatcher driver CoreStartImage", first_line=first_line,
    )
    begin, end = start + call.start(), start + call.end()
    queue = require_one(
        body, r"^(?P<indent>[ \t]+)while\s*\(\s*!\s*IsListEmpty\s*\(\s*&\s*mScheduledQueue\s*\)\s*\)\s*\{[ \t]*\n",
        f"{source}: CoreDispatcher scheduled queue loop", first_line=first_line,
    )
    queue_line = first_line + body.count("\n", 0, queue.start())
    preceding = body[:queue.start()].rstrip()
    if preceding and preceding[-1] not in ";{}":
        raise AnchorError(f"{source}:{queue_line}: CoreDispatcher queue loop is not a standalone statement")
    if queue.end() > call.start():
        raise AnchorError(f"{source}:{queue_line}: CoreDispatcher queue loop must precede the CoreStartImage call")

    # Ignore lookalikes in comments, but reject matches the preprocessor could omit.
    directives = list(PREPROCESSOR.finditer(mask_non_code(text, keep_directives=True)))
    include = next((directive for directive in directives if directive[1] == "include"), None)
    if include is None or include.start() >= function.start():
        raise AnchorError(f"{source}: expected an include before CoreDispatcher for the diagnostic preamble")
    for label, offset, limit in (
        ("diagnostic preamble", include.start(), include.start()),
        ("DISP_ENTER", function.start(), start),
        ("QUEUE_CHECK/QUEUE_READY", start + queue.start(), start + queue.end()),
        ("PRE_START_IMAGE", begin, end),
    ):
        nesting = sum(
            {"if": 1, "ifdef": 1, "ifndef": 1, "endif": -1}.get(directive[1], 0)
            for directive in directives if directive.start() < offset
        )
        line = text.count("\n", 0, offset) + 1
        if nesting:
            raise AnchorError(f"{source}:{line}: {label} anchor is inside a preprocessor conditional")
        if any(offset <= directive.start() < limit for directive in directives):
            raise AnchorError(f"{source}:{line}: {label} anchor contains preprocessor directives")

    depth = 1
    for brace in re.findall(r"[{}]", body[queue.end():call.start()]):
        depth += 1 if brace == "{" else -1
        if depth == 0:
            raise AnchorError(f"{source}:{queue_line}: CoreStartImage is outside the scheduled queue loop")

    # Substitute only the call expression, preserving the surrounding control flow.
    patched = text[:begin] + f"NP05J_DXE_TRIAL_DISPATCH_IMAGE ({call['driver']})" + text[end:]
    indent = queue["indent"]
    for offset, spaces, step in (
        (start + queue.end(), indent + "  ", "QueueReady"),
        (start + queue.start(), indent, "QueueCheck"),
    ):
        marker = f"{spaces}Np05jDxeTrialRecordDispatchStep (Np05jDxeTrialDisp{step});\n"
        patched = patched[:offset] + marker + patched[offset:]
    patched = patched[:start] + "  Np05jDxeTrialRecordDispatcherEntry ();\n" + patched[start:]
    return patched[:include.start()] + DISPATCH_TRACE + patched[include.start():]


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


def read_git(repo: Path, *args: str) -> bytes:
    result = subprocess.run(
        ["git", *args], cwd=repo, capture_output=True, check=False,
        env={**os.environ, "GIT_NO_LAZY_FETCH": "1", "GIT_ALLOW_PROTOCOL": ""},
    )
    if result.returncode:
        raise ValueError(f"{repo}: git {' '.join(args)} failed: {result.stderr.decode(errors='replace').strip()}")
    return result.stdout


def verify_dispatcher_checkout(basecore: Path, dispatcher: Path, original: bytes) -> str:
    # build_device.sh already checks the mu_aloha_platforms HEAD. Use its
    # submodule lock so a cached or manually updated MU_BASECORE cannot slip in.
    gitlink = read_git(Path.cwd(), "ls-tree", "HEAD", "--", "MU_BASECORE").strip()
    locked = re.fullmatch(rb"160000 commit ([0-9a-f]{40})\tMU_BASECORE", gitlink)
    if locked is None:
        raise ValueError(f"{dispatcher}: mu_aloha_platforms HEAD does not lock MU_BASECORE as a submodule")
    expected = locked[1].decode("ascii")
    actual = read_git(basecore, "rev-parse", "--verify", "HEAD").decode("ascii").strip()
    if actual != expected:
        raise ValueError(f"{dispatcher}: MU_BASECORE HEAD {actual} does not match locked {expected}")
    path = dispatcher.relative_to(basecore).as_posix()
    committed = read_git(basecore, "cat-file", "blob", f"{expected}:{path}")
    if original.replace(b"\r\n", b"\n") != committed.replace(b"\r\n", b"\n"):
        raise ValueError(f"{dispatcher}: working copy differs from locked MU_BASECORE@{expected}")
    return expected


def main(command: list[str]) -> int:
    if not command:
        raise ValueError("Expected the platform build command")
    fallback = os.environ.get(MEMORY_MARKER_FALLBACK, "0")
    if fallback not in ("0", "1"):
        raise ValueError(f"{MEMORY_MARKER_FALLBACK} must be 0 or 1")

    basecore = Path("MU_BASECORE").resolve()
    core = basecore / "MdeModulePkg/Core/Dxe"
    dxe_main = core / "DxeMain/DxeMain.c"
    gcd = core / "Gcd/Gcd.c"
    inf = core / "DxeMain.inf"
    dispatcher = core / "Dispatcher/Dispatcher.c"
    # Validate all anchors before staging any source in the build workspace.
    original_dispatcher, dispatcher_text = read_source(dispatcher)
    revision = verify_dispatcher_checkout(basecore, dispatcher, original_dispatcher)
    patched_dispatcher = mark_dispatcher(dispatcher_text, dispatcher).encode("utf-8")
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
    edits.append((dispatcher, original_dispatcher, patched_dispatcher))
    image = core / "Image/Image.c"
    original_image, image_text = read_source(image)
    edits.append((image, original_image, mark_image_start(image_text, image).encode("utf-8")))
    original_inf, inf_text = read_source(inf)
    patched_inf = declare_dependencies(inf_text).encode("utf-8")
    if patched_inf != original_inf:
        edits.append((inf, original_inf, patched_inf))
    with ExitStack() as staged:
        for edit in edits:
            staged.enter_context(stage_source(*edit))
        print(
            f"DXE_TRIAL: staged {dispatcher} from MU_BASECORE@{revision} "
            "(DISP_ENTER, QUEUE_CHECK, QUEUE_READY, PRE_START_IMAGE)",
            flush=True,
        )
        return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, ValueError) as exc:
        sys.exit(f"ERROR: DXE_TRIAL progress markers: {exc}")
