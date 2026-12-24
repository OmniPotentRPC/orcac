# Changelog

All notable user-facing changes to this project are documented in this file.
This project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

<!-- towncrier release notes start -->

## [0.1.2](https://github.com/OmniPotentRPC/orcac/tree/v0.1.2) - 2026-12-24

### Added

- `CITATION.cff`, `codemeta.json` and `.zenodo.json` carry the citation
  metadata, and `SECURITY.md` says where to report a vulnerability and what a
  configuration can do.

### Fixed

- `orca` starts with default SIGCHLD, SIGPIPE and SIGTERM and an empty signal
  mask. A host that ignored SIGCHLD made ORCA lose the exit status of its own
  modules, and a host that ignored or blocked SIGTERM made a timeout wait for
  SIGKILL.
- Helpers that `orca` leaves behind get SIGKILL when the run ends, and a helper
  that nobody reaps no longer turns a finished run into a failure.
- The timeout covers the time before `orca` starts, and a program that cannot be
  started is reported with the reason.
- In a host that ignores SIGCHLD the exit status of `orca` is lost. The files of
  the run decide then, and an error says that the status was not observed.
- The `.engrad` parser refuses hexadecimal numbers, numbers that underflow to
  zero, tokens that are too long, and atomic numbers outside 1..118.
- `moinp` is refused when it holds quotes, backslashes or control characters,
  which would end the quoted path in the ORCA input.
- Text fields that hold a NUL are refused instead of cut there. The basis
  `planewave` is refused in any case, and so is a negative spin multiplicity.
- A file that exists but cannot be read is reported with the reason, not as
  missing.
- `orcac_session_reset` and `orcac_session_set_charge_multiplicity` clear the last
  error when they succeed.
- The generated Cap'n Proto readers return a `Bool` whose default is true as the
  message holds it. A field such as `PotentialResult.forcesValid` always read as
  true.
- Error texts of system calls are safe while sessions run in parallel threads,
  and sizes that would overflow are refused.

### Developer

- CI refuses files of 1 MB or more anywhere in the history.
- `scripts/set_version.py` writes a version and its date into every file that
  repeats them, and `cog.toml` calls it.

## [0.1.1](https://github.com/OmniPotentRPC/orcac/tree/v0.1.1) - 2026-12-17

### Changed

- The bundled potential schema pin is the rgconf v0.4.0 archive.
  `potential.capnp` and `common.capnp` match that pin, and the install
  contract checks the new schema directory name.

## [0.1.0](https://github.com/OmniPotentRPC/orcac/tree/v0.1.0) - 2026-12-08

### Added

- First release of `liborcac`, the ORCA engine shim for rgpot: an ORCA 6.1 (and
  5.0.4) EnGrad single point through a child process with a timeout and
  process-group cleanup, configured by `ORCAParams`, `PotentialConfig.orca` or
  `PotentialSpec.orca` from the rgconf schema, with coordinates written so they
  read back exactly, orbital reuse between steps, Capabilities reporting, and
  `orcac.pc`.

### Fixed

- A comment in a verbatim `keywords` block that reads like an SCF failure, such
  as `# SCF NOT CONVERGED`, no longer fails a converged step. The detection of
  SCF failures skips ORCA's echo of the input, from `INPUT FILE` to
  `****END OF INPUT****` and every `|  n>` line.

### Developer

- CI builds and tests on every push and pull request, and runs the suite under
  the address and undefined-behaviour sanitizers with gcc and clang. Every lane
  generates a comma-decimal locale and sets `ORCAC_REQUIRE_COMMA_LOCALE=1`.
