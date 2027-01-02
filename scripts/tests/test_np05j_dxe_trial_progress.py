import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from scripts import np05j_dxe_trial_progress as progress


MEMORY_CALL = "  CoreInitializeMemoryServices (&HobStart);\n"
VECTOR_CALL = "  InitializeCpuExceptionHandlers (HobStart);\n"
DISPATCH_CALL = "  CoreDispatcher ();\n"
SUCCESS_RETURN = "  return EFI_SUCCESS;\n"
QUEUE_LOOP = "  while (!IsListEmpty (&mScheduledQueue)) {\n"
START_IMAGE = "    Status = CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);\n"

DXE_MAIN = """#include "DxeMain.h"

VOID
DxeMain (
  IN VOID *HobStart
  )
{
  InitializeCpuExceptionHandlers (HobStart);
  CoreInitializeMemoryServices (&HobStart);
  CoreDispatcher ();
}
"""

GCD = """#include "DxeMain.h"

EFI_STATUS
CoreInitializeMemoryServices (
  IN OUT VOID **HobStart
  )
{
  if (*HobStart == NULL) {
    return EFI_NOT_FOUND;
  }

  return EFI_SUCCESS;
}
"""

DISPATCHER = """#include "DxeMain.h"

EFI_STATUS
EFIAPI
CoreDispatcher (VOID)
{
  EFI_STATUS Status = EFI_NOT_FOUND;
  EFI_CORE_DRIVER_ENTRY *DriverEntry;

  while (!IsListEmpty (&mScheduledQueue)) {
    DriverEntry = GetNextDriver ();
    Status = CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);
  }
  return Status;
}
"""

IMAGE = """#include "DxeMain.h"

STATIC
LOADED_IMAGE_PRIVATE_DATA *
CoreLoadedImageInfo (EFI_HANDLE ImageHandle)
{
  return LookupImage (ImageHandle);
}

EFI_STATUS
EFIAPI
CoreStartImage (EFI_HANDLE ImageHandle, UINTN *ExitDataSize, CHAR16 **ExitData)
{
  if (CoreLoadedImageInfo (ImageHandle) == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  return InvokeImage (ImageHandle, ExitDataSize, ExitData);
}
"""

INF = """[Packages]
  MdePkg/MdePkg.dec

[LibraryClasses]
  DebugLib
"""


def marker(label: str) -> str:
    return f'  NP05J_DXE_TRIAL_MARK ("{label}");\n'


def dispatch_step(name: str, indent: str = "  ") -> str:
    return f"{indent}Np05jDxeTrialRecordDispatchStep (Np05jDxeTrialDisp{name});\n"


