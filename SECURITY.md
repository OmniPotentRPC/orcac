# Security Policy

## Supported versions

| Version | Supported |
| ------- | --------- |
| Newest `vX.Y.Z` tag on `main` | Yes |
| Older versions | No; please upgrade to the newest tag |

## Reporting a vulnerability

Please do not open a public GitHub issue for a vulnerability that has no fix.

1. Email the maintainer, Rohit Goswami, at rgoswami@ieee.org, or
2. use GitHub's private vulnerability reporting if it is enabled for this
   repository.

Include the affected tag or commit, the platform, the ORCA version, and a
small reproducer.

## Security boundary

`orcac` starts the program that `executable` names (or `RGPOT_ORCA`, `ORCA`,
`ORCA_EXE`, or `orca` on `PATH`) with the rights of the calling process, and
passes `method`, `basis` and `keywords` on to ORCA, whose input blocks can name
files and further programs. A configuration from an untrusted source is
therefore as dangerous as an untrusted script.
