#!/usr/bin/env python3
"""Refuses to upload the test build: env:cardputer-test's upload_command.

PlatformIO's own upload (`pio run -t upload`) looks for a serial port by
itself and writes to whatever device it finds. The test build is written
only with the owner's approval, to a designated lab device, through the
hardware runbook's gated write (docs/research/test-build.md, "First hardware
run"). This writes nothing and exits 1.

It covers upload, uploadfs and uploadfsota only. `pio debug` writes through
the debug server instead; the env's debug_load_cmds makes it load nothing (a
`load` typed in gdb still would). `pio run -t erase` (esptool's erase_flash on
whatever port it finds) and `-t monitor` are not refused by any env: never run
them with a device attached unless that is the intended operation.
"""

import sys


def main(argv):
    if any(a in ("-h", "--help") for a in argv):
        print(__doc__.strip())
        return 0
    sys.stderr.write(
        "refuse_upload: env:cardputer-test is never uploaded by PlatformIO. It is a test build, "
        "never for players' devices; the owner writes it to a lab device through the "
        "hardware runbook's gated write (docs/research/test-build.md). Nothing was written.\n"
    )
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
