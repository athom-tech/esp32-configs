"""Publish a verified firmware release through GitHub's REST API."""

import argparse
import hashlib
import http.client
import json
import os
import sys
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlencode
from urllib.request import Request, urlopen


MAX_ATTEMPTS = 5


def retry_delay(status, headers, message, attempt):
    retry_after = headers.get("Retry-After", "")
    reset = headers.get("X-RateLimit-Reset", "")
    primary_limit = headers.get("X-RateLimit-Remaining") == "0"
    rate_limited = status == 429 or (
        status == 403 and (retry_after or primary_limit or "rate limit" in message.lower())
    )
    if rate_limited:
        waits = []
        if retry_after.isdigit():
            waits.append(int(retry_after))
        if primary_limit and reset.isdigit():
            waits.append(int(reset) - time.time())
        return max(1, *waits) if waits else 60 * 2**attempt
    if status in (500, 502, 503, 504):
        return 2 * 2**attempt
    return None


class GitHub:
    def __init__(self):
        self.repo_url = f"{os.environ['GITHUB_API_URL']}/repos/{os.environ['GITHUB_REPOSITORY']}"
        self.releases_url = f"{self.repo_url}/releases"
        self.token = os.environ["GH_TOKEN"]
        self.next_write = 0

    def request(self, method, url, *, data=None, missing_ok=False, recover=None):
        headers = {
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2026-03-10",
        }
        if isinstance(data, bytes):
            headers["Content-Type"] = "application/octet-stream"
        elif data is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(data).encode()

        request = Request(url, data=data, headers=headers, method=method)
        request.add_unredirected_header("Authorization", f"Bearer {self.token}")
        write = method != "GET"
        for attempt in range(MAX_ATTEMPTS):
            if write and (wait := self.next_write - time.monotonic()) > 0:
                time.sleep(wait)
            try:
                with urlopen(request, timeout=60) as response:
                    body = response.read()
                    return json.loads(body) if body else None
            except HTTPError as error:
                with error:
                    if error.code == 404 and missing_ok:
                        return None
                    body = error.read().decode(errors="replace")
                detail = f"HTTP {error.code}: {body[:600]}"
                delay = retry_delay(error.code, error.headers, body, attempt)
                if error.code == 422 and recover and '"already_exists"' in body:
                    delay = 1
            except (URLError, TimeoutError, ConnectionError, http.client.IncompleteRead) as error:
                detail = str(error)
                delay = 2 * 2**attempt
            finally:
                if write:
                    self.next_write = time.monotonic() + 1

            if delay is None or attempt == MAX_ATTEMPTS - 1:
                raise RuntimeError(f"{method} {url}: {detail}")
            print(f"{method} {url}: {detail}. Retrying in {delay:.0f} seconds.", file=sys.stderr)
            time.sleep(delay)
            if recover is not None and (result := recover()) is not None:
                return result

    def list_items(self, url):
        page = 1
        while True:
            items = self.request("GET", f"{url}?per_page=100&page={page}")
            yield from items
            if len(items) < 100:
                return
            page += 1

    def releases_for(self, tag):
        return [release for release in self.list_items(self.releases_url) if release["tag_name"] == tag]

    def delete_asset(self, asset):
        self.request("DELETE", f"{self.releases_url}/assets/{asset['id']}", missing_ok=True)

    def delete_release_and_tag(self, release):
        self.request("DELETE", f"{self.releases_url}/{release['id']}", missing_ok=True)
        tag = quote(release["tag_name"], safe="/")
        if self.request("GET", f"{self.repo_url}/git/ref/tags/{tag}", missing_ok=True):
            self.request("DELETE", f"{self.repo_url}/git/refs/tags/{tag}", missing_ok=True)


def find_draft(releases, title, notes):
    drafts = [release for release in releases if release["draft"]]
    if not drafts:
        return None
    if len(drafts) == 1 and drafts[0]["name"] == title and drafts[0]["body"] == notes:
        return drafts[0]
    ids = ", ".join(str(draft["id"]) for draft in drafts)
    raise RuntimeError(f"Cannot safely resume draft release(s) {ids}: expected one firmware draft.")


