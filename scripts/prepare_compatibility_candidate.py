#!/usr/bin/env python3
# Copyright 2026 Ayaz Project Authors
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0

"""Prepare a compatibility profile for a new Roblox build, without running it.

Starts from the newest supported x86_64 entry of the catalog, downloads that
build and the candidate, checks the candidate's signatures and derives its
addresses. A second, independent solver has to agree on every one of them.

The result is an "experimental" entry that is not allowed by default. Marking
it "supported" stays a human decision, after native CI and a real game.

Needs Python's `capstone`, plus `apksigner` and `aapt` from the Android
build-tools (on PATH, or below ANDROID_HOME).

Exit status: 0 candidate written, 1 failed, 3 no newer build.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from typing import Any
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MIRROR = "Roblox-DeployHistory-Updates/android-runner"
PACKAGE = "com.roblox.client"
ARCHITECTURE = "x86_64"
LIBRARY = f"lib/{ARCHITECTURE}/libroblox.so"
MAX_APK_BYTES = 512 * 1024 * 1024
MAX_LIBRARY_BYTES = 512 * 1024 * 1024
MAX_JSON_BYTES = 4 * 1024 * 1024
CHUNK_BYTES = 1024 * 1024
# A policy choice in the catalog, not an address: the derivers neither read nor
# write it, so it is carried over from the reference.
POLICY_FIELD = "host_allocator_bridges_supported"


class CandidateError(RuntimeError):
    """Raised when no trustworthy candidate can be prepared."""


def _load_sibling(name: str) -> Any:
    if name in sys.modules:
        return sys.modules[name]
    path = Path(__file__).resolve().with_name(f"{name}.py")
    specification = importlib.util.spec_from_file_location(name, path)
    if specification is None or specification.loader is None:
        raise CandidateError(f"cannot load {path.name}")
    module = importlib.util.module_from_spec(specification)
    sys.modules[name] = module
    specification.loader.exec_module(module)
    return module


def newest_mirrored(releases: Any) -> int:
    """The highest version code among the mirror's releases."""
    codes = [
        int(release["tag_name"])
        for release in releases
        if isinstance(release, dict)
        and not release.get("draft")
        and re.fullmatch(r"[1-9][0-9]{0,9}", str(release.get("tag_name")))
    ]
    if not codes:
        raise CandidateError("the mirror lists no Roblox build")
    return max(codes)


def reference_sidecar(entry: dict[str, Any]) -> dict[str, Any]:
    """The deriver's reference input, rebuilt from one catalog entry."""
    reference = entry.get("host_abi_reference")
    profile = entry.get("host_abi_profile")
    if not isinstance(reference, dict) or not isinstance(profile, dict):
        raise CandidateError(
            f"Roblox {entry.get('version_code')} has no derivation reference")
    payload_id = f"{entry['version_code']}-{entry['elf_build_id']}"
    return {
        **reference,
        "schema_version": 1,
        "elf_build_id": entry["elf_build_id"],
        "payload_id": payload_id,
        "payload_path": f"payloads/{payload_id}",
        "profile": {k: v for k, v in profile.items() if k != POLICY_FIELD},
    }


def candidate_entry(
    reference: dict[str, Any],
    identity: dict[str, Any],
    derived: dict[str, Any],
    archives: list[dict[str, Any]],
) -> dict[str, Any]:
    """A catalog entry that nothing runs until a maintainer promotes it."""
    profile = dict(derived["profile"])
    if POLICY_FIELD in reference["host_abi_profile"]:
        profile[POLICY_FIELD] = reference["host_abi_profile"][POLICY_FIELD]
    return {
        "version_name": identity["version_name"],
        "version_code": identity["version_code"],
        "abi": ARCHITECTURE,
        "elf_build_id": identity["elf_build_id"],
        "signing_certificates_sha256": identity["certificates"],
        "status": "experimental",
        "default_allowed": False,
        "allow_legacy_binary_patches": False,
        "allow_host_abi_bridges": True,
        "allow_host_constructor_replay": True,
        **derived["runtime"],
        "host_abi_profile": profile,
        "host_abi_reference": {
            "payload_sha256": identity["payload_sha256"],
            "reference": {
                "elf_build_id": reference["elf_build_id"],
                "payload_sha256":
                    reference["host_abi_reference"]["payload_sha256"],
            },
            "derivation_anchors": derived["derivation_anchors"],
        },
        "archives": archives,
        "reason": (
            f"Derived from {reference['version_name']} by static analysis. "
            "Not yet run: needs native CI and a real game before it is "
            "supported."
        ),
    }


def signer_digests(output: str) -> set[str]:
    """Certificate digests in apksigner's report, without the Source Stamp."""
    return {
        match.group(1)
        for line in output.splitlines()
        if not line.startswith("Source Stamp")
        and (match := re.search(
            r"certificate SHA-256 digest: ([0-9a-f]{64})$", line))
    }