class AnchorTests(unittest.TestCase):
    def test_accepts_common_memory_call_forms(self):
        calls = (
            MEMORY_CALL,
            "  Status = CoreInitializeMemoryServices (&HobStart);\n",
            "\tInitStatus =\n    CoreInitializeMemoryServices /* early init */ (\n      &HobStart\n      );\n",
            "  (VOID) CoreInitializeMemoryServices\n    (&HobStart);\n",
            "  ASSERT_EFI_ERROR (CoreInitializeMemoryServices (&HobStart));\n",
        )
        for call in calls:
            with self.subTest(call=call):
                source = DXE_MAIN.replace(MEMORY_CALL, call)
                expected = source.replace("{\n", "{\n" + marker("1/4 DxeMain entry"), 1)
                expected = expected.replace(VECTOR_CALL, VECTOR_CALL + marker("2/4 DXE Core vectors installed"))
                expected = expected.replace(DISPATCH_CALL, marker("4/4 before CoreDispatcher") + DISPATCH_CALL)
                patched, issue = progress.mark_dxe_main(source, Path("DxeMain.c"))
                self.assertIsNone(issue)
                self.assertEqual(patched, progress.MARKER_MACRO + expected)

    def test_ignores_comments_literals_and_calls_outside_dxe_main(self):
        lookalikes = (
            "  /* CoreInitializeMemoryServices (HobStart); */\n"
            '  Debug ("\\\"CoreInitializeMemoryServices (HobStart)");\n'
            "  // CoreInitializeMemoryServices (HobStart);\n"
            "  #define InitMemory CoreInitializeMemoryServices (HobStart)\n"
        )
        source = DXE_MAIN.replace(MEMORY_CALL, lookalikes)
        source += "\nVOID\nHelper (VOID)\n{\n" + MEMORY_CALL + "}\n"
        _, issue = progress.mark_dxe_main(source, Path("DxeMain.c"))
        self.assertIn("expected one source anchor, found 0", issue)

    def test_rejects_memory_call_out_of_order(self):
        source = DXE_MAIN.replace(MEMORY_CALL, "").replace(DISPATCH_CALL, DISPATCH_CALL + MEMORY_CALL)
        _, issue = progress.mark_dxe_main(source, Path("DxeMain.c"))
        self.assertIn("line 10 must follow vector installation and precede CoreDispatcher", issue)

    def test_memory_marker_is_inserted_at_the_explicit_success_return(self):
        for success_return in (SUCCESS_RETURN, "\treturn\n    (RETURN_SUCCESS); /* ready */\n"):
            with self.subTest(success_return=success_return):
                source = GCD.replace(SUCCESS_RETURN, "  /* return EFI_SUCCESS; */\n" + success_return)
                expected = source.replace(success_return, marker("3/4 memory services ready") + success_return)
                self.assertEqual(progress.mark_memory_ready(source, Path("Gcd.c")), progress.MARKER_MACRO + expected)

    def test_rejects_unbraced_success_return(self):
        source = GCD.replace(SUCCESS_RETURN, "  if (MemoryReady)\n    return EFI_SUCCESS;\n  return EFI_NOT_FOUND;\n")
        with self.assertRaisesRegex(progress.AnchorError, "success return is not a standalone statement"):
            progress.mark_memory_ready(source, Path("Gcd.c"))

    def test_dispatcher_steps_surround_the_queue_and_preserve_the_image_call_expression(self):
        other_call = (
            "\nEFI_STATUS\nOtherFunction (EFI_HANDLE Handle)\n{\n"
            "  return CoreStartImage (Handle, NULL, NULL);\n}\n"
        )
        variants = (
            START_IMAGE,
            "    Status = CoreStartImage (\n      DriverEntry /* file */ -> ImageHandle,\n      NULL,\n      NULL\n      );\n",
            "    if (DriverEntry != NULL)\n      (VOID)CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);\n",
        )
        for variant in variants:
            with self.subTest(variant=variant):
                source = DISPATCHER.replace(START_IMAGE, variant) + other_call
                patched = progress.mark_dispatcher(source, Path("Dispatcher.c"))
                before, call = variant.split("CoreStartImage", 1)
                wrapped = before + "NP05J_DXE_TRIAL_DISPATCH_IMAGE (DriverEntry)" + call[call.index(";"):]
                expected = DISPATCHER.replace(START_IMAGE, wrapped)
                expected = expected.replace("{\n", "{\n  Np05jDxeTrialRecordDispatcherEntry ();\n", 1)
                expected = expected.replace(
                    QUEUE_LOOP, dispatch_step("QueueCheck") + QUEUE_LOOP + dispatch_step("QueueReady", "    "),
                )
                self.assertEqual(patched, progress.DISPATCH_TRACE + expected + other_call)

    def test_dispatcher_anchor_requires_an_unambiguous_real_call(self):
        cases = (
            ("    // CoreStartImage (DriverEntry->ImageHandle, NULL, NULL);\n", 0),
            (START_IMAGE + START_IMAGE, 2),
            (START_IMAGE.replace("NULL, NULL", "&ExitDataSize, &ExitData"), 0),
        )
        for calls, count in cases:
            with self.subTest(calls=calls):
                source = DISPATCHER.replace(START_IMAGE, calls)
                with self.assertRaisesRegex(progress.AnchorError, f"Dispatcher.c: .*anchor, found {count}") as error:
                    progress.mark_dispatcher(source, Path("Dispatcher.c"))
                if count == 2:
                    self.assertIn("candidate lines: 12, 13", str(error.exception))

    def test_dispatcher_requires_a_standalone_scheduled_queue_loop(self):
        for replacement, message in (
            ("  while (!IsListEmpty (&OtherQueue)) {\n", "expected one source anchor, found 0"),
            ("  if (DriverEntry)\n" + QUEUE_LOOP, "queue loop is not a standalone statement"),
        ):
            with self.subTest(replacement=replacement):
                with self.assertRaisesRegex(progress.AnchorError, message):
                    progress.mark_dispatcher(DISPATCHER.replace(QUEUE_LOOP, replacement), Path("Dispatcher.c"))

    def test_dispatcher_rejects_a_start_image_call_outside_the_queue(self):
        source = DISPATCHER.replace(START_IMAGE, "").replace("  return Status;", START_IMAGE + "  return Status;")
        with self.assertRaisesRegex(progress.AnchorError, "CoreStartImage is outside the scheduled queue loop"):
            progress.mark_dispatcher(source, Path("Dispatcher.c"))

    def test_dispatcher_rejects_anchors_that_the_preprocessor_can_skip(self):
        for anchor, label in (
            ('#include "DxeMain.h"\n', "diagnostic preamble"),
            (DISPATCHER[DISPATCHER.index("EFI_STATUS\nEFIAPI"):], "DISP_ENTER"),
            (DISPATCHER[DISPATCHER.index(QUEUE_LOOP):DISPATCHER.index("  return Status;")], "QUEUE_CHECK/QUEUE_READY"),
            (START_IMAGE, "PRE_START_IMAGE"),
        ):
            with self.subTest(label=label):
                disabled = DISPATCHER.replace(anchor, f"#if 0\n{anchor}#endif\n")
                with self.assertRaisesRegex(
                    progress.AnchorError, rf"Dispatcher\.c:\d+: {label} anchor is inside a preprocessor conditional",
                ):
                    progress.mark_dispatcher(disabled, Path("Dispatcher.c"))

    def test_start_image_wrapper_preserves_call_and_status(self):
        patched = progress.mark_image_start(IMAGE, Path("Image.c"))
        self.assertEqual(patched, IMAGE + "\n" + progress.IMAGE_TRACE)
        start, finish = progress.IMAGE_TRACE.split("Status = CoreStartImage (ImageHandle, NULL, NULL);")
        self.assertLess(start.index('"mov %0, sp"'), start.index("Np05jDxeTrialRecordStart ("))
        self.assertLess(finish.index('"mov %0, sp"'), finish.index("Np05jDxeTrialRecordDone (Number, Status, Sp);"))
        self.assertLess(finish.index("Np05jDxeTrialRecordDone ("), finish.index("return Status;"))
        self.assertIn("CoreLoadedImageInfo (ImageHandle)", start)
        self.assertIn("Image->Info.ImageBase", start)
        self.assertIn("Image->EntryPoint", start)


class WrapperTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.workspace = Path(temp.name)
        self.basecore = self.workspace / "MU_BASECORE"
        core = self.basecore / "MdeModulePkg/Core/Dxe"
        self.main_file = core / "DxeMain/DxeMain.c"
        self.gcd_file = core / "Gcd/Gcd.c"
        self.dispatcher_file = core / "Dispatcher/Dispatcher.c"
        self.image_file = core / "Image/Image.c"
        self.inf_file = core / "DxeMain.inf"
        self.files = (self.main_file, self.gcd_file, self.dispatcher_file, self.image_file, self.inf_file)
        for path in self.files:
            path.parent.mkdir(parents=True, exist_ok=True)
        self.main_file.write_bytes(DXE_MAIN.replace("\n", "\r\n").encode())
        self.gcd_file.write_bytes(GCD.encode())
        self.dispatcher_file.write_bytes(DISPATCHER.replace("\n", "\r\n").encode())
        self.image_file.write_bytes(IMAGE.encode())
        self.inf_file.write_bytes(INF.encode())
        self.git(self.workspace, "init", "-q", "--template=")
        self.git(self.basecore, "init", "-q", "--template=")
        self.pin_dispatcher()

    def git(self, repo: Path, *args: str) -> str:
        return subprocess.check_output(
            ["git", "-c", "user.name=DXE_TRIAL test fixture", "-c", "user.email=tests@users.noreply.github.com",
             "-c", "commit.gpgSign=false", "-c", "core.autocrlf=false",
             "-c", f"core.hooksPath={self.workspace / 'no-hooks'}", *args],
            cwd=repo, text=True,
        ).strip()

    def pin_dispatcher(self):
        self.git(self.basecore, "add", "--", self.dispatcher_file.relative_to(self.basecore).as_posix())
        self.git(self.basecore, "commit", "-qm", "Dispatcher fixture")
        self.pinned_revision = self.git(self.basecore, "rev-parse", "HEAD")
        self.git(self.workspace, "update-index", "--add", "--cacheinfo", f"160000,{self.pinned_revision},MU_BASECORE")
        self.git(self.workspace, "commit", "-qm", "Lock MU_BASECORE fixture")

    def run_wrapper(self, fallback: str | None = None, *, build_status: int = 0):
        env = os.environ.copy()
        env.pop(progress.MEMORY_MARKER_FALLBACK, None)
        if fallback is not None:
            env[progress.MEMORY_MARKER_FALLBACK] = fallback
        build = """\
from pathlib import Path
import sys
print("BUILD INVOKED")
for name in sys.argv[2:]:
    path = Path(name)
    if path.is_file():
        print(path.read_text(encoding="utf-8"))
raise SystemExit(int(sys.argv[1]))
"""
        originals = {path: path.read_bytes() for path in self.files if path.is_file()}
        result = subprocess.run(
            [sys.executable, "-B", str(Path(progress.__file__).resolve()),
             sys.executable, "-B", "-c", build, str(build_status), *map(str, self.files)],
            cwd=self.workspace,
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual({path: path.read_bytes() for path in self.files if path.is_file()}, originals)
        self.assertEqual(list(self.workspace.rglob(".np05j-dxe-*")), [])
        return result

    def test_default_fails_before_the_build_if_memory_call_is_missing_or_ambiguous(self):
        for calls, count in (("", 0), (MEMORY_CALL.rstrip() + " " + MEMORY_CALL.lstrip(), 2)):
            with self.subTest(count=count):
                self.main_file.write_bytes(DXE_MAIN.replace(MEMORY_CALL, calls).encode())
                result = self.run_wrapper()
                self.assertEqual(result.returncode, 1)
                self.assertNotIn("BUILD INVOKED", result.stdout)
                self.assertIn(str(self.main_file), result.stderr)
                self.assertIn(f"expected one source anchor, found {count}", result.stderr)
                self.assertIn(f"{progress.MEMORY_MARKER_FALLBACK}=1", result.stderr)
                if count == 2:
                    self.assertIn("candidate lines: 9, 9", result.stderr)

    def test_opt_in_degrades_only_the_memory_marker(self):
        cases = (
            (DXE_MAIN.replace(MEMORY_CALL, ""), GCD, self.main_file),
            (DXE_MAIN, GCD.replace(SUCCESS_RETURN, "  return Status;\n"), self.gcd_file),
            (DXE_MAIN, GCD.replace("return EFI_NOT_FOUND;", "return EFI_SUCCESS;"), self.gcd_file),
        )
        for main_source, gcd_source, failed_path in cases:
            with self.subTest(failed_path=failed_path, gcd=gcd_source):
                self.main_file.write_bytes(main_source.encode())
                self.gcd_file.write_bytes(gcd_source.encode())
                strict = self.run_wrapper()
                self.assertEqual(strict.returncode, 1)
                self.assertNotIn("BUILD INVOKED", strict.stdout)
                self.assertIn(str(failed_path), strict.stderr)

                result = self.run_wrapper("1")
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("WARNING: DXE_TRIAL progress markers", result.stderr)
                self.assertIn(str(failed_path), result.stderr)
                self.assertIn("skipping 3/4 memory services ready", result.stderr)
                self.assertIn("BUILD INVOKED", result.stdout)
                self.assertIn(gcd_source, result.stdout)
                self.assertNotIn('NP05J_DXE_TRIAL_MARK ("3/4', result.stdout)
                for number in (1, 2, 4):
                    self.assertIn(f'NP05J_DXE_TRIAL_MARK ("{number}/4', result.stdout)

    def test_opt_in_allows_a_version_without_gcd_at_the_expected_path(self):
        self.gcd_file.unlink()
        strict = self.run_wrapper()
        self.assertEqual(strict.returncode, 1)
        self.assertNotIn("BUILD INVOKED", strict.stdout)
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(f"{self.gcd_file}: memory-service source file not found", result.stderr)
        self.assertIn("skipping 3/4 memory services ready", result.stderr)
        self.assertIn("BUILD INVOKED", result.stdout)

    def test_valid_memory_anchors_still_get_the_marker_with_or_without_fallback(self):
        for fallback in (None, "1"):
            with self.subTest(fallback=fallback):
                result = self.run_wrapper(fallback)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn(marker("3/4 memory services ready") + SUCCESS_RETURN, result.stdout)
                self.assertIn("AndromedaPkg/AndromedaPkg.dec", result.stdout)
                self.assertIn("  SerialPortLib\n", result.stdout)
                self.assertIn("  DefaultExceptionHandlerLib\n", result.stdout)
                self.assertIn("Status = NP05J_DXE_TRIAL_DISPATCH_IMAGE (DriverEntry);", result.stdout)
                self.assertIn("Np05jDxeTrialRecordDone (Number, Status, Sp);", result.stdout)
                self.assertIn(
                    f"DXE_TRIAL: staged {self.dispatcher_file} from MU_BASECORE@{self.pinned_revision}", result.stdout,
                )
                self.assertEqual(result.stderr, "")

    def test_fallback_does_not_hide_unrelated_anchor_errors(self):
        self.main_file.write_bytes(DXE_MAIN.replace(DISPATCH_CALL, "").encode())
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 1)
        self.assertIn("DxeMain dispatcher: expected one source anchor, found 0", result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_fallback_rejects_stale_markers(self):
        self.main_file.write_bytes(DXE_MAIN.replace(MEMORY_CALL, "").encode())
        self.gcd_file.write_bytes((progress.MARKER_MACRO + GCD).encode())
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 1)
        self.assertIn("already contains DXE_TRIAL markers", result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_dispatcher_anchor_must_pass_even_with_memory_fallback(self):
        self.dispatcher_file.write_bytes(DISPATCHER.replace(START_IMAGE, "").encode())
        self.pin_dispatcher()
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 1)
        self.assertIn(
            f"{self.dispatcher_file}: CoreDispatcher driver CoreStartImage: expected one source anchor, found 0",
            result.stderr,
        )
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_image_anchor_must_pass_even_with_memory_fallback(self):
        self.image_file.write_bytes(IMAGE.replace("CoreStartImage (", "OtherStartImage (").encode())
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"{self.image_file}: CoreStartImage: expected one source anchor, found 0", result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_dispatcher_requires_the_locked_submodule_revision(self):
        self.git(self.basecore, "commit", "--allow-empty", "-qm", "Different checkout")
        actual = self.git(self.basecore, "rev-parse", "HEAD")
        result = self.run_wrapper("1")
        self.assertEqual(result.returncode, 1)
        self.assertIn(
            f"{self.dispatcher_file}: MU_BASECORE HEAD {actual} does not match locked {self.pinned_revision}",
            result.stderr,
        )
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_dispatcher_requires_the_locked_source_contents(self):
        self.dispatcher_file.write_bytes(self.dispatcher_file.read_bytes() + b"\r\n// Local edit\r\n")
        result = self.run_wrapper()
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"{self.dispatcher_file}: working copy differs from locked MU_BASECORE@{self.pinned_revision}",
                      result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)

    def test_mock_build_failure_is_propagated(self):
        self.main_file.write_bytes(DXE_MAIN.replace(MEMORY_CALL, "").encode())
        result = self.run_wrapper("1", build_status=17)
        self.assertEqual(result.returncode, 17)
        self.assertIn("BUILD INVOKED", result.stdout)
        self.assertIn(dispatch_step("QueueCheck") + QUEUE_LOOP, result.stdout)

    def test_rejects_an_invalid_fallback_value(self):
        result = self.run_wrapper("yes")
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"{progress.MEMORY_MARKER_FALLBACK} must be 0 or 1", result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)


