#!/usr/bin/env python3
"""loopcloud_probe.py - what Discover will find in this Loopcloud library, and how fast.

Run it with Loopcloud running and logged in:

    python3 Scripts/loopcloud_probe.py

It prints:
  - the tags of the one-shots, by category, in the library, with counts: the real
    names the pad roles should search for (LoopcloudSource.cpp guesses them);
  - how many of your own files carry the One Shots tag and an analysis;
  - per pad role, how many one-shots its search finds, with examples;
  - how long search, info and content take.

It never prints a token. It uses Kitbox's own token if Kitbox has one
(Settings > Source > Loopcloud, then Random once); otherwise it asks Loopcloud
for access as "Kitbox probe", and keeps that token in ~/.kitbox-loopcloud-probe-token.

Standard library only.
"""

import json
import os
import re
import statistics
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from collections import Counter
from pathlib import Path

API = "http://127.0.0.1:45758/open/v1"
SETTINGS = Path.home() / "Library/Application Support/Kitbox/Discover.settings"
PROBE_TOKEN = Path.home() / ".kitbox-loopcloud-probe-token"

# The searches Discover sends, as of this script. When Kitbox is built, the
# build's own (DiscoverCheck --loopcloud-queries) are used instead.
ROLES = {
    'Kick': '(tag:Kick OR kick)',
    '808': '(((tag:808 OR 808) AND (NOT tag:Tom) AND (NOT tom) AND (NOT tag:Snare) AND (NOT tag:Clap) AND (NOT tag:Cowbell) AND (NOT "tag:Closed Hi Hat") AND (NOT "tag:Open Hi Hat") AND (NOT hat) AND (NOT hh) AND (NOT tag:Cymbal)) OR tag:Sub OR "tag:Synth Bass")',
    'Tom': '(tag:Tom OR tom)',
    'Snare': '(tag:Snare OR snare)',
    'Clap': '(tag:Clap OR tag:Snap OR clap)',
    'Rim': '("tag:Rim Shot" OR rimshot OR (rim AND (NOT grime) AND (NOT prime) AND (NOT tag:Bass) AND (NOT "tag:Synth Bass")))',
    'Hat': '("tag:Closed Hi Hat" OR ((hat OR hihat OR hh) AND (NOT "tag:Open Hi Hat") AND (NOT open) AND (NOT opn)))',
    'Open Hat': '("tag:Open Hi Hat" OR ((hat OR hihat OR hh) AND (open OR opn)))',
    'Cymbal': '((tag:Crash OR tag:Ride OR tag:Cymbal OR crash OR ride OR cymbal) AND (NOT "tag:Closed Hi Hat") AND (NOT "tag:Open Hi Hat") AND (NOT hat) AND (NOT hh))',
    'Shaker': '(tag:Shaker OR tag:Tambourine OR shaker OR tamb)',
    'Perc': '((tag:Percussion OR tag:Conga OR tag:Bongo OR tag:Cowbell OR perc) AND (NOT tag:Tom) AND (NOT tom) AND (NOT tag:Shaker) AND (NOT shaker) AND (NOT tag:Tambourine) AND (NOT tamb) AND (NOT tag:Clap) AND (NOT clap) AND (NOT "tag:Rim Shot") AND (NOT rimshot))',
    'FX': '(tag:Effects OR tag:Noise OR fx OR impact)',
}
DISCOVER_CHECK = Path(__file__).resolve().parent.parent / "build/DiscoverCheck_artefacts/Release/DiscoverCheck"
ONE_SHOTS = '"tag:One Shots"'


class ApiError(Exception):
    def __init__(self, status, message):
        super().__init__(f"{status}: {message}")
        self.status = status


def call(path, token=None, body=None):
    request = urllib.request.Request(API + path)
    if token:
        request.add_header("Authorization", "Bearer " + token)
    if body is not None:
        request.data = json.dumps(body).encode()
        request.add_header("Content-Type", "application/json")
    started = time.monotonic()
    try:
        with urllib.request.urlopen(request, timeout=60) as response:
            data = response.read()
            return data, (time.monotonic() - started) * 1000
    except urllib.error.HTTPError as error:
        try:
            message = json.loads(error.read())["error"]
        except (ValueError, KeyError):
            message = error.reason
        raise ApiError(error.code, message) from None
    except urllib.error.URLError:
        sys.exit("Could not reach Loopcloud. Is it running?")


def call_json(path, token=None, body=None):
    data, ms = call(path, token, body)
    return json.loads(data), ms