def sha256(path):
    with path.open("rb") as file:
        return "sha256:" + hashlib.file_digest(file, "sha256").hexdigest()


def asset_matches(asset, digest):
    return asset["state"] == "uploaded" and asset.get("digest") == digest


def upload_asset(github, draft, assets_url, path, digest):
    upload_url = draft["upload_url"].partition("{")[0]
    url = f"{upload_url}?{urlencode({'name': path.name})}"

    def recover_upload():
        for asset in github.list_items(assets_url):
            if asset["name"] == path.name:
                if asset_matches(asset, digest):
                    return asset
                # A failed upload can leave a starter asset that blocks the next POST.
                github.delete_asset(asset)
                break
        return None

    github.request("POST", url, data=path.read_bytes(), recover=recover_upload)


def publish(github, tag, directory, title, notes, force):
    releases = github.releases_for(tag)
    published = next((release for release in releases if not release["draft"]), None)
    if published and not force:
        print(f"Release {tag} is already published.")
        return

    files = {path.name: path for path in sorted(directory.glob("*")) if path.is_file()}
    if not files:
        raise RuntimeError(f"No release assets found in {directory}.")
    digests = {name: sha256(path) for name, path in files.items()}
    draft = find_draft(releases, title, notes)
    if published:
        print(f"Replacing published release {tag}.")
        github.delete_release_and_tag(published)

    if draft is None:
        draft = github.request(
            "POST",
            github.releases_url,
            data={"tag_name": tag, "name": title, "body": notes, "draft": True},
            recover=lambda: find_draft(github.releases_for(tag), title, notes),
        )

    print(f"Uploading {len(files)} assets to draft {tag} (release {draft['id']}).")
    release_url = f"{github.releases_url}/{draft['id']}"
    assets_url = f"{release_url}/assets"
    verified = set()
    for asset in list(github.list_items(assets_url)):
        name = asset["name"]
        if name in digests and name not in verified and asset_matches(asset, digests[name]):
            verified.add(name)
        else:
            github.delete_asset(asset)

    print(f"Reusing {len(verified)} verified assets from the draft.")
    for index, (name, path) in enumerate(files.items(), start=1):
        if name not in verified:
            print(f"[{index}/{len(files)}] Uploading {name}")
            upload_asset(github, draft, assets_url, path, digests[name])

    assets = list(github.list_items(assets_url))
    uploaded = {
        asset["name"]: asset.get("digest") for asset in assets if asset["state"] == "uploaded"
    }
    if len(assets) != len(files) or uploaded != digests:
        mismatches = sorted(
            name for name in digests.keys() | uploaded.keys()
            if digests.get(name) != uploaded.get(name)
        )
        detail = ", ".join(mismatches[:10]) or "unexpected or duplicate draft assets"
        raise RuntimeError(f"Draft {tag} failed asset verification: {detail}.")

    def recover_publish():
        release = github.request("GET", release_url)
        return None if release["draft"] else release

    release = github.request("PATCH", release_url, data={"draft": False}, recover=recover_publish)
    if release["draft"]:
        raise RuntimeError(f"Release {tag} is still a draft.")
    print(f"Published {release['html_url']} with {len(files)} verified assets.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("should-build").add_argument("tag")
    publish_parser = commands.add_parser("publish")
    publish_parser.add_argument("tag")
    publish_parser.add_argument("directory", type=Path)
    publish_parser.add_argument("title")
    publish_parser.add_argument("notes")
    args = parser.parse_args()

    github = GitHub()
    force = os.environ.get("FORCE") == "true"
    if args.command == "should-build":
        published = any(not release["draft"] for release in github.releases_for(args.tag))
        print("true" if force or not published else "false")
    else:
        publish(github, args.tag, args.directory, args.title, args.notes, force)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as error:
        sys.exit(str(error))