class SnapshotTests(unittest.TestCase):
    def test_exception_sees_only_the_last_published_dispatch_step_and_image_records(self):
        compiler = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
        if compiler is None:
            self.skipTest("A host C compiler is required for the snapshot test")
        root = Path(progress.__file__).resolve().parent.parent
        handler = (
            root / "src_overlay/Platforms/AndromedaPkg/Library/DefaultExceptionHandlerLib/AArch64/DefaultExceptionHandler.c"
        ).read_text(encoding="utf-8")
        header = (
            root / "src_overlay/Platforms/AndromedaPkg/Include/Library/Np05jDxeTrialDiagnostics.h"
        ).read_text(encoding="utf-8").replace("#include <Uefi.h>\n", "")
        dispatcher = progress.mark_dispatcher(
            DISPATCHER.replace("Status = EFI_NOT_FOUND", "Status = InitialStatus ()"), Path("Dispatcher.c"),
        )
        dispatcher = "\n".join(line for line in dispatcher.splitlines() if not line.startswith("#include "))
        # Run the real recorder and formatter on the host, without EL register reads.
        records = handler.split("#ifdef PABL_NP05J_DXE_TRIAL\ntypedef", 1)[1]
        records = "typedef" + records.split("#define TRIAL_STACK_BYTES", 1)[0]
        fixture = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#define STATIC static
