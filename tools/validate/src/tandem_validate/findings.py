"""Findings: what the validator reports."""

from __future__ import annotations

from dataclasses import dataclass, field

ERROR = "error"
WARNING = "warning"


@dataclass(frozen=True)
class Finding:
    severity: str
    code: str
    file: str
    location: str
    message: str
    line: int | None = None
    column: int | None = None
    # 1-based wording matching the engine's errors, filled in after validation.
    where: str = ""

    def as_dict(self) -> dict[str, object]:
        return {
            "severity": self.severity,
            "code": self.code,
            "file": self.file,
            "location": self.location,
            "where": self.where or self.location,
            "line": self.line,
            "column": self.column,
            "message": self.message,
        }


@dataclass
class Sink:
    """Collects findings for one validation run."""

    findings: list[Finding] = field(default_factory=list)

    def error(
        self,
        file: str,
        code: str,
        location: str,
        message: str,
        line: int | None = None,
        column: int | None = None,
    ) -> None:
        self.findings.append(Finding(ERROR, code, file, location, message, line, column))

    def warn(self, file: str, code: str, location: str, message: str) -> None:
        self.findings.append(Finding(WARNING, code, file, location, message))
