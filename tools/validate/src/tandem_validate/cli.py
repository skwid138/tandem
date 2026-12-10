"""Command line: tandem-validate <adventure-dir>."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from . import report
from .validator import validate

EXIT_VALID = 0
EXIT_INVALID = 1
EXIT_USAGE = 2
EXIT_IO = 5

_EPILOG = """\
exit codes:
  0  valid (warnings are allowed)
  1  content invalid: at least one error
  2  usage error
  5  I/O failure (directory or file cannot be read)

Structural validation only. It is not playtesting: the engine's walkthrough runner
tests progression, and people test whether the adventure is fun.
"""


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="tandem-validate",
        description="Check a tandem-adventure content directory for mistakes.",
        epilog=_EPILOG,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("adventure", metavar="ADVENTURE_DIR", help="directory with adventure.toml")
    parser.add_argument(
        "--format",
        choices=("json", "text"),
        default="json",
        help="output format on stdout (default: json)",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    root = Path(args.adventure)
    if not root.is_dir():
        print(f"tandem-validate: not a directory: {root}", file=sys.stderr)
        return EXIT_IO
    try:
        findings = validate(root)
    except OSError as exc:
        print(
            f"tandem-validate: cannot read {exc.filename or root}: {exc.strerror}", file=sys.stderr
        )
        return EXIT_IO

    render = report.render_json if args.format == "json" else report.render_text
    sys.stdout.write(render(str(root), findings))
    errors, _ = report.counts(findings)
    return EXIT_INVALID if errors else EXIT_VALID


if __name__ == "__main__":
    sys.exit(main())