def kitbox_token():
    try:
        match = re.search(r'name="loopcloudToken" val="([^"]*)"', SETTINGS.read_text())
        return match.group(1) if match and match.group(1) else None
    except OSError:
        return None


def working(token):
    try:
        search(token, ONE_SHOTS)
        return True
    except ApiError as error:
        if error.status == 401:
            return False
        raise


def get_token():
    for candidate, where in ((kitbox_token(), "Kitbox's"),
                             (PROBE_TOKEN.read_text().strip() if PROBE_TOKEN.exists() else None, "the probe's")):
        if candidate and working(candidate):
            print(f"Using {where} token.")
            return candidate

    request = call_json("/access/request", body={"name": "Kitbox probe"})[0]["request"]
    print('Loopcloud is asking whether to allow "Kitbox probe". Answer in its window...')
    while True:
        answer = call_json("/access/request/" + request)[0]
        if answer["status"] == "approved":
            descriptor = os.open(PROBE_TOKEN, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
            with os.fdopen(descriptor, "w") as file:
                file.write(answer["token"])
            return answer["token"]
        if answer["status"] != "pending":
            sys.exit("Access was not given: " + answer["status"])
        time.sleep(1)


def role_queries():
    """The role searches of the built plugin if there is one, else the copy above."""
    try:
        out = subprocess.run([str(DISCOVER_CHECK), "--loopcloud-queries"], capture_output=True,
                             text=True, timeout=20).stdout
        rows = dict(line.split("\t", 1) for line in out.splitlines() if "\t" in line)
        suffix = f" AND {ONE_SHOTS}"
        if rows and all(q.endswith(suffix) for q in rows.values()):
            return {role: q[: -len(suffix)] for role, q in rows.items()}, "the build's"
    except (OSError, subprocess.SubprocessError, ValueError):
        pass
    return ROLES, "this script's"


OWNERSHIP = {"BoughtContent": "bought", "UserContent": "your files", "CloudStorage": "cloud storage"}


def name_fits(pairs):
    """Which (role, file name) pairs the built plugin keeps, or None without a build."""
    if not pairs:
        return []
    try:
        lines = "".join(f"{role}\t{name}\n" for role, name in pairs)
        out = subprocess.run([str(DISCOVER_CHECK), "--loopcloud-name-fits"], input=lines,
                             capture_output=True, text=True, timeout=60).stdout.split()
        return [answer == "1" for answer in out] if len(out) == len(pairs) else None
    except (OSError, subprocess.SubprocessError):
        return None


def tag_parts(tag):
    """(category, name) of a tag, whatever shape the API sends it in."""
    if isinstance(tag, dict):
        category = tag.get("categoryName") or tag.get("category") or "?"
        if isinstance(category, dict):
            category = category.get("name", "?")
        return str(category), str(tag.get("name") or tag.get("tag") or tag)
    return "?", str(tag)


def search(token, query, page=0, seed=None, tags=False):
    params = {"query": query, "page": page}
    if seed is not None:
        params["randomSeed"] = seed
    if tags:
        params["tags"] = "true"
    return call_json("/search?" + urllib.parse.urlencode(params), token)


def main():
    status = call_json("/status")[0]
    print(f"Loopcloud {status.get('loopcloud')}, API {status.get('version')}, state {status.get('state')}")
    if status.get("state") != "ready":
        sys.exit("Log in to Loopcloud (or wait for it to open the library), then run this again.")

    token = get_token()
    search_ms = []

    # 1. The tags the library's one-shots carry, by category.
    print("\nTags of the one-shots (a random sample of up to 600):")
    by_category = {}
    seen = 0
    example_tags = None
    owners = Counter()
    for page in range(40):
        items, ms = search(token, ONE_SHOTS, page, seed=1, tags=True)
        search_ms.append(ms)
        if not items:
            break
        for item in items:
            if not item.get("isAudio"):
                continue
            seen += 1
            owners[item.get("ownership", "?")] += 1
            tags = item.get("tags") or []
            if tags and not example_tags:
                example_tags = json.dumps(tags[:4])[:300]
            for tag in tags:
                category, name = tag_parts(tag)
                by_category.setdefault(category, Counter())[name] += 1
        if seen >= 600:
            break
    print(f"  {seen} one-shots read - " + ", ".join(f"{OWNERSHIP.get(o, o)} {n}" for o, n in owners.most_common()))
    print(f"  tags as sent: {example_tags or 'none - the search sent no tags'}")
    for category, counts in sorted(by_category.items(), key=lambda kv: -sum(kv[1].values())):
        shown = ", ".join(f"{name} {n}" for name, n in counts.most_common(40))
        print(f"  {category}: {shown}")

    # 2. What each pad role finds.
    roles, whose = role_queries()
    print(f"\nPad roles, {whose} searches (up to 10 pages of a random order; own = your files):")
    uuids = []
    for role, terms in roles.items():
        query = f"{terms} AND {ONE_SHOTS}"
        found, pages = [], 0
        for page in range(10):
            items, ms = search(token, query, page, seed=7)
            search_ms.append(ms)
            if not items:
                break
            pages += 1
            found += [item for item in items if item.get("isAudio")]
        more = "+" if pages == 10 else " "
        own = sum(1 for item in found if item.get("ownership") == "UserContent")
        fits = name_fits([(role, item["name"]) for item in found])
        if fits is None:
            kept, dropped = found, []
            note = ""
        else:
            kept = [item for item, ok in zip(found, fits) if ok]
            dropped = [item for item, ok in zip(found, fits) if not ok]
            note = f", {len(kept)} kept by name"
        examples = ", ".join(item["name"] for item in kept[:4])
        print(f"  {role:<9} {len(found):>4}{more} ({own} own{note})  {examples}")
        if dropped:
            print(f"  {'':<9} dropped, e.g.: " + ", ".join(item["name"] for item in dropped[:4]))
        uuids += [item["uuid"] for item in found[:3]]

    # 3. Your own files: do they carry the tags and analyses the searches need?
    print("\nYour own files with a drum word in the name (no One Shots filter):")
    words = "kick OR snare OR hat OR hihat OR clap OR tom OR perc OR shaker OR cymbal OR crash OR ride"
    own, pages = [], 0
    for page in range(10):
        items, ms = search(token, f"({words})", page, seed=3, tags=True)
        search_ms.append(ms)
        if not items:
            break
        pages += 1
        own += [i for i in items if i.get("isAudio") and i.get("ownership") == "UserContent"]
    if not own:
        print("  none found - not imported yet, or Loopcloud has not indexed them")
    else:
        def has(item, category, name=None):
            return any(tag_parts(t)[0] == category and (name is None or tag_parts(t)[1] == name)
                       for t in item.get("tags") or [])
        n = len(own)
        print(f"  {n} found in {pages} pages")
        print(f"  tagged One Shots {sum(has(i, 'Content Types', 'One Shots') for i in own)}, "
              f"Loops {sum(has(i, 'Content Types', 'Loops') for i in own)}, "
              f"with any Instruments tag {sum(has(i, 'Instruments') for i in own)}, "
              f"with no tags at all {sum(not i.get('tags') for i in own)}")
        missing = [i["name"] for i in own if not has(i, "Content Types", "One Shots")][:6]
        if missing:
            print("  not tagged One Shots, e.g.: " + ", ".join(missing))
        sample = own[:30]
        done = sum(1 for i in sample
                   if float(call_json(f"/item/{i['uuid']}/info", token)[0].get("attributes", {})
                            .get("audio_analysisVersion", "0") or 0) > 0)
        print(f"  analysed by Loopcloud: {done} of {len(sample)} asked")

    # 4. Timing.
    info_ms = []
    analysed = 0
    for uuid in uuids[:20]:
        info, ms = call_json(f"/item/{uuid}/info", token)
        info_ms.append(ms)
        if float(info.get("attributes", {}).get("audio_analysisVersion", "0") or 0) > 0:
            analysed += 1

    print("\nTiming:")
    if search_ms:
        print(f"  search   {len(search_ms):>3} requests, median {statistics.median(search_ms):.0f} ms, slowest {max(search_ms):.0f} ms")
    if info_ms:
        print(f"  info     {len(info_ms):>3} requests, median {statistics.median(info_ms):.0f} ms, slowest {max(info_ms):.0f} ms"
              f"  ({analysed} of {len(info_ms)} analysed)")
    if uuids:
        info = call_json(f"/item/{uuids[0]}/info", token)[0]
        data, ms = call(f"/item/{uuids[0]}/content?wav=true", token)
        print(f"  content    1 request,  {ms:.0f} ms, {len(data) // 1024} KB as WAV (quality before: {info.get('quality')})")


if __name__ == "__main__":
    try:
        main()
    except ApiError as error:
        sys.exit(f"Loopcloud answered {error}")
