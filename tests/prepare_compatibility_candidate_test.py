#!/usr/bin/env python3
# Copyright 2026 Ayaz Project Authors
# Licensed under the Apache License, Version 2.0.

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).parents[1]
SCRIPT = ROOT / "scripts/prepare_compatibility_candidate.py"
SPEC = importlib.util.spec_from_file_location(
    "prepare_compatibility_candidate", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
candidate = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = candidate
SPEC.loader.exec_module(candidate)

TRUSTED, OTHER = "a" * 64, "b" * 64


def shipped_reference() -> dict:
    catalog = json.loads(
        (ROOT / "config/roblox_compatibility.json").read_text())
    return next(entry for entry in catalog["profiles"]
                if entry["abi"] == "x86_64" and "host_abi_reference" in entry)


class CatalogTest(unittest.TestCase):
    def test_shipped_entry_is_a_valid_deriver_reference(self) -> None:
        deriver = candidate._load_sibling("roblox_abi_check").DERIVER
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "reference.json"
            path.write_text(json.dumps(
                candidate.reference_sidecar(shipped_reference())))
            deriver.validated_sidecar(path)

    def test_entry_without_a_reference_is_rejected(self) -> None:
        entry = shipped_reference()
        del entry["host_abi_reference"]
        with self.assertRaises(candidate.CandidateError):
            candidate.reference_sidecar(entry)

    def test_candidate_is_never_enabled_and_can_be_the_next_reference(
            self) -> None:
        reference = shipped_reference()
        sidecar = candidate.reference_sidecar(reference)
        entry = candidate.candidate_entry(
            reference,
            {"version_name": "9.9", "version_code": 99999,
             "elf_build_id": "c" * 40, "payload_sha256": "d" * 64,
             "certificates": [TRUSTED]},
            {"profile": sidecar["profile"],
             "derivation_anchors": sidecar["derivation_anchors"],
             "runtime": {"user_game_settings_fullscreen_setter_rva": "0x10"}},
            [])
        self.assertEqual(entry["status"], "experimental")
        self.assertIs(entry["default_allowed"], False)
        self.assertEqual(entry["host_abi_profile"],
                         reference["host_abi_profile"])
        self.assertEqual(
            entry["host_abi_reference"]["reference"]["elf_build_id"],
            reference["elf_build_id"])
        self.assertEqual(entry.keys(), reference.keys() - (
            {"fmod_output_device_bridge"}))
        candidate.reference_sidecar(entry)


class MirrorTest(unittest.TestCase):
    def test_picks_the_highest_numeric_release(self) -> None:
        self.assertEqual(candidate.newest_mirrored([
            {"tag_name": "9999"}, {"tag_name": "25104"},
            {"tag_name": "v99999"}, {"tag_name": "30000", "draft": True},
        ]), 25104)

    def test_an_empty_or_unknown_listing_is_an_error(self) -> None:
        for releases in ([], [{"tag_name": "latest"}]):
            with self.assertRaises(candidate.CandidateError):
                candidate.newest_mirrored(releases)


class ApkTest(unittest.TestCase):
    def check(self, signers: list[str], packages: list[str]):
        reports = {}
        for index, (signer, package) in enumerate(zip(signers, packages)):
            reports["verify", f"{index}.apk"] = signer
            reports["dump", f"{index}.apk"] = package

        def run(_tool: str, action: str, _option: str, apk: str) -> str:
            return reports[action, apk]

        with mock.patch.object(candidate, "_tool", side_effect=str), \
                mock.patch.object(candidate, "_run", side_effect=run):
            return candidate._check_apks(
                [Path("0.apk"), Path("1.apk")], 25104, {TRUSTED})

    @staticmethod
    def signer(digest: str) -> str:
        return f"Signer #1 certificate SHA-256 digest: {digest}\n"

    @staticmethod
    def package(code: int = 25104, name: str = "com.roblox.client") -> str:
        return f"package: name='{name}' versionCode='{code}' versionName='2.7'\n"

    def test_accepts_roblox_and_ignores_the_source_stamp(self) -> None:
        stamp = ("Source Stamp Signer certificate SHA-256 digest: "
                 f"{OTHER}\n")
        self.assertEqual(
            self.check([self.signer(TRUSTED) + stamp] * 2,
                       [self.package()] * 2), ("2.7", [TRUSTED]))

    def test_rejects_unsigned_untrusted_and_mixed_signers(self) -> None:
        for bad in ("", self.signer(OTHER),
                    self.signer(TRUSTED) + self.signer(OTHER)):
            with self.subTest(bad=bad), self.assertRaises(
                    candidate.CandidateError):
                self.check([self.signer(TRUSTED), bad], [self.package()] * 2)

    def test_rejects_another_build_or_package(self) -> None:
        for bad in (self.package(24086), self.package(name="com.other"), ""):
            with self.subTest(bad=bad), self.assertRaises(
                    candidate.CandidateError):
                self.check([self.signer(TRUSTED)] * 2, [self.package(), bad])


class DownloadTest(unittest.TestCase):
    def test_a_wrong_digest_leaves_no_archive(self) -> None:
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
                candidate, "_open", side_effect=lambda url: io.BytesIO(b"x")):
            archive = {"filename": "a.apk", "url": "https://example.invalid/a",
                       "sha256": TRUSTED}
            with self.assertRaises(candidate.CandidateError):
                candidate._download(archive, Path(directory))
            self.assertFalse((Path(directory) / "a.apk").exists())
            archive["sha256"] = hashlib.sha256(b"x").hexdigest()
            self.assertEqual(candidate._download(
                archive, Path(directory)).read_bytes(), b"x")

    def test_plain_http_is_refused(self) -> None:
        with self.assertRaises(candidate.CandidateError):
            candidate._open("http://example.invalid/a")

    def test_an_apk_without_the_library_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            apk = Path(directory) / "a.apk"
            with zipfile.ZipFile(apk, "w") as archive:
                archive.writestr("other", b"")
            with self.assertRaises(candidate.CandidateError):
                candidate._extract_library(apk, Path(directory))


class MainTest(unittest.TestCase):
    def test_no_newer_build_downloads_nothing(self) -> None:
        code = shipped_reference()["version_code"]
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(
                candidate, "_mirror_releases",
                return_value=[{"tag_name": str(code)}]), mock.patch.object(
                candidate, "_download") as download, \
                contextlib.redirect_stdout(io.StringIO()):
            output = Path(directory) / "candidate.json"
            self.assertEqual(candidate.main(
                ["--work-dir", directory, "--output", str(output)]), 3)
            download.assert_not_called()
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