def package_identity(badging: str) -> tuple[str, int, str]:
    """Package, version code and (for a base APK) version name from aapt."""
    first = badging.splitlines()[0] if badging else ""
    fields = dict(re.findall(r"(\w+)='([^']*)'", first))
    if not first.startswith("package:") or not fields.get(
            "versionCode", "").isdigit():
        raise CandidateError("aapt reported no package identity")
    return (fields.get("name", ""), int(fields["versionCode"]),
            fields.get("versionName", ""))


def _tool(name: str) -> str:
    found = shutil.which(name)
    if found is not None:
        return found
    for variable in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        if home := os.environ.get(variable):
            tools = [path for path in Path(home).glob(f"build-tools/*/{name}")
                     if re.fullmatch(r"[0-9.]+", path.parent.name)]
            if tools:
                return str(max(tools, key=lambda path: tuple(
                    int(part) for part in path.parent.name.split(".") if part)))
    raise CandidateError(f"{name} is not installed")


def _run(*command: str) -> str:
    completed = subprocess.run(
        command, capture_output=True, text=True, timeout=180, check=False)
    if completed.returncode != 0:
        raise CandidateError(
            f"{Path(command[0]).name} failed: {completed.stderr.strip()[:500]}")
    return completed.stdout


def _open(url: str, headers: dict[str, str] | None = None) -> Any:
    if not url.startswith("https://"):
        raise CandidateError(f"refusing a download that is not HTTPS: {url}")
    return urllib.request.urlopen(
        urllib.request.Request(url, headers=headers or {}), timeout=60)


def _mirror_releases() -> Any:
    headers = {"Accept": "application/vnd.github+json"}
    if token := os.environ.get("GITHUB_TOKEN"):
        headers["Authorization"] = f"Bearer {token}"
    url = f"https://api.github.com/repos/{MIRROR}/releases?per_page=30"
    with _open(url, headers) as response:
        return json.loads(response.read(MAX_JSON_BYTES))


def _sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def _download(archive: dict[str, Any], directory: Path) -> Path:
    """Downloads one archive; a known digest has to match."""
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / archive["filename"]
    expected = archive.get("sha256")
    if expected and path.is_file() and _sha256(path) == expected:
        return path
    partial = path.with_suffix(".partial")
    size = 0
    with _open(archive["url"]) as response, partial.open("wb") as output:
        while chunk := response.read(CHUNK_BYTES):
            size += len(chunk)
            if size > MAX_APK_BYTES:
                raise CandidateError(f"{path.name} exceeds its size limit")
            output.write(chunk)
    if expected and _sha256(partial) != expected:
        raise CandidateError(f"{path.name} does not match its catalog digest")
    partial.replace(path)
    return path


def _extract_library(apk: Path, directory: Path) -> Path:
    path = directory / "libroblox.so"
    try:
        with zipfile.ZipFile(apk) as archive:
            if archive.getinfo(LIBRARY).file_size > MAX_LIBRARY_BYTES:
                raise CandidateError("libroblox.so exceeds its size limit")
            with archive.open(LIBRARY) as source, path.open("wb") as output:
                shutil.copyfileobj(source, output, CHUNK_BYTES)
    except (KeyError, zipfile.BadZipFile) as error:
        raise CandidateError(f"{apk.name} has no usable {LIBRARY}") from error
    return path


def _candidate_archives(code: int) -> list[dict[str, Any]]:
    base = f"https://github.com/{MIRROR}/releases/download/{code}/{PACKAGE}"
    return [
        {"filename": "base.apk", "url": f"{base}-{code}.apk"},
        {"filename": f"split_config.{ARCHITECTURE}.apk",
         "url": f"{base}-config.{ARCHITECTURE}-{code}.apk"},
    ]


def _check_apks(apks: list[Path], code: int, trusted: set[str]
                ) -> tuple[str, list[str]]:
    """Checks both APKs and returns the version name and certificates."""
    apksigner, aapt = _tool("apksigner"), _tool("aapt")
    certificates: list[set[str]] = []
    names = []
    for apk in apks:
        signers = signer_digests(
            _run(apksigner, "verify", "--print-certs", str(apk)))
        if not signers or not signers <= trusted:
            raise CandidateError(f"{apk.name} is not signed by Roblox")
        package, found, name = package_identity(
            _run(aapt, "dump", "badging", str(apk)))
        if (package, found) != (PACKAGE, code):
            raise CandidateError(f"{apk.name} is {package} {found}, not {code}")
        certificates.append(signers)
        names.append(name)
    if certificates[0] != certificates[1]:
        raise CandidateError("the APKs are signed by different certificates")
    if not names[0]:
        raise CandidateError("base.apk has no version name")
    return names[0], sorted(certificates[0])


def _index(library: Path, cache: Path) -> None:
    """Writes one library's function index to the cache."""
    solver = _load_sibling("roblox_abi_check").SOLVER
    with solver.DERIVER.ElfImage(library) as image:
        solver.FunctionIndex(image, cache)


def _index_both(libraries: tuple[Path, Path], cache: Path) -> None:
    # Indexing is most of the solver's time and each library is independent.
    with concurrent.futures.ProcessPoolExecutor(max_workers=2) as pool:
        for job in [pool.submit(_index, path, cache) for path in libraries]:
            job.result()