#define CONST const
#define VOID void
#define IN
#define EFIAPI
#define ARRAY_SIZE(Array) (sizeof(Array) / sizeof((Array)[0]))
#define EFI_NOT_FOUND 14
typedef char CHAR8;
typedef uint64_t UINT64;
typedef uint32_t UINT32;
typedef UINT64 UINTN;
typedef UINTN EFI_STATUS;
typedef void *EFI_HANDLE;
typedef struct { unsigned char Data[16]; } EFI_GUID;

""" + header + r"""
static UINT64 Expected[7];
static unsigned char ExpectedGuid;
static unsigned Printed;
static unsigned DispatchPrinted;
static const char *ExpectedDispatch;
static void (*BeforePublish)(void);

static void MemoryFence (void) {
  if (BeforePublish != NULL) {
    void (*Report)(void) = BeforePublish;
    BeforePublish = NULL;
    Report ();
  }
}

static void ExcPrint (const char *Format, ...) {
  const char *FirstBreak = strchr(Format, '\n');
  assert(FirstBreak != NULL && Format[strlen(Format) - 1] == '\n');
  va_list Args;
  va_start(Args, Format);
  if (strcmp(Format, "[DXE_TRIAL] DISP_LAST=%a\n") == 0) {
    assert(strcmp(va_arg(Args, const char *), ExpectedDispatch) == 0);
    va_end(Args);
    ++DispatchPrinted;
    return;
  }
  assert(strncmp(Format, "[DXE_TRIAL] LAST=", 17) == 0);
  assert(strncmp(FirstBreak + 1, "DONE(", 5) == 0);
  assert(strchr(FirstBreak + 1, '\n') == Format + strlen(Format) - 1);
  assert(va_arg(Args, UINT64) == Expected[0]);
  const EFI_GUID *Guid = va_arg(Args, const EFI_GUID *);
  assert(Guid->Data[15] == ExpectedGuid);
  for (unsigned Index = 1; Index < 7; ++Index) {
    assert(va_arg(Args, UINT64) == Expected[Index]);
  }
  va_end(Args);
  ++Printed;
}
""" + records + r"""
typedef struct {
  EFI_HANDLE ImageHandle;
  EFI_GUID FileName;
} EFI_CORE_DRIVER_ENTRY;
static EFI_CORE_DRIVER_ENTRY Driver = { &Driver, {{0}} };
static unsigned mScheduledQueue;

