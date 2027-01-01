import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from scripts import np05j_dxe_trial_progress as progress


MEMORY_CALL = "  CoreInitializeMemoryServices (&HobStart);\n"
VECTOR_CALL = "  InitializeCpuExceptionHandlers (HobStart);\n"
DISPATCH_CALL = "  CoreDispatcher ();\n"
SUCCESS_RETURN = "  return EFI_SUCCESS;\n"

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

INF = """[Packages]
  MdePkg/MdePkg.dec

[LibraryClasses]
  DebugLib
"""


def marker(label: str) -> str:
    return f'  NP05J_DXE_TRIAL_MARK ("{label}");\n'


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


class WrapperTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.workspace = Path(temp.name)
        core = self.workspace / "MU_BASECORE/MdeModulePkg/Core/Dxe"
        self.main_file = core / "DxeMain/DxeMain.c"
        self.gcd_file = core / "Gcd/Gcd.c"
        self.inf_file = core / "DxeMain.inf"
        self.files = (self.main_file, self.gcd_file, self.inf_file)
        for path in self.files:
            path.parent.mkdir(parents=True, exist_ok=True)
        self.main_file.write_bytes(DXE_MAIN.replace("\n", "\r\n").encode())
        self.gcd_file.write_bytes(GCD.encode())
        self.inf_file.write_bytes(INF.encode())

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

    def test_mock_build_failure_is_propagated(self):
        self.main_file.write_bytes(DXE_MAIN.replace(MEMORY_CALL, "").encode())
        result = self.run_wrapper("1", build_status=17)
        self.assertEqual(result.returncode, 17)
        self.assertIn("BUILD INVOKED", result.stdout)

    def test_rejects_an_invalid_fallback_value(self):
        result = self.run_wrapper("yes")
        self.assertEqual(result.returncode, 1)
        self.assertIn(f"{progress.MEMORY_MARKER_FALLBACK} must be 0 or 1", result.stderr)
        self.assertNotIn("BUILD INVOKED", result.stdout)


if __name__ == "__main__":
    unittest.main()
