"""Prepare the firmware catalogue and downloads for GitHub Pages."""

import argparse
import json
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from itertools import islice
from pathlib import Path, PurePosixPath
from tempfile import TemporaryDirectory

from publish_firmware import GitHub, sha256


MAX_SITE_BYTES = 990_000_000
GENERIC_MANIFEST = "Athom-ESP32-Device.manifest.json"


def select_releases(github):
    published = (
        release for release in github.list_items(github.releases_url)
        if not release["draft"] and not release["prerelease"] and release["published_at"]
    )
    releases = sorted(
        (release for release in islice(published, 100) if release["tag_name"].startswith("esphome-")),
        key=lambda release: release["published_at"],
        reverse=True,
    )
    if not releases:
        raise RuntimeError("No published esphome-* firmware releases are available.")

    latest = github.request("GET", f"{github.releases_url}/latest", missing_ok=True)
    latest_tag = (latest or {}).get("tag_name")
    return releases, next((release for release in releases if release["tag_name"] == latest_tag), releases[0])


def download(asset, target):
    url = asset["browser_download_url"]
    # Public download links avoid an authenticated REST request per asset.
    subprocess.run(
        ["curl", "--disable", "--fail", "--silent", "--show-error", "--location",
         "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "15",
         "--max-time", "120", "--retry", "3", "--retry-connrefused", "--retry-max-time", "120",
         "--output", str(target), "--", url],
        check=True,
    )
    if target.stat().st_size != asset["size"]:
        raise RuntimeError(f"{target.name} does not match its Release asset size.")
    if asset.get("digest") and sha256(target) != asset["digest"]:
        raise RuntimeError(f"{target.name} does not match its Release asset SHA-256.")


def asset_name(path):
    relative = PurePosixPath(path)
    parts = relative.parts
    if relative.is_absolute() or len(parts) != 1 or parts[0] == ".." or "\\" in path:
        raise RuntimeError(f"Invalid relative Release asset path {path!r}.")
    return parts[0]


def json_bytes(value):
    return (json.dumps(value, ensure_ascii=False, separators=(",", ":")) + "\n").encode()


def manifest_paths(manifest):
    for build in manifest["builds"]:
        for part in build.get("parts", []):
            yield part, False
        if (ota := build.get("ota")) and ota.get("path"):
            yield ota, True


def variant_manifest_names(manifest_names):
    # Deployed selectors require /firmware/<target>-...ota.bin for both
    # sensor variants and the switch back to the standard firmware.
    names = set()
    for name in manifest_names:
        for suffix in ("-scd40.manifest.json", "-sht40.manifest.json"):
            if name.endswith(suffix):
                names.add(name)
                names.add(name.removesuffix(suffix) + ".manifest.json")
    return names


@dataclass
class ReleaseFiles:
    entry: dict
    files: dict
    binaries: dict
    aliases: dict
    ota_aliases: set[str]

    @property
    def size(self):
        return (sum(map(len, self.files.values())) + sum(map(len, self.aliases.values()))
                + sum(asset["size"] for asset in self.binaries.values())
                + sum(self.binaries[name]["size"] for name in self.ota_aliases))