def _derive(reference: Path, candidate: Path, sidecar: Path, catalog: Path,
            cache: Path, cross_check: bool) -> tuple[dict[str, Any], str, str]:
    """Returns the derived addresses, the Build ID and the payload digest."""
    check = _load_sibling("roblox_abi_check")
    deriver, solver_module = check.DERIVER, check.SOLVER
    try:
        validated = deriver.validated_sidecar(sidecar)
        with deriver.ElfImage(reference) as old, \
                deriver.ElfImage(candidate) as new:
            profile, anchors = deriver.derive_profile(old, new, validated)
            derived = {
                "profile": profile,
                "derivation_anchors": anchors,
                "runtime": deriver.derive_runtime_compatibility(
                    old, new, [catalog]),
            }
            if cross_check:
                print("Deriver finished; running the independent solver.",
                      flush=True)
                solver_module.check_inputs(old, new, validated)
                _index_both((reference, candidate), cache)
                solver = solver_module.Solver(old, new, cache)
                profile, anchors = solver.derive_profile(validated)
                source = deriver.load_reference_runtime_profile(
                    [catalog], old.build_id)
                solved = {
                    "profile": profile,
                    "derivation_anchors": anchors,
                    "runtime": solver.derive_runtime_compatibility(
                        check._solver_runtime_source(source)),
                }
                if differences := check.compare_results(derived, solved):
                    raise CandidateError(
                        "deriver and solver disagree:\n" +
                        "\n".join(differences))
            return derived, new.build_id, new.sha256
    except deriver.AnalyzerError as error:
        raise CandidateError(f"address derivation failed: {error}") from error


def _write_json(path: Path, document: Any) -> None:
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")


def prepare(arguments: argparse.Namespace) -> int:
    drift = _load_sibling("check_payload_source_drift")
    try:
        catalog = drift._load(arguments.catalog)
        reference = drift.preferred_profile(catalog)
    except drift.DriftError as error:
        raise CandidateError(str(error)) from error
    sidecar = reference_sidecar(reference)
    code = arguments.version_code or newest_mirrored(_mirror_releases())
    if code <= reference["version_code"]:
        print(f"No newer build: the mirror has {code}, the catalog supports "
              f"{reference['version_code']}.")
        return 3

    print(f"Preparing Roblox {code} from {reference['version_code']}.",
          flush=True)
    work = arguments.work_dir.resolve()
    old, new = work / str(reference["version_code"]), work / str(code)
    split = f"split_config.{ARCHITECTURE}.apk"
    old_split = next((archive for archive in reference.get("archives", [])
                      if archive["filename"] == split), None)
    if old_split is None or not old_split.get("sha256"):
        raise CandidateError("the reference build has no pinned archive")
    old_library = _extract_library(_download(old_split, old), old)
    if _sha256(old_library) != sidecar["payload_sha256"]:
        raise CandidateError("the reference library does not match the catalog")

    archives = _candidate_archives(code)
    apks = [_download(archive, new) for archive in archives]
    trust = drift._load(arguments.signing_trust)
    name, certificates = _check_apks(apks, code, set(trust["trusted_sha256"]))
    archives = [
        {**archive, "sha256": _sha256(apk), "size": apk.stat().st_size}
        for archive, apk in zip(archives, apks)
    ]
    library = _extract_library(apks[1], new)
    sidecar_path = old / "reference.json"
    _write_json(sidecar_path, sidecar)
    derived, build_id, digest = _derive(
        old_library, library, sidecar_path, arguments.catalog, work / "index",
        not arguments.skip_cross_check)
    entry = candidate_entry(reference, {
        "version_name": name, "version_code": code, "elf_build_id": build_id,
        "payload_sha256": digest, "certificates": certificates,
    }, derived, archives)
    arguments.output.parent.mkdir(parents=True, exist_ok=True)
    _write_json(arguments.output, {"schema_version": 1, "profiles": [entry]})
    checked = ("The independent solver agrees on every address."
               if not arguments.skip_cross_check
               else "The independent solver was NOT run.")
    print(f"Roblox {name} ({code}): experimental candidate written to "
          f"{arguments.output}. {checked}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--catalog", type=Path,
                        default=ROOT / "config/roblox_compatibility.json")
    parser.add_argument("--signing-trust", type=Path,
                        default=ROOT / "config/roblox_signing_certificates.json")
    parser.add_argument("--version-code", type=int,
                        help="candidate build (default: newest on the mirror)")
    parser.add_argument("--work-dir", type=Path, required=True,
                        help="keeps the downloads and function indexes")
    parser.add_argument("--output", type=Path, required=True,
                        help="catalog file to write the candidate to")
    parser.add_argument("--skip-cross-check", action="store_true",
                        help="do not run the slower independent solver")
    arguments = parser.parse_args(argv)
    try:
        return prepare(arguments)
    except (CandidateError, OSError, ValueError, KeyError,
            subprocess.TimeoutExpired) as error:
        print(f"compatibility candidate: {type(error).__name__}: {error}",
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
