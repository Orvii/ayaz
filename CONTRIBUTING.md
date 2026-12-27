# Contributing to Ayaz

Follow the [Orvii contribution guide](https://github.com/Orvii/.github/blob/main/CONTRIBUTING.md)
for shared evidence, review, and optimization rules. This page adds the
checks specific to Ayaz. Read [AGENTS.md](AGENTS.md) for the complete repository
contribution and agent workflow.

- **Report a bug:** Search [existing issues](https://github.com/Orvii/ayaz/issues)
  first. Include the Ayaz commit or version, installation method, distribution,
  graphics backend and driver, and the shortest steps to reproduce. Share only
  relevant log excerpts and remove credentials and personal data.
- **Open a pull request:** Write pull requests and contributor-facing docs in
  English. Branch from the latest `main` and target `main` in your pull request.
- **Update the changelog:** Every pull request must add an entry under
  `Unreleased` in [CHANGELOG.md](CHANGELOG.md), including internal changes,
  tests, tooling, and documentation. Describe the actual impact in plain English.
- **Test a change:** Use the [shared CI entry point](docs/ci-testing.md).
  Run the `contracts` suite for repository contracts and the `native` suite for
  C++ changes. Check both VR configurations if your change affects both. Note
  which checks ran, which did not, and why. A software-rendered test does not
  verify gameplay, input latency, or GPU performance.
- **Measure a performance claim:** Follow the [benchmarking guide](docs/BENCHMARKING.md)
  and [in-game measurement guide](docs/AYAZ_OLCUM.md). Compare baseline and
  candidate on the same hardware, with the same Roblox build, scene, quality,
  and frame cap. Report what changed and the limits of the comparison.
- **Before releasing:** Inspect the built artifact for the project’s Apache
  [`LICENSE`](LICENSE), applicable third-party license and notice files, and
  upstream credits. Preserve upstream notices and mark modified upstream files.
  Verify the bundle, checksum, and any advertised signature against the
  [release workflow](.github/workflows/release.yml).
