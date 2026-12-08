# /// script
# requires-python = ">=3.11"
# dependencies = [
#   "pypandoc-binary==1.17",
#   "shibuya==2026.1.9",
#   "sphinx==8.2.3",
#   "sphinx-copybutton==0.5.2",
#   "sphinx-design==0.8.0",
#   "sphinx-sitemap==2.9.1",
# ]
# ///
"""Export the Org manual and build a standalone version of the HTML site."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

import pypandoc

from check_links import check_links

DOCS = Path(__file__).resolve().parent
ROOT = DOCS.parent


def _project_version() -> str:
    meson = (ROOT / "meson.build").read_text(encoding="utf-8")
    match = re.search(r"version:\s*'([^']+)'", meson)
    return match.group(1) if match else "0.1.0"


def _build_llms_full() -> str:
    """Concatenate docs/llms.txt and every Org source page into llms-full.txt."""
    parts = [(DOCS / "llms.txt").read_text(encoding="utf-8").strip()]
    org_root = DOCS / "orgmode"
    for org in sorted(org_root.rglob("*.org")):
        rel = org.relative_to(org_root).as_posix()
        parts.append(
            f"## Source: docs/orgmode/{rel}\n\n" + org.read_text(encoding="utf-8").strip()
        )
    return "\n\n---\n\n".join(parts) + "\n"


def main() -> None:
    version = _project_version()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default=version, help="version label shown in the manual")
    parser.add_argument("--output", type=Path, required=True, help="HTML output directory")
    parser.add_argument(
        "--base-url",
        default="https://omnipotentrpc.github.io/orcac/",
        help="absolute documentation root for canonical URLs",
    )
    args = parser.parse_args()
    head = subprocess.run(
        ["git", "-C", str(ROOT), "rev-parse", "HEAD"],
        text=True,
        capture_output=True,
    )
    env = {**os.environ, "ORCAC_DOC_REF": head.stdout.strip() or f"v{version}"}
    with tempfile.TemporaryDirectory(prefix="orcac-docs-") as tmp:
        source = Path(tmp) / "source"
        source.mkdir()
        org_root = DOCS / "orgmode"
        for org in sorted(org_root.rglob("*.org")):
            rel = org.relative_to(org_root)
            dst = (source / rel).with_suffix(".rst")
            dst.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(
                [
                    pypandoc.get_pandoc_path(),
                    "--from=org",
                    "--to=rst",
                    "--standalone",
                    "--wrap=none",
                    "--lua-filter",
                    DOCS / "links.lua",
                    "--output",
                    dst,
                    org,
                ],
                env=env,
                check=True,
            )
        out_dir = args.output.resolve()
        subprocess.run(
            [
                sys.executable,
                "-m",
                "sphinx",
                "-W",
                "--keep-going",
                "-b",
                "html",
                "-c",
                DOCS,
                "-d",
                Path(tmp) / "doctrees",
                "-D",
                f"version={args.version}",
                "-D",
                f"release={args.version}",
                "-D",
                f"html_title=orcac {args.version}",
                "-D",
                f"html_baseurl={args.base_url.rstrip('/')}/",
                source,
                out_dir,
            ],
            check=True,
        )
        (out_dir / "llms-full.txt").write_text(_build_llms_full(), encoding="utf-8")
        check_links(out_dir)


if __name__ == "__main__":
    main()