static EFI_STATUS InitialStatus (void) {
  assert(gNp05jDxeTrialDispatchStep == Np05jDxeTrialDispEnter);
  return EFI_NOT_FOUND;
}

static int IsListEmpty (const unsigned *Queued) {
  if (*Queued != 0) {
    assert(gNp05jDxeTrialDispatchStep == Np05jDxeTrialDispQueueCheck);
  }
  return *Queued == 0;
}

static EFI_CORE_DRIVER_ENTRY *GetNextDriver (void) {
  assert(gNp05jDxeTrialDispatchStep == Np05jDxeTrialDispQueueReady);
  mScheduledQueue = 0;
  return &Driver;
}

EFI_STATUS Np05jDxeTrialStartImage (EFI_HANDLE Handle, const EFI_GUID *Guid) {
  assert(gNp05jDxeTrialDispatchStep == Np05jDxeTrialDispPreStartImage);
  assert(Handle == Driver.ImageHandle && Guid == &Driver.FileName);
  return 0x8000000000000003ULL;
}
""" + dispatcher + r"""

int main (void) {
  ExpectedDispatch = "NONE";
  ReportTrialLastDispatch ();

  assert(CoreDispatcher () == EFI_NOT_FOUND);
  assert(DispatchPrinted == 1);
  ExpectedDispatch = "QUEUE_CHECK";
  ReportTrialLastDispatch ();

  mScheduledQueue = 1;
  assert(CoreDispatcher () == 0x8000000000000003ULL);
  assert(DispatchPrinted == 2);
  ExpectedDispatch = "PRE_START_IMAGE";
  ReportTrialLastDispatch ();

  gNp05jDxeTrialDispatchStep = UINT32_MAX;
  ExpectedDispatch = "UNKNOWN";
  ReportTrialLastDispatch ();
  assert(DispatchPrinted == 4);

  EFI_GUID Guid = {{0}};
  Guid.Data[15] = 42;
  ReportTrialLastImage ();
  assert(Printed == 1);
  UINT64 Number = Np05jDxeTrialRecordStart (&Guid, 0x1000, 0x1800, 0x2000);
  assert(Number == 1 && Printed == 1);

  Guid.Data[15] = 99;
  ExpectedGuid = 42;
  Expected[0] = 1;
  Expected[1] = 0x1000;
  Expected[2] = 0x1800;
  Expected[3] = 0x2000;
  ReportTrialLastImage ();
  assert(Printed == 2);

  EFI_STATUS Error = 0x8000000000000003ULL;
  BeforePublish = ReportTrialLastImage;
  Np05jDxeTrialRecordDone (Number, Error, 0x2000);
  assert(Printed == 3);
  Expected[4] = Number;
  Expected[5] = Error;
  Expected[6] = 0x2000;

  BeforePublish = ReportTrialLastImage;
  Number = Np05jDxeTrialRecordStart (&Guid, 0x3000, 0x3800, 0x4000);
  assert(Number == 2 && Printed == 4);
  ExpectedGuid = 99;
  Expected[0] = Number;
  Expected[1] = 0x3000;
  Expected[2] = 0x3800;
  Expected[3] = 0x4000;
  ReportTrialLastImage ();
  assert(Printed == 5);

  Np05jDxeTrialRecordDone (Number, 0, 0x4000);
  assert(Printed == 5);
  Expected[4] = Number;
  Expected[5] = 0;
  Expected[6] = 0x4000;
  ReportTrialLastImage ();
  assert(Printed == 6);
  return 0;
}
"""
        with TemporaryDirectory() as temp:
            executable = Path(temp) / ("snapshots.exe" if os.name == "nt" else "snapshots")
            disabled = subprocess.run(
                [compiler, "-E", "-x", "c", "-"], input=fixture, capture_output=True, text=True, check=False,
            )
            self.assertNotEqual(disabled.returncode, 0)
            self.assertIn("Dispatcher.c was staged, but PABL_NP05J_DXE_TRIAL is not defined", disabled.stderr)
            build = subprocess.run(
                [compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-DPABL_NP05J_DXE_TRIAL",
                 "-x", "c", "-", "-o", str(executable)],
                input=fixture, capture_output=True, text=True, check=False,
            )
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(executable)], capture_output=True, text=True, check=False)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
