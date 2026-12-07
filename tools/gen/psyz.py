#!/usr/bin/env python3

from __future__ import annotations

import re
import sys
from pathlib import Path


def sources(cmake: Path) -> list[str]:
    block = re.search(r"set\(PSYZ_SOURCES\s*(.*?)\n\)", cmake.read_text(), re.S)
    if not block:
        sys.exit(f"psyz: no PSYZ_SOURCES block in {cmake}")
    return block[1].split()


if __name__ == "__main__":
    print("\n".join(sources(Path(sys.argv[2]))))
