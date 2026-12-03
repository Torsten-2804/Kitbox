# Discover: what it asks of a sample API

Discover exists to find out whether a sample API is usable from inside a
plugin - not on paper, in the workflow of XO's and Rando's dice: a random kit,
then variations of it by similarity, one click each. Freesound is the first
backend because it already has a similarity search; the Loopcloud Open API is
the one this is meant to judge.

## The seam

Everything Discover needs is in `Source/Discover/SampleSource.h`:

| Call      | What the plugin does with it                                     |
|-----------|------------------------------------------------------------------|
| `random`  | the first kit: one random one-shot per pad, by role and style    |
| `similar` | Vary: the ~30 sounds nearest to a pad's sound, nearest first     |
| `fetch`   | the audio on disk, cached                                        |

A Loopcloud backend implements these three and nothing else changes. Where it
cannot, that is a finding.

## What one click costs

| Action           | Requests to the service                 | Downloads |
|------------------|-----------------------------------------|-----------|
| Random (16 pads) | up to 16 searches (fewer: pads of one role share a query) | 16 |
| Vary (16 pads)   | up to 16 similarity searches (cached per seed)            | 16 |
| Back / Forward   | none (files are cached)                                   | 0  |

Freesound allows **60 requests a minute** and 2000 a day. Sixteen pads per
click means about **four clicks a minute** before the service refuses. That
is the first thing the playing feels, and the first thing to ask of any API
meant for this.

## Requirements for the Loopcloud Open API

1. **Similarity by sample id, filterable** - by category / role and by
   one-shot vs loop, results ranked, **with a distance**, without the seed.
   Freesound: `GET /apiv2/search/?similar_to=<id>&filter=...`, field
   `distance_to_target`.
2. **Batch similarity** - several seeds in one request (one per pad). Without
   it, a 16-pad variation is 16 round trips and eats the rate limit.
3. **Random or random offset** in a filtered search, for the first kit.
4. **A taxonomy that maps to pad roles** - closed hat and open hat apart,
   808 apart from kick. Freesound has only free text and a broad taxonomy;
   Discover searches with words ("closed hihat") and a duration filter.
5. **Rate limits sized for one click = many requests**, and a 429 that says
   when to try again.
6. **Fast, small audio for one-shots** - a preview format good enough to play,
   with a stable id, so it can be cached and a session reopened offline.
   Kitbox embeds the audio in the session and the kit file - which makes the
   next point concrete.
7. **Rights**: may a sample browsed through by Vary be embedded in a saved
   session? Does each preview count as a download / a credit?
8. **Login without a browser redirect** in a plugin window: a device code,
   or the OAuth flow Freesound's own plugin clients use (SIFT).

## Findings

- **2026-12-03, first Vary on the Mac:** every similarity search came back
  `HTTP 500 - There was a problem performing your search` (0 of 16 pads),
  while plain searches (Random) worked with the same key. Freesound now
  steps down through simpler forms of the question when one fails with a
  server error, and keeps the first that answers; `api-log.csv` names it
  (`similar`, `similar-nodistance`, `similar-unfiltered`, `similar-sound`,
  `similar-sound-default`). `Scripts/freesound_probe.sh` asks every form
  once and prints only the status codes. For the Loopcloud requirements:
  similarity has to be as dependable as search - a Vary button that fails
  half the time is no Vary button.

## What to measure

`api-log.csv` (Settings > Show API Log) has a row per request: time,
operation (`random`, `similar`, `preview`), HTTP status, milliseconds, bytes.
The status line shows the requests of the last minute against the limit.

Worth comparing between Freesound and Loopcloud, on the same kit:

- time from click to a playable kit (the status line: "Variation: 16 of 16
  pads in 1.4 s")
- median and slowest `similar` request
- how often a click hits the rate limit
- how often Vary's results *sound* like a variation: same role, near in
  character - by ear, with the Variation knob at 0, 35 % and 100 %, and with
  Freesound's two similarity spaces (Settings > Similarity: CLAP, Classic)
