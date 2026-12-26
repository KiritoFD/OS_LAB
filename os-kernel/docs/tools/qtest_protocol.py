#!/usr/bin/env python3
"""Pure transcript checks shared by QEMU tests and harness self-tests."""

from __future__ import annotations

import hashlib
from pathlib import Path
import re


FATAL_PATTERNS = (
    re.compile(rb"^exec \S+ failed$"),
    re.compile(rb"\bPANIC\b", re.IGNORECASE),
    re.compile(rb"\bASSERT(?:ION)?\b", re.IGNORECASE),
    re.compile(rb"\bPROC CORRUPTION\b", re.IGNORECASE),
    re.compile(rb"\bQEMU(?:_STDERR)?:\s*(?:fatal|error)\b", re.IGNORECASE),
    re.compile(
        rb"\bqemu-system[^:\r\n]*:\s*(?:error|fatal|failed|cannot|could not|invalid)",
        re.IGNORECASE,
    ),
    re.compile(rb"\b(?:kernel )?fatal\b", re.IGNORECASE),
)
GUEST_STATUS = re.compile(
    rb"^GUEST_EXIT_STATUS\s+program=(\S+)\s+family=(\S+)\s+"
    rb"code=(-?\d+)\s+signal=(\d+)\s*$"
)
GUEST_CASE = re.compile(
    rb"^GUEST_CASE\s+id=(\S+)\s+result=(PASS|FAIL)"
    rb"(?:\s+errno=(-?\d+))?.*$"
)
GUEST_FAMILY = re.compile(
    rb"^GUEST_FAMILY\s+family=(\S+)\s+cases=(\d+)\s+failures=(\d+)\s*$"
)


class ProtocolError(RuntimeError):
    """The guest transcript does not prove the requested result."""


def image_digest(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_private_image(base: Path, image: Path, expected: str) -> str:
    if image.samefile(base) or image.is_symlink() or image.stat().st_nlink != 1:
        raise ProtocolError("guest image must be a private copy")
    actual = image_digest(image)
    if actual != expected:
        raise ProtocolError("guest image does not match expected starting state")
    return actual


def normalized_lines(data: bytes | str) -> list[bytes]:
    if isinstance(data, str):
        data = data.encode()
    return [line.strip() for line in data.replace(b"\r", b"").split(b"\n")]


def fatal_lines(data: bytes | str) -> list[bytes]:
    return [
        line
        for line in normalized_lines(data)
        if line and any(pattern.search(line) for pattern in FATAL_PATTERNS)
    ]


def require_safe_transcript(data: bytes | str) -> None:
    bad = fatal_lines(data)
    if bad:
        raise ProtocolError("fatal output: " + bad[0].decode(errors="replace"))


def guest_statuses(data: bytes | str) -> list[tuple[str, str, int, int]]:
    statuses = []
    for line in normalized_lines(data):
        match = GUEST_STATUS.match(line)
        if match:
            statuses.append(
                (
                    match.group(1).decode(),
                    match.group(2).decode(),
                    int(match.group(3)),
                    int(match.group(4)),
                )
            )
    return statuses


def guest_families(data: bytes | str) -> list[tuple[str, int, int]]:
    families = []
    for line in normalized_lines(data):
        match = GUEST_FAMILY.match(line)
        if match:
            families.append(
                (match.group(1).decode(), int(match.group(2)), int(match.group(3)))
            )
    return families


def require_guest_success(
    data: bytes | str,
    *,
    program: str,
    family: str,
    required_cases: tuple[str, ...] = (),
) -> None:
    """Require both guest case output and the wait-observed child status."""

    require_safe_transcript(data)
    lines = normalized_lines(data)
    missing = []
    for case in required_cases:
        matches = [
            match.group(2).decode()
            for line in lines
            if (match := GUEST_CASE.match(line)) is not None
            and match.group(1).decode() == case
        ]
        if len(matches) != 1 or matches[0] != "PASS":
            missing.append(case)
    if missing:
        raise ProtocolError("missing or failed guest cases: " + ",".join(missing))
    require_guest_status(data, program=program, family=family)

    family_records = [record for record in guest_families(data) if record[0] == family]
    if (not family_records or
            family_records[-1][1] != len(required_cases) or
            family_records[-1][2] != 0):
        raise ProtocolError(f"missing or failed family summary for {family}")


def require_guest_status(data: bytes | str, *, program: str, family: str) -> None:
    require_safe_transcript(data)
    statuses = [
        status
        for status in guest_statuses(data)
        if status[0] == program and status[1] == family
    ]
    if not statuses:
        raise ProtocolError(
            f"missing wait-observed status for program={program} family={family}"
        )
    if statuses[-1][2:] != (0, 0):
        raise ProtocolError(
            f"guest exited unsuccessfully: code={statuses[-1][2]} "
            f"signal={statuses[-1][3]}"
        )


def require_process_result(*, returncode: int | None, timed_out: bool) -> None:
    if timed_out:
        raise ProtocolError("process timed out")
    if returncode is None:
        raise ProtocolError("process has no exit status")
    if returncode != 0:
        raise ProtocolError(f"process exited with status {returncode}")
