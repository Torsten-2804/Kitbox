# Discover: what it asks of a sample API

Discover exists to find out whether a sample API is usable from inside a
plugin - not on paper, in the workflow of XO's and Rando's dice: a random kit,
then variations of it by similarity, one click each. Freesound is the first
backend because it already has a similarity search; the Loopcloud Local API
(v1.0, served by the Loopcloud app on this machine) is the one this is meant
to judge, and the second backend. Settings > Source switches between them.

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
  while plain searches (Random) worked with the same key.
  `Scripts/freesound_probe.sh` pinned it down: **`similar_to` together with
  `filter` fails, in both similarity spaces; without the filter every form
  answers** (search, bare search, `/sounds/<id>/similar/`).
  Discover now asks without the filter and drops sounds too long for the
  role itself, from three times as many neighbours. The style word is not
  sent with Vary either. The fuller forms stay in a ladder that steps down
  on a server error; `api-log.csv` names the form used.
- What that means: on Freesound, similarity cannot be narrowed to a role on
  the server. A variation of a hat is "the nearest sounds, whatever they
  are, short enough" - the role is held only by the embedding and by the
  client. That is requirement 1 above, met by neither Freesound today nor
  Loopcloud's v1.0 (see below).
- Counts differ between the spaces for the same seed: 8014 results in
  `laion_clap` (also the default space), 700164 in `freesound_classic`.
  Whether CLAP covers only part of the catalogue or caps its neighbour
  list is not documented; worth asking.

## Loopcloud Local API v1.0 - first reading

What v1.0 gives a plugin: `status`, access by request, `search`, an item's
`info` and its `content`. What `LoopcloudSource` makes of it, and what that
shows:

- **Access is right for a plugin.** No browser, no key to paste: the plugin
  asks, Loopcloud shows an Allow window, the token comes back once. Revoking
  is a 401, and the plugin simply asks again. Requirement 8 is met.
- **Random is met.** `randomSeed` gives a random order of a filtered search;
  Random takes a sound from its first page. Requirement 3.
- **Roles are met by the tags.** The Instruments category has what pads need:
  Kick, Snare, Clap, Snap, "Closed Hi Hat" and "Open Hi Hat" apart, Tom,
  "Rim Shot", Shaker, Tambourine, Conga, Bongo, Cowbell, Crash, Ride,
  Effects. Requirement 4 is met - better than Freesound's free text.
  Two catches, both seen in a first probe run (2026-12-03):
  - `tag:Cymbal` found hi-hats, `tag:Percussion` toms and shakers: a tag
    search seems to take in related tags. Roles that border on each other
    now exclude their neighbours (`AND (NOT ...)`).
  - `tag:808` is the drum machine, not the bass: it found 808 toms. The 808
    pad now takes 808 sounds that are no tom, hat, snare, clap or cymbal,
    or Synth Bass.
  Words in a query match file names, as a fallback for the user's own,
  untagged files; "hat AND NOT open" let `HatOpn3` through, so names need
  the abbreviations too.
- **No similarity search.** Vary is made by the plugin: a pool of up to 160
  one-shots of the role (12 search pages at most), each one's `audio_`
  analysis from `info`, and the nearest by distance over 12 of those
  measures (brightness, punch, attack, decay, length, level, width...).
  The first Vary of a role costs one `info` request per pool item - about
  170 where Freesound needs one - but measured, `info` answers in **2 ms**
  (search 56 ms, a one-shot's content 165 ms): locally, the client-side
  similarity is cheap. Its limit is the pool, not the cost: it only finds
  neighbours among the 160 it read. Kept on disk (`analyses.csv`).
  Requirements 1 and 2: not met by the API, worked around well enough for
  the library; for a store they would be needed.
- **Pages grow.** A search answers in about three pages: a handful first,
  then hundreds, then the rest (one-shots: 8, 248, 871, then empty; Kick:
  7, 1, 171). So the whole result is three requests and the pool is the
  role's whole library up to 160. Random picks from page 0, a few items of
  a random order. Second run: search median 7 ms (56 ms the first time).
- **Words match inside names.** "rim" found `GrimeBass`, so name words need
  exclusions; tags do not have that problem. Kits also carry silent
  fillers (`Empty.wav`), which Discover now skips by name.
- **Own files are tagged by machine - well, not perfectly.** With an
  Ableton and a Maschine library imported (2026-12-03), 18045 own files
  had a drum word in the name: 17257 tagged One Shots, 17988 with an
  Instruments tag, 26 with no tags; every one asked was analysed. So the
  role searches find them: Kick 7290, Snare 6271, Hat 5604 (97 % own).
  But the machine tags are wrong often enough to hear: "F9 TK Closed Hat
  87" under Open Hi Hat, "Clap Stargate" under Crash, "Synth_Bass_04d"
  under Tom. Checked against the file names, 12-42 % of a pad's results
  named another drum. Discover does not correct that: it is a test of the
  API, and what the API returns is what it plays. Some tags arrive with no
  category (`INVALID <id>`). Analyses Loopcloud has not made yet are not
  kept on disk as missing.
- **A big library makes the pool the limit.** 160 of 7290 kicks is a 2 %
  sample; Vary's nearest neighbours are the nearest in that sample. The
  slowest search took 1 s with the bigger library.
- **The app already has the similarity search.** Loopcloud's own "Similar
  to <sample>" finds sounds by sound across My Sounds (and Store), narrowed
  by tags, ranked by similarity. Exposing that is request 1 below.
- **The user's library only.** Bought packs, own files, cloud storage - not
  the store. A random kit from what you own is useful; discovery of what you
  do not own yet, which is the point of the dice for a store, is not
  possible. Biggest gap for the purpose.
- **One search at a time per tool.** Searches are serialised inside the
  plugin; two plugin instances share one token and could still collide.
  Sixteen pads mean sixteen searches in a row.
- **Rights**: the audio is the user's own or bought content, so embedding it
  in a session is the user's licence, not a question for the API. Preview
  quality for items not on disk: `content` delivered one (`quality: none`
  before, `preview` on the next run - Loopcloud keeps what it fetched), 86 KB
  of WAV. Requirement 7: open for
  previews.

### The yardstick: what a folder cannot do

A plugin can already search a folder by file name. An API is worth using
for what Loopcloud knows and a folder does not: how things sound. So the
asks are weighed by that - similarity first, and later harmonic and
rhythmic search - ahead of anything a file browser could also do.

### Asked of the next version

1. **Similarity search** - what the app's "Similar to <sample>" does, as a
   route: nearest items to a uuid, narrowed by the search's query syntax,
   ranked, with the similarity, in the library and in the store. Replaces
   the client-side pool, and judges by sound alone.
2. Store search (or a scope for it), so Random can find what the user does
   not own yet.
3. Tag search that is exact, or documented as including related tags;
   whole-word matching for names. Machine tags on imported files marked as
   such (and how sure), and no tags without a category (`INVALID`).
4. Paging documented (pages grow: 8, 248, 871), or a page size parameter.
5. The `audio_` attributes in search results (or a batch `info`).
6. More than one search at a time per tool, or a batch search.
7. A clear word on embedding previews in a saved session.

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
