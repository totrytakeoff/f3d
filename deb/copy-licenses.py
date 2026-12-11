"""Copy license notices for Conda packages whose files were bundled."""

import json
import shutil
import sys
from pathlib import Path

sdk, prefix, destination = (Path(argument) for argument in sys.argv[1:])
for metadata in (sdk / "conda-meta").glob("*.json"):
    package = json.loads(metadata.read_text())
    bundled = any(
        (prefix / filename).is_file()
        for filename in package["files"]
        if filename.startswith(("bin/", "lib/")) and not filename.startswith("lib/cmake/")
    )
    if bundled:
        source = sdk / "licenses" / metadata.stem
        if not source.is_dir():
            source = Path(package["extracted_package_dir"]) / "info" / "licenses"
        if source.is_dir():
            shutil.copytree(source, destination / package["name"], dirs_exist_ok=True)
