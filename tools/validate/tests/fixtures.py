"""Synthetic adventures for tests. Each test starts from a clean baseline and breaks one thing."""

from __future__ import annotations

from pathlib import Path

from tandem_validate.findings import Finding
from tandem_validate.validator import validate

ADVENTURE = """\
format = 1
id = "demo"
title = "Demo"

[[roles]]
id = "alpha"
name = "Alpha"
description = "First role."
start = "hall"
file = "alpha.toml"

[[roles]]
id = "beta"
name = "Beta"
description = "Second role."
start = "lab"
file = "beta.toml"
"""

ALPHA = """\
[items.key]
name = "Small key"
description = "Opens the exit."

[scenes.hall]
title = "Hall"
text = "A door with a two digit lock."

[[scenes.hall.details]]
show_if = ["opened"]
text = "The lock hangs open."

[[scenes.hall.actions]]
label = "Try the lock"
show_if = ["!opened"]
prompt = "Enter two digits."
answers = ["42"]
max_length = 2
clue = "beta:lab"
text = "Click."
set = ["opened"]
give = ["key"]

[[scenes.hall.actions]]
label = "Leave"
show_if = ["has:key"]
goto = "outside"

[scenes.outside]
title = "Outside"
text = "Fresh air."
ending = true
"""

BETA = """\
[scenes.lab]
title = "Lab"
text = "A panel reads 4, 2."

[[scenes.lab.actions]]
label = "Press the button"
goto = "done"

[scenes.done]
title = "Done"
text = "All finished."
ending = true
"""

WALKTHROUGH = """\
[roles.alpha]
steps = [
  { choose = "Try the lock", answer = "42" },
  { choose = "Leave" },
]
end_scene = "outside"
flags = ["opened"]
items = ["key"]

[roles.beta]
steps = [
  { choose = "Press the button" },
]
end_scene = "done"
"""

BASELINE = {
    "adventure.toml": ADVENTURE,
    "alpha.toml": ALPHA,
    "beta.toml": BETA,
    "walkthrough.toml": WALKTHROUGH,
}


def build(tmp_path: Path, **edits: tuple[str, str]) -> Path:
    """Write the baseline into `tmp_path`, applying (old, new) replacements per file.

    Keyword names are file stems (`alpha`, `beta`, `adventure`, `walkthrough`).
    A new of None-like removal is expressed as an empty string.
    """
    files = dict(BASELINE)
    for stem, (old, new) in edits.items():
        name = f"{stem}.toml"
        assert old in files[name], f"fixture drift: {old!r} not in {name}"
        files[name] = files[name].replace(old, new, 1)
    for name, text in files.items():
        (tmp_path / name).write_text(text, encoding="utf-8")
    return tmp_path


def findings_for(tmp_path: Path, **edits: tuple[str, str]) -> list[Finding]:
    return validate(build(tmp_path, **edits))


def has(findings: list[Finding], severity: str, code: str, location: str | None = None) -> bool:
    return any(
        f.severity == severity and f.code == code and (location is None or f.location == location)
        for f in findings
    )
