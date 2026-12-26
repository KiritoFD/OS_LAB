#!/usr/bin/env python3
"""Negative tests for output, guest status, timeout and host exit checks."""

import ast
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from qtest_protocol import (ProtocolError, image_digest, require_guest_success,
                            require_process_result, verify_private_image)


GOOD = b"""$ finaltests abi
GUEST_CASE id=abi-layout result=PASS
GUEST_FAMILY family=abi cases=1 failures=0
GUEST_EXIT_STATUS program=finaltests family=abi code=0 signal=0
$ """


def must_reject(name, operation):
    try:
        operation()
    except ProtocolError:
        print(f"HARNESS_NEGATIVE id={name} result=REJECTED")
        return
    raise SystemExit(f"harness incorrectly accepted negative case: {name}")


def main():
    require_guest_success(
        GOOD,
        program="finaltests",
        family="abi",
        required_cases=("abi-layout",),
    )
    print("HARNESS_POSITIVE id=valid-guest-status result=ACCEPTED")
    must_reject("missing-guest-command", lambda: require_guest_success(
        b"exec rm failed\r\n" + GOOD, program="finaltests",
        family="abi", required_cases=("abi-layout",)))
    must_reject(
        "echo-only",
        lambda: require_guest_success(
            b"$ finaltests abi\n$ ",
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "removed-marker",
        lambda: require_guest_success(
            GOOD.replace(b"GUEST_CASE id=abi-layout result=PASS\n", b""),
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "guest-case-failed",
        lambda: require_guest_success(
            GOOD.replace(b"result=PASS", b"result=FAIL").replace(
                b"failures=0", b"failures=1"
            ),
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "guest-exit-nonzero",
        lambda: require_guest_success(
            GOOD.replace(b"code=0 signal=0", b"code=1 signal=0"),
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "panic-output",
        lambda: require_guest_success(
            GOOD + b"PANIC kernel fault\n",
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "unexpected-qemu-error",
        lambda: require_guest_success(
            GOOD + b"qemu-system-aarch64: Could not open drive image\n",
            program="finaltests",
            family="abi",
            required_cases=("abi-layout",),
        ),
    )
    must_reject(
        "timeout",
        lambda: require_process_result(returncode=None, timed_out=True),
    )
    must_reject(
        "abnormal-process-exit",
        lambda: require_process_result(returncode=139, timed_out=False),
    )
    abnormal = subprocess.run([sys.executable, "-c", "raise SystemExit(7)"])
    must_reject(
        "observed-nonzero-host-exit",
        lambda: require_process_result(returncode=abnormal.returncode,
                                       timed_out=False),
    )
    try:
        subprocess.run([sys.executable, "-c", "import time; time.sleep(2)"],
                       timeout=0.05, check=True)
    except subprocess.TimeoutExpired:
        print("HARNESS_NEGATIVE id=observed-host-timeout result=REJECTED")
    else:
        raise SystemExit("harness timeout negative did not time out")
    with tempfile.TemporaryDirectory() as tmp:
        base, guest, alias = (Path(tmp) / name for name in ("base", "guest", "alias"))
        base.write_bytes(b"unchanged")
        guest.write_bytes(base.read_bytes())
        original = image_digest(base)
        verify_private_image(base, guest, original)
        must_reject("base-as-copy", lambda: verify_private_image(base, base, original))
        alias.hardlink_to(guest)
        must_reject("shared-copy", lambda: verify_private_image(base, guest, original))
        alias.unlink()
        guest.write_bytes(b"guest state")
        must_reject("dirty-independent-copy",
                    lambda: verify_private_image(base, guest, original))
        prior = image_digest(guest)
        verify_private_image(base, guest, prior)
        guest.write_bytes(base.read_bytes())
        must_reject("reset-persistent-copy",
                    lambda: verify_private_image(base, guest, prior))
    root = Path(__file__).resolve().parents[2]
    registry = json.loads((root / "docs/tools/final-test-cases.json").read_text())
    qtests_tree = ast.parse((root / "docs/tools/qtests.py").read_text())
    qtest_families = next(
        ast.literal_eval(node.value)
        for node in qtests_tree.body
        if isinstance(node, ast.Assign)
        and any(isinstance(target, ast.Name) and target.id == "FAMILIES"
                for target in node.targets)
    )
    guest_families = {}
    for source_path in ("src/user/finaltests/main.c", "src/user/fdtest/main.c",
                        "src/user/oomtest/main.c"):
        guest_source = (root / source_path).read_text()
        for case_id, family in re.findall(
            r'\{"([a-z0-9-]+)", "([a-z]+)", [a-z_]+\}', guest_source
        ):
            guest_families.setdefault(family, []).append(case_id)
    guest_families = {family: sorted(cases) for family, cases in guest_families.items()}
    registry_families = {
        family: sorted(cases)
        for family, cases in registry["families"].items()
    }
    disabled_families = set(registry.get("disabled_families", []))
    if disabled_families & set(qtest_families):
        raise SystemExit("QEMU driver includes a user-disabled family")
    if registry_families != {
        family: cases for family, cases in guest_families.items()
        if family not in disabled_families
    }:
        raise SystemExit("guest case registry does not match finaltests source")
    active_guest_families = {
        family: cases for family, cases in guest_families.items()
        if family not in disabled_families
    }
    if {family: sorted(cases) for family, cases in qtest_families.items()} != active_guest_families:
        raise SystemExit("QEMU driver case requirements do not match guest cases")
    qtests_source = (root / "docs/tools/qtests.py").read_text()
    for program, markers in registry["course_markers"].items():
        for marker in markers:
            if marker not in qtests_source:
                raise SystemExit(
                    f"qtests.py does not require a registered {program} marker"
                )
    print("HARNESS_REGISTRY id=guest-qtests-registry result=MATCH")
    print("QTEST_HARNESS_SELFTEST: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
