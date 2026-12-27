# Ayaz agent guidance

## Start here

- Follow both the [Ayaz contribution guide](CONTRIBUTING.md) and the
  [Orvii contribution guide](https://github.com/Orvii/.github/blob/main/CONTRIBUTING.md).
- Confirm the repository, branch, base, working-tree status, and authorized scope
  before editing. Start new contribution branches from current `main` and target
  `main`; respect an explicitly assigned branch.
- Keep your contribution clean. Preserve pre-existing edits and untracked work;
  never reset, stash, overwrite, or stage someone else's work to clean the tree.
  Stop if overlapping edits or an unexpected branch make safe work uncertain.

## Issues and ownership

- Search [GitHub issues](https://github.com/Orvii/ayaz/issues) and open PRs for
  duplicates, existing decisions, active branches, and owners. Check Linear if
  connected; say which tracker you could not check rather than guessing.
- Read the relevant issue, comments, acceptance criteria, and linked work before
  implementing. Confirm ownership; coordinate before taking assigned work or
  duplicating another contributor's changes.
- For new work, propose the issue first: describe the problem, evidence, smallest
  reproduction, expected behavior, scope, and acceptance checks. For a bug,
  include the Ayaz version or commit, install method, distro, backend, and driver.
- Use `Refs #123` or an issue URL in the PR. Leave closing and tracker state
  changes to the owner unless explicitly authorized.
- When authorized, keep GitHub and Linear in sync: use `In Progress` for active
  work, `In Review` for reviewable changes, and `Done` only after acceptance.
  A merge alone does not satisfy outstanding hardware checks. Avoid duplicate updates.

## Implement within scope

- Keep one purpose per PR. Preserve the architecture, current dependencies,
  settings and defaults, public interfaces, native ABI, and compatibility paths
  unless changing them is explicitly in scope. Flag intentional breaks early.
- Trace affected call sites and platform or backend variants. Avoid unrelated
  refactors, blanket formatting, lockfile churn, and opportunistic fixes.
- Preserve upstream copyright, license and notice files, credits, and authorship.
  Mark modified upstream files as required. Keep upstream merge ancestry intact;
  do not flatten upstream merges or rewrite shared history to tidy a contribution.
- Inspect release artifacts for the Apache [LICENSE](LICENSE), applicable third-party
  notices and credits, bundle, checksum, and any advertised signature before release.

## Safety and privacy

- Keep credentials, authentication material, personal data, and raw traffic out
  of commits, logs, screenshots, artifacts, and reports. Share only relevant,
  redacted evidence; keep optional telemetry opt-in and local.
- Do not bundle or redistribute the proprietary Roblox client or weaken its
  integrity checks. Do not bypass Roblox platform protections or use real user
  sessions or credentials for tests; use authorized environments and fixtures.
- Preserve sandbox boundaries and least privilege. Do not broaden plugin or
  packaging permissions, disable validation, or add host access as a shortcut.
- Check Vulkan capabilities before enabling features. Preserve supported fallback
  paths and respect object lifetimes, synchronization, and resource ownership.
  Do not silence validation errors or infer driver safety from a single GPU.

## Verify changes

- Use the [shared CI entry point](docs/ci-testing.md). Run `contracts` for
  repository contracts and `native` for C++ changes; check both VR configurations
  when both are affected. Run relevant targeted checks after the final edit.
- Do not edit existing tests without explicit reviewer approval. Add focused
  regression tests as needed; do not weaken assertions, skip failures, or relax
  acceptance criteria to make a change pass.
- Record the exact commands, exit status, results, environment where relevant,
  and what did not run or could not be observed. Link evidence where available.
  Cite sources fetched in the current session for claims about tools.

## Measure performance

- Follow the [benchmarking guide](docs/BENCHMARKING.md) and
  [in-game measurement guide](docs/AYAZ_OLCUM.md). Compare baseline and candidate
  on the same machine, date, runtime, and profile. Match Roblox build, scene,
  backend, driver, quality, frame cap, and other relevant settings.
- Report revisions, setup, commands, sampling, before/after results, variability,
  and trade-offs. Explain what changed and how it reduces work.
- Repeat matched trials. For gameplay, report average FPS, 1% low and P95/P99
  frame times when available. Never lower quality silently to improve results.
- State the measured floor: show the fastest observed result and evidence for
  the remaining bottleneck or limit. Call the bottleneck unverified if the
  evidence does not establish it; do not present the floor as a theoretical bound.
- Label synthetic and software-rendered checks as such. Never turn them into
  gameplay FPS, input latency, or GPU performance claims; use in-game evidence
  for in-game claims. Qualify unmatched or incomplete comparisons.

## Maintain the changelog

- Add a user-facing entry to [CHANGELOG.md](CHANGELOG.md) under `Unreleased` in
  the same PR for notable changes users will notice, including fixes, defaults,
  install or update behavior, compatibility, and verified performance changes.
- Use [Keep a Changelog](https://keepachangelog.com/en/1.1.0/) categories:
  `Added`, `Changed`, `Deprecated`, `Removed`, `Fixed`, and `Security`.
  Describe the user impact in plain English, not the implementation or commit list.
- Exempt internal-only refactors, tests, tooling, and editorial or contributor-only
  docs if they have no user-facing effect. Explain every exemption in the PR.
- Preserve released entries and links. Do not rewrite historical releases or
  backfill past changes as part of unrelated work.

## Prepare review and finish

- Write public artifacts in plain English. Use English Conventional Commits when
  authorized to commit. Keep PRs small; include scope, issues, checks, risks,
  the changelog decision, and relevant upstream attribution.
- Require one independent reviewer for substantive changes and two for critical
  architecture or security changes. Minor documentation and typo fixes may be
  self-merged by authorized maintainers; urgent exceptions require follow-up
  review. Do not treat review as a substitute for tests or release gates.
- Do not post, create or change tracker items, request reviews, commit, push,
  publish, merge, deploy, or release without task-specific authorization.
- Report `VERIFIED` when objective criteria pass with current evidence;
  `UNVERIFIED` when evidence is missing or stale; `FAILED` when a required check
  fails; `BLOCKED` when a prerequisite prevents progress; and `REVIEW_REQUIRED`
  when required independent review or human judgment is outstanding.

## Definition of done

- [ ] Confirm scope, ownership, applicable guides, and linked issues.
- [ ] Inspect the final diff for unintended edits, secrets, and generated files.
- [ ] Update affected documentation and add a changelog entry or explain the exemption.
- [ ] Rerun applicable checks and report failures, skips, evidence, and limits.
- [ ] Verify performance claims with reproducible comparisons where applicable.
- [ ] Update trackers when authorized; identify any pending review or release gates.