def prepare_release(release, scratch, pool, *, latest):
    tag = release["tag_name"]
    version = asset_name(tag.removeprefix("esphome-"))
    assets = {asset["name"]: asset for asset in release["assets"] if asset["state"] == "uploaded"}

    def require_asset(name):
        if name not in assets:
            raise RuntimeError(f"Missing Release asset {name!r}.")
        return assets[name]

    def read_file(name):
        path = scratch / name
        download(require_asset(name), path)
        return path.read_bytes()

    devices_file = read_file("devices.json")
    devices = json.loads(devices_file)["devices"]
    if not isinstance(devices, list) or not devices:
        raise RuntimeError("devices.json must contain a nonempty devices array.")

    manifest_names = [asset_name(device["manifest"].removeprefix("firmware/")) for device in devices]
    names = list(dict.fromkeys([GENERIC_MANIFEST, *manifest_names]))
    files = {"devices.json": devices_file}
    aliases = {"devices.json": devices_file} if latest else {}
    variant_manifests = variant_manifest_names(manifest_names)
    ota_aliases = set()
    binaries = {}
    for name, contents in zip(names, pool.map(read_file, names), strict=True):
        manifest = json.loads(contents)
        for reference, is_ota in manifest_paths(manifest):
            path = reference["path"]
            if path.startswith(("https://", "http://")):
                continue
            filename = asset_name(path)
            asset = require_asset(filename)
            if is_ota and not latest:
                reference["path"] = asset["browser_download_url"]
                continue

            binaries[filename] = asset
            if latest:
                if is_ota and name in variant_manifests:
                    ota_aliases.add(filename)
                else:
                    reference["path"] = f"{version}/{filename}"

        # Keep the release's original relative paths inside the latest version folder.
        files[name] = contents if latest else json_bytes(manifest)
        if latest:
            aliases[name] = json_bytes(manifest)

    entry = {
        "version": version,
        "tag": tag,
        "devices": [
            device | {"manifest": f"firmware/{version}/{name}"}
            for device, name in zip(devices, manifest_names, strict=True)
        ],
    }
    return ReleaseFiles(entry, files, binaries, aliases, ota_aliases)


def write_release(files, staging, pool):
    folder = staging / files.entry["version"]
    folder.mkdir()
    for name, data in files.files.items():
        (folder / name).write_bytes(data)
    for name, data in files.aliases.items():
        (staging / name).write_bytes(data)
    targets = [folder / name for name in files.binaries]
    for _ in pool.map(download, files.binaries.values(), targets):
        pass
    for name in files.ota_aliases:
        shutil.copyfile(folder / name, staging / name)


def build_site(github, output, *, max_bytes=MAX_SITE_BYTES):
    releases, latest = select_releases(github)
    latest_tag = latest["tag_name"]
    tags = [release["tag_name"] for release in releases]
    priority = [latest, *(release for release in releases if release["tag_name"] != latest_tag)]
    output.mkdir(parents=True, exist_ok=True)
    destination = output / "firmware"
    size = sum(
        path.stat().st_size for path in output.rglob("*")
        if destination not in path.parents and path.is_file()
    )
    entries = {}

    with TemporaryDirectory(dir=output.parent) as temporary, ThreadPoolExecutor(max_workers=6) as pool:
        workspace = Path(temporary)
        staging = workspace / "firmware"
        staging.mkdir()
        for index, release in enumerate(priority):
            tag = release["tag_name"]
            try:
                scratch = workspace / str(index)
                scratch.mkdir()
                files = prepare_release(release, scratch, pool, latest=(index == 0))
                next_entries = entries | {tag: files.entry}
                next_catalogue = json_bytes({
                    "latest": next_entries[latest_tag]["version"],
                    "versions": [next_entries[tag] for tag in tags if tag in next_entries],
                })
                projected_size = size + files.size + len(next_catalogue)
                if projected_size > max_bytes:
                    if index == 0:
                        raise RuntimeError(f"The latest firmware and Pages site need {projected_size:,} bytes, "
                                           f"over the {max_bytes:,}-byte budget.")
                    print(f"Pages size budget reached at {tag}. Download these versions from GitHub Releases:")
                    for omitted in priority[index:]:
                        print(f"  {omitted['tag_name']}: {omitted['html_url']}")
                    break

                print(f"Publishing {tag} ({len(files.binaries)} firmware binaries).")
                write_release(files, staging, pool)
                entries = next_entries
                catalogue = next_catalogue
                size += files.size
            except (OSError, RuntimeError, ValueError, KeyError, TypeError, subprocess.CalledProcessError) as error:
                raise RuntimeError(f"{tag}: {error}") from error

        (staging / "versions.json").write_bytes(catalogue)
        previous = workspace / "previous"
        if destination.exists():
            destination.rename(previous)
        try:
            staging.rename(destination)
        except OSError:
            if previous.exists():
                previous.rename(destination)
            raise

    print(f"Prepared {len(entries)} firmware versions. Pages size: {size + len(catalogue):,} bytes.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        build_site(GitHub(), args.output)
    except (OSError, RuntimeError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
