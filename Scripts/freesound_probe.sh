#!/bin/bash
#
#  freesound_probe.sh - which forms of a similarity search does Freesound
#  answer right now?
#
#  Vary asks /apiv2/search/ with similar_to, a similarity space, a duration
#  filter and the distance field. When that fails with a server error, this
#  asks the simpler forms one by one and prints only status codes, result
#  counts and the service's error text - never the key.
#
#  The key comes from Kitbox's own settings (Settings > Freesound API Key),
#  or from KITBOX_FREESOUND_KEY.
#
set -uo pipefail

SETTINGS="$HOME/Library/Application Support/Kitbox/Discover.settings"
KEY="${KITBOX_FREESOUND_KEY:-}"
if [[ -z "$KEY" && -f "$SETTINGS" ]]; then
    KEY="$(sed -n 's/.*name="freesoundApiKey" val="\([^"]*\)".*/\1/p' "$SETTINGS" | head -1)"
fi
if [[ -z "$KEY" ]]; then
    echo "No key: enter it in Kitbox (Settings > Freesound API Key) or set KITBOX_FREESOUND_KEY." >&2
    exit 1
fi

API="https://freesound.org/apiv2"
FIELDS="id,name,username,license,duration,previews"
FILTER="duration:%5B0.02%20TO%201.5%5D"

# One request: status, result count, and the service's complaint if any.
probe() {
    local label="$1" url="$2" body status count detail
    body="$(curl -s -w $'\n%{http_code}' -H "Authorization: Token $KEY" "$url")"
    status="${body##*$'\n'}"
    body="${body%$'\n'*}"
    count="$(printf '%s' "$body" | grep -o '"count": *[0-9]*' | head -1 | grep -o '[0-9]*$')"
    detail="$(printf '%s' "$body" | grep -o '"detail": *"[^"]*"' | head -1 | cut -c1-140)"
    printf '%-34s HTTP %s  %s %s\n' "$label" "$status" "${count:+count $count}" "$detail"
}

# A kick to be similar to, found the way Random finds one.
SEED="$(curl -s -H "Authorization: Token $KEY" \
        "$API/search/?query=kick%20drum&filter=$FILTER&fields=id&page_size=1" \
        | grep -o '"id": *[0-9]*' | head -1 | grep -o '[0-9]*$')"
if [[ -z "$SEED" ]]; then
    echo "The plain search found no kick - is the key right?" >&2
    probe "plain search" "$API/search/?query=kick%20drum&fields=id&page_size=1"
    exit 1
fi
echo "Seed: freesound.org/s/$SEED/"
echo

for SPACE in laion_clap freesound_classic; do
    echo "Space: $SPACE"
    probe "  search, filter, distance"   "$API/search/?similar_to=$SEED&similarity_space=$SPACE&filter=$FILTER&fields=$FIELDS,distance_to_target&page_size=31"
    probe "  search, filter"             "$API/search/?similar_to=$SEED&similarity_space=$SPACE&filter=$FILTER&fields=$FIELDS&page_size=31"
    probe "  search, no filter"          "$API/search/?similar_to=$SEED&similarity_space=$SPACE&fields=$FIELDS&page_size=31"
    probe "  search, bare"               "$API/search/?similar_to=$SEED&similarity_space=$SPACE"
    probe "  sounds/<id>/similar"        "$API/sounds/$SEED/similar/?similarity_space=$SPACE&fields=$FIELDS&page_size=31"
    echo
done
echo "Default space:"
probe "  search, bare"                   "$API/search/?similar_to=$SEED"
probe "  sounds/<id>/similar"            "$API/sounds/$SEED/similar/"
