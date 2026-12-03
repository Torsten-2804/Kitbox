//
//  DiscoverCheck.cpp
//  Kitbox
//
//  Checks Discover's controller against a fake catalogue whose answers are
//  known: every sound sits at a position on a line, and "similar" means near
//  on that line. So the nearest neighbour, the window Amount allows, what a
//  lock keeps and what History brings back can all be stated in advance.
//
//  With --live it also talks to Freesound: a random kick, its neighbours, a
//  preview download - timed, the way the panel will use them. The key comes
//  from KITBOX_FREESOUND_KEY, or from the network proxy of a cloud session.
//

#include <juce_events/juce_events.h>

#include "Discover/FreesoundSource.h"
#include "Discover/LoopcloudSource.h"
#include "Discover/KitDiscovery.h"

#include <cstdio>
#include <map>
#include <mutex>

using namespace discover;

namespace
{
    int failures = 0, checks = 0;

    void check (bool condition, const juce::String& what, const juce::String& detail = {})
    {
        ++checks;
        if (! condition)
        {
            ++failures;
            std::printf ("FAIL: %s  %s\n", what.toRawUTF8(), detail.toRawUTF8());
        }
    }

    //==============================================================================
    /** 40 sounds per role at positions 0...39; sound "kick-17" sits at 17. */
    class FakeSource : public SampleSource
    {
    public:
        explicit FakeSource (const juce::File& folderToUse) : folder (folderToUse) {}

        juce::String getName() const override { return name; }
        juce::String name = "Fake";

        bool isReady (juce::String& why) const override
        {
            if (! ready)
                why = "Fake is switched off";
            return ready;
        }

        Outcome<SoundRef> random (DrumRole role, const SearchOptions& options, juce::Random& rng) override
        {
            count ("random");
            if (failWith != 0)
                return { {}, SourceError { "HTTP " + juce::String (failWith), failWith } };

            for (int attempt = 0; attempt < 100; ++attempt)
            {
                auto s = make (role, rng.nextInt (40));
                if (! options.excludeIds.contains (s.id))
                    return { s, {} };
            }
            return { {}, {} };
        }

        Outcome<std::vector<SoundRef>> similar (const SoundRef& seed, DrumRole role,
                                                const SearchOptions&, int maxCount) override
        {
            count ("similar:" + seed.id);
            if (failWith != 0)
                return { {}, SourceError { "HTTP " + juce::String (failWith), failWith } };

            const int at = seed.id.fromLastOccurrenceOf ("-", false, false).getIntValue();
            std::vector<SoundRef> list;
            for (int distance = 1; (int) list.size() < maxCount && distance < 40; ++distance)
                for (int sign : { 1, -1 })
                    if (const int p = at + sign * distance; p >= 0 && p < 40 && (int) list.size() < maxCount)
                    {
                        auto s = make (role, p);
                        s.distance = distance;
                        list.push_back (s);
                    }
            return { list, {} };
        }

        Outcome<juce::File> fetch (const SoundRef& sound) override
        {
            count ("fetch");
            auto file = folder.getChildFile (sound.id + ".txt");
            file.replaceWithText (sound.id);
            return { file, {} };
        }

        static SoundRef make (DrumRole role, int position)
        {
            SoundRef s;
            s.source = "fake";
            s.id = juce::String (info (role).id) + "-" + juce::String (position);
            s.name = s.id;
            return s;
        }

        int totalCalls() const
        {
            const std::lock_guard<std::mutex> guard (lock);
            int total = 0;
            for (const auto& [what, n] : counts)
                total += n;
            return total;
        }

        int calls (const juce::String& what) const
        {
            const std::lock_guard<std::mutex> guard (lock);
            const auto found = counts.find (what);
            return found == counts.end() ? 0 : found->second;
        }

        bool ready = true;
        int failWith = 0;

    private:
        void count (const juce::String& what)
        {
            const std::lock_guard<std::mutex> guard (lock);
            ++counts[what];
        }

        juce::File folder;
        mutable std::mutex lock;
        std::map<juce::String, int> counts;
    };

    int position (const SoundRef& s) { return s.id.fromLastOccurrenceOf ("-", false, false).getIntValue(); }

    //==============================================================================
    struct Rig
    {
        Rig()
        {
            folder.createDirectory();
            source = std::make_shared<FakeSource> (folder);
            discovery = std::make_unique<KitDiscovery> (
                [this] (int pad, const juce::File& file) { loaded[pad] = file; ++loads; },
                [] (std::function<void()> work, std::function<void()> done) { work(); done(); });
            discovery->setSource (source);
            discovery->setSeed (42);
        }

        ~Rig() { folder.deleteRecursively(); }

        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getNonexistentChildFile ("DiscoverCheck", {});
        std::shared_ptr<FakeSource> source;
        std::unique_ptr<KitDiscovery> discovery;
        std::map<int, juce::File> loaded;
        int loads = 0;
    };

    //==============================================================================
    void checkWindow()
    {
        check (KitDiscovery::windowFor (0.0, 30) == 1, "Amount 0 is the nearest neighbour only");
        check (KitDiscovery::windowFor (1.0, 30) == 30, "Amount 1 is the whole list");
        check (KitDiscovery::windowFor (0.5, 31) == 16, "Amount 0.5 is half of it");
        check (KitDiscovery::windowFor (0.7, 0) == 0, "no neighbours, no window");
        check (KitDiscovery::windowFor (2.0, 5) == 5 && KitDiscovery::windowFor (-1.0, 5) == 1, "Amount is clamped");
    }

    void checkRandom()
    {
        Rig rig;
        rig.discovery->randomize();

        check (rig.loads == 16, "Random fills all sixteen pads", juce::String (rig.loads));
        bool rolesMatch = true;
        juce::StringArray ids;
        for (int pad = 0; pad < 16; ++pad)
        {
            const auto& s = rig.discovery->getSound (pad);
            rolesMatch = rolesMatch && s.id.startsWith (juce::String (info (defaultRole (pad)).id) + "-");
            ids.add (s.id);
        }
        check (rolesMatch, "every pad gets a sound of its role");
        ids.removeDuplicates (false);
        check (ids.size() == 16, "no sound twice in one kit", juce::String (ids.size()));
        check (rig.discovery->getStatus().startsWith ("Random kit: 16 of 16"), "the status counts the pads",
               rig.discovery->getStatus());
        check (! rig.discovery->isBusy(), "and the controller is free again");
    }

    void checkLock()
    {
        Rig rig;
        rig.discovery->randomize();
        const auto kick = rig.discovery->getSound (0);
        const auto hat = rig.discovery->getSound (8);
        rig.discovery->setLocked (0, true);
        rig.discovery->setLocked (8, true);

        rig.loads = 0;
        rig.discovery->randomize();
        check (rig.loads == 14, "Random leaves locked pads alone", juce::String (rig.loads));
        check (rig.discovery->getSound (0) == kick && rig.discovery->getSound (8) == hat, "their sounds stay");

        rig.discovery->vary();
        check (rig.discovery->getSound (0) == kick, "so does Vary");

        // A pad locked after it changed keeps its sound when History goes
        // back to a kit that had another one there.
        rig.discovery->setLocked (4, false);
        rig.discovery->vary();
        const auto snare = rig.discovery->getSound (4);
        rig.discovery->setLocked (4, true);
        rig.discovery->back();
        rig.discovery->back();
        check (rig.discovery->getSound (0) == kick && rig.discovery->getSound (4) == snare, "and History");
        check (! (rig.discovery->getSound (5) == rig.discovery->getSound (4)), "while unlocked pads go back");

        for (int pad = 0; pad < 16; ++pad)
            rig.discovery->setLocked (pad, true);
        rig.loads = 0;
        rig.discovery->vary();
        check (rig.loads == 0 && rig.discovery->getStatus() == "Every pad is locked", "all locked: nothing happens");
    }

    void checkVary()
    {
        Rig rig;
        rig.discovery->randomize();

        // Amount 0: each pad moves to its nearest neighbour not already in the
        // kit or just heard.
        std::array<SoundRef, 16> before;
        for (int pad = 0; pad < 16; ++pad)
            before[(size_t) pad] = rig.discovery->getSound (pad);

        rig.discovery->setAmount (0.0);
        rig.discovery->vary();

        bool allNear = true, allMoved = true;
        for (int pad = 0; pad < 16; ++pad)
        {
            const auto& now = rig.discovery->getSound (pad);
            const auto d = std::abs (position (now) - position (before[(size_t) pad]));
            allMoved = allMoved && ! (now == before[(size_t) pad]);
            // Pads sharing a role (two kicks) may each take one side's nearest,
            // or the next one out when the other pad holds it.
            allNear = allNear && d >= 1 && d <= 3;
        }
        check (allMoved, "Vary changes every unlocked pad");
        check (allNear, "Amount 0 stays next to where each pad was");
        check (rig.discovery->getSound (0).id.startsWith ("kick-"), "a varied kick is still a kick");

        // Amount 1 may go anywhere in the 30 neighbours: over many steps it
        // goes further than Amount 0 ever does.
        int furthest = 0;
        rig.discovery->setAmount (1.0);
        for (int i = 0; i < 12; ++i)
        {
            const auto was = rig.discovery->getSound (4);
            rig.discovery->vary();
            furthest = std::max (furthest, std::abs (position (rig.discovery->getSound (4)) - position (was)));
        }
        check (furthest > 3, "Amount 1 reaches further", juce::String (furthest));
        check (furthest <= 30, "but not past the neighbour list", juce::String (furthest));
    }

    void checkHistory()
    {
        Rig rig;
        rig.discovery->randomize();
        const auto first = rig.discovery->getSound (5);
        rig.discovery->vary();
        const auto second = rig.discovery->getSound (5);

        check (rig.discovery->getHistorySize() == 2 && rig.discovery->canGoBack() && ! rig.discovery->canGoForward(),
               "two kits, at the newest", juce::String (rig.discovery->getHistorySize()));

        const auto callsBefore = rig.source->totalCalls();
        rig.discovery->back();
        check (rig.discovery->getSound (5) == first, "Back brings the first kit");
        check (rig.source->totalCalls() == callsBefore, "without asking the source anything",
               juce::String (rig.source->totalCalls() - callsBefore) + " calls");
        check (rig.loaded[5].loadFileAsString() == first.id, "and loads its file onto the pad");

        rig.discovery->forward();
        check (rig.discovery->getSound (5) == second, "Forward brings the second again");
        check (rig.source->totalCalls() == callsBefore, "Forward neither",
               juce::String (rig.source->totalCalls() - callsBefore) + " calls");

        rig.discovery->back();
        rig.discovery->vary();
        check (rig.discovery->getHistorySize() == 2 && ! rig.discovery->canGoForward(),
               "a new step after Back drops what was ahead", juce::String (rig.discovery->getHistorySize()));
    }

    void checkCache()
    {
        Rig rig;
        rig.discovery->randomize();
        const auto seed = rig.discovery->getSound (3);
        rig.discovery->vary();
        rig.discovery->back();
        rig.discovery->vary();
        check (rig.source->calls ("similar:" + seed.id) == 1, "neighbours of a sound are asked for once",
               juce::String (rig.source->calls ("similar:" + seed.id)));
    }

    void checkFailures()
    {
        Rig rig;
        rig.discovery->randomize();
        const auto kick = rig.discovery->getSound (0);

        rig.source->failWith = 429;
        rig.loads = 0;
        rig.discovery->randomize();
        check (rig.loads == 0, "a failing service changes no pad");
        check (rig.discovery->getSound (0) == kick, "the kit stays as it was");
        check (rig.discovery->getStatus().contains ("rate limit"), "and the status says why",
               rig.discovery->getStatus());

        rig.source->failWith = 0;
        rig.source->ready = false;
        rig.discovery->randomize();
        check (rig.discovery->getStatus() == "Fake is switched off", "a source not ready says what it needs",
               rig.discovery->getStatus());
    }

    /** Freesound's similarity search, with the network replaced: the service
        fails on some forms of the question, and Vary has to find the one it
        answers - once, not on every click. */
    void checkFreesoundForms()
    {
        const auto folder = juce::File::createTempFile ("discover-forms");
        FreesoundSource fs ("key", folder);

        // A seed, a near kick, a sound too long for a kick and one excluded.
        const juce::String results = R"({"count": 4, "results": [
            {"id": 1, "name": "seed", "duration": 0.4, "previews": {"preview-hq-ogg": "u1"}},
            {"id": 2, "name": "near", "duration": 0.5, "previews": {"preview-hq-ogg": "u2"}},
            {"id": 3, "name": "long", "duration": 9.0, "previews": {"preview-hq-ogg": "u3"}},
            {"id": 4, "name": "gone", "duration": 0.3, "previews": {"preview-hq-ogg": "u4"}}]})";

        juce::StringArray asked;
        int failFrom = 500;   // status for the forms that fail
        fs.setTransportForTests ([&] (const juce::URL& url, juce::String& body)
        {
            const auto full = url.toString (true);
            asked.add (full);
            // The service fails whenever the filter is part of the question.
            if (full.contains ("filter="))
            {
                body = R"({"detail": "There was a problem performing your search, please try again later."})";
                return failFrom;
            }
            body = results;
            return 200;
        });

        SoundRef seed;
        seed.id = "1";
        SearchOptions options;
        options.excludeIds.add ("4");

        check (fs.getSimilarForm() == 2, "Vary starts without the filter Freesound fails on");
        fs.setSimilarFormForTests (0);   // the ladder from the top, as if the service were asked again

        auto first = fs.similar (seed, DrumRole::kick, options, 30);
        check (! first.error, "a server error on the full form is not the end", first.error ? first.error->message : juce::String());
        check (fs.getSimilarForm() == 2, "the first form without the filter answers", juce::String (fs.getSimilarForm()));
        check (asked.size() == 3, "after two failed forms", juce::String (asked.size()));
        check (first.value.size() == 1 && first.value[0].id == "2",
               "seed, excluded and too long for a kick are dropped here", juce::String ((int) first.value.size()));
        check (! asked[2].contains ("filter=") && asked[2].contains ("similar_to=1"), "the unfiltered form", asked[2]);

        asked.clear();
        fs.similar (seed, DrumRole::kick, options, 30);
        check (asked.size() == 1, "the next Vary asks in the form that answered, once", juce::String (asked.size()));

        fs.setSimilaritySpace ("freesound_classic");
        check (fs.getSimilarForm() == 2, "another space starts from the first form again");
        fs.setSimilarFormForTests (0);

        // The rate limit is not about the form: no stepping down.
        failFrom = 429;
        asked.clear();
        auto limited = fs.similar (seed, DrumRole::kick, options, 30);
        check (limited.error && limited.error->httpStatus == 429, "a 429 comes back as it is");
        check (asked.size() == 1 && fs.getSimilarForm() == 0, "and costs one request, form unchanged");

        // Everything fails: the last form's error comes back.
        fs.setTransportForTests ([&] (const juce::URL&, juce::String& body) { body = "{}"; return 503; });
        auto down = fs.similar (seed, DrumRole::kick, options, 30);
        check (down.error && down.error->httpStatus == 503, "a service down for every form says so");

        folder.deleteRecursively();
    }


    /** A Loopcloud that answers as the Local API v1.0 documents it: kicks
        whose analysis puts kick n at n on two measures, so the nearest to
        kick 10 are 9 and 11. */
    struct FakeLoopcloud
    {
        juce::String state = "ready";
        int pendingPolls = 2;        // answers "pending" this often before "approved"
        juce::String answer = "approved";
        bool revoke = false;         // every library route answers 401
        bool running = true;
        std::map<juce::String, int> calls;
        juce::StringArray queries;
        juce::String noticeWhileAsking;
        discover::LoopcloudSource* source = nullptr;

        static juce::String uuidFor (int n) { return "00000000-0000-4000-8000-" + juce::String (n).paddedLeft ('0', 12); }

        juce::var item (int n, bool audio = true, juce::String name = {}) const
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("uuid", uuidFor (n));
            o->setProperty ("name", name.isNotEmpty() ? name : "Hit " + juce::String (n) + ".wav");
            o->setProperty ("isAudio", audio);
            o->setProperty ("ownership", "BoughtContent");
            o->setProperty ("productId", 2064);
            return juce::var (o.get());
        }

        juce::var infoFor (int n) const
        {
            juce::DynamicObject::Ptr a = new juce::DynamicObject();
            const bool analysed = n != 13;   // kick 13 was never analysed
            a->setProperty ("audio_analysisVersion", analysed ? "0.2" : "0.0");
            a->setProperty ("audio_spectralCentroid", juce::String (100.0 * std::exp (0.1 * n)));
            a->setProperty ("audio_thumpStrength", juce::String (0.05 * n));
            a->setProperty ("audio_lengthExcludingSilence", n == 17 ? "4.0" : "0.4");   // 17 is far too long for a kick
            a->setProperty ("audio_fileDuration", "0.5");
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("attributes", juce::var (a.get()));
            o->setProperty ("item", item (n));
            return juce::var (o.get());
        }

        static int reply (juce::MemoryBlock& out, const juce::var& json, int status)
        {
            out.reset();
            out.append (juce::JSON::toString (json, true).toRawUTF8(), juce::JSON::toString (json, true).getNumBytesAsUTF8());
            return status;
        }

        static juce::var error (const juce::String& message)
        {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty ("error", message);
            return juce::var (o.get());
        }

        int operator() (const juce::URL& url, const juce::String& /*post*/, juce::MemoryBlock& out)
        {
            if (! running)
                return 0;

            const auto path = url.toString (false).fromFirstOccurrenceOf ("/open/v1/", false, false);
            const auto route = path.upToFirstOccurrenceOf ("/", false, false);
            // "access" counts the requests for access, "poll" the asking after the answer.
            ++calls[route == "item"              ? path.fromLastOccurrenceOf ("/", false, false)
                    : path.startsWith ("access/request/") ? juce::String ("poll") : route];

            if (route == "status")
            {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty ("state", state);
                return reply (out, juce::var (o.get()), 200);
            }
            if (path == "access/request")
            {
                jassert (post.contains ("Kitbox"));
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty ("request", "r1");
                return reply (out, juce::var (o.get()), 202);
            }
            if (path == "access/request/r1")
            {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                if (pendingPolls-- > 0)
                {
                    noticeWhileAsking = source->getNotice();
                    o->setProperty ("status", "pending");
                }
                else
                {
                    o->setProperty ("status", answer);
                    if (answer == "approved")
                        o->setProperty ("token", "t0k3n");
                }
                return reply (out, juce::var (o.get()), 200);
            }

            if (revoke)
                return reply (out, error ("Access token not recognised"), 401);

            if (route == "search")
            {
                const auto query = url.getParameterValues()[url.getParameterNames().indexOf ("query")];
                const auto page = url.getParameterValues()[url.getParameterNames().indexOf ("page")].getIntValue();
                queries.add (query);
                juce::Array<juce::var> items;
                if (page < 2)                                   // two pages of 12, then the end
                {
                    for (int n = page * 12; n < page * 12 + 12; ++n)
                        items.add (item (n));
                    items.add (item (99, false));               // artwork: not a sound
                    items.add (item (98, true, "Empty.wav"));   // a kit's silent filler
                    items.add (item (97, true, "Snare 97.wav")); // tagged as the role, named another
                }
                return reply (out, juce::var (items), 200);
            }
            if (path.endsWith ("/info"))
            {
                const auto n = path.fromFirstOccurrenceOf ("item/", false, false).upToFirstOccurrenceOf ("/", false, false)
                                   .fromLastOccurrenceOf ("-", false, false).getIntValue();
                return reply (out, infoFor (n), 200);
            }
            if (path.endsWith ("/content"))
            {
                out.reset();
                out.append ("RIFFfake", 8);
                return 200;
            }
            return reply (out, error ("No such route"), 404);
        }
    };

    void checkLoopcloud()
    {
        const auto folder = juce::File::createTempFile ("discover-loopcloud");
        juce::StringArray tokens;

        FakeLoopcloud fake;
        auto lc = std::make_unique<LoopcloudSource> ("", folder);
        fake.source = lc.get();
        lc->setTransportForTests ([&] (const juce::URL& u, const juce::String& b, juce::MemoryBlock& o) { return fake (u, b, o); });
        lc->setPollIntervalForTests (1);
        lc->onToken = [&] (const juce::String& t) { tokens.add (t); };

        // The first click asks for access, waits for the user, keeps the token.
        juce::Random rng (7);
        SearchOptions options;
        auto first = lc->random (DrumRole::kick, options, rng);
        check (first.ok() && first.value.isValid(), "Loopcloud: a random kick, once allowed",
               first.error ? first.error->message : juce::String());
        check (fake.calls["access"] == 1, "access is asked for once", juce::String (fake.calls["access"]));
        check (fake.noticeWhileAsking.contains ("Allow Kitbox"), "while it waits, the panel says what to do", fake.noticeWhileAsking);
        check (lc->getNotice().isEmpty(), "and stops saying it once answered");
        check (tokens == juce::StringArray { "t0k3n" }, "the token goes to the plugin to keep", tokens.joinIntoString (","));
        check (first.value.source == "loopcloud" && first.value.name.startsWith ("Hit") && ! first.value.name.endsWith (".wav"),
               "a library item becomes a sound, named without its extension", first.value.name);
        check (fake.queries[0] == LoopcloudSource::queryFor (DrumRole::kick, {}) && fake.queries[0].contains ("\"tag:One Shots\""),
               "searched by role, one-shots only", fake.queries[0]);

        // Every sound on the page but one in play: that one comes back.
        for (int n = 0; n < 12; ++n)
            if (n != 5)
                options.excludeIds.add (FakeLoopcloud::uuidFor (n));
        auto onlyOne = lc->random (DrumRole::kick, options, rng);
        check (onlyOne.ok() && onlyOne.value.id == FakeLoopcloud::uuidFor (5), "what is in play is not picked again",
               onlyOne.value.id);
        check (fake.calls["access"] == 1, "and the token is used, not asked for again");

        // Vary: nearest by Loopcloud's own analysis.
        SoundRef seed = first.value;
        seed.id = FakeLoopcloud::uuidFor (10);
        auto near = lc->similar (seed, DrumRole::kick, {}, 30);
        check (near.ok() && near.value.size() >= 2, "Loopcloud: neighbours computed from the analysis",
               near.error ? near.error->message : juce::String ((int) near.value.size()));
        if (near.value.size() >= 2)
        {
            juce::StringArray firstTwo { near.value[0].id, near.value[1].id };
            check (firstTwo.contains (FakeLoopcloud::uuidFor (9)) && firstTwo.contains (FakeLoopcloud::uuidFor (11)),
                   "the nearest to kick 10 are 9 and 11", firstTwo.joinIntoString (" "));
            check (near.value[0].distance <= near.value[1].distance, "nearest first");
        }
        juce::StringArray ids;
        for (auto& s : near.value)
            ids.add (s.id);
        check (! ids.contains (seed.id), "without the seed");
        check (! ids.contains (FakeLoopcloud::uuidFor (13)), "without what was never analysed");
        check (! ids.contains (FakeLoopcloud::uuidFor (17)), "without what is too long for the role");
        check (! ids.contains (FakeLoopcloud::uuidFor (99)), "without artwork");
        check (! ids.contains (FakeLoopcloud::uuidFor (98)), "without a kit's silent filler");
        check (! ids.contains (FakeLoopcloud::uuidFor (97)), "without what its name says is another drum");

        const auto infos = fake.calls["info"];
        lc->similar (seed, DrumRole::kick, {}, 30);
        check (fake.calls["info"] == infos, "a second Vary reads no analysis again", juce::String (fake.calls["info"] - infos));

        // The analyses outlive the session.
        {
            FakeLoopcloud fresh;
            LoopcloudSource again ("t0k3n", folder);
            fresh.source = &again;
            again.setTransportForTests ([&] (const juce::URL& u, const juce::String& b, juce::MemoryBlock& o) { return fresh (u, b, o); });
            auto later = again.similar (seed, DrumRole::kick, {}, 30);
            // All but kick 13's: what Loopcloud had not analysed is asked again.
            check (later.ok() && ! later.value.empty() && fresh.calls["info"] == 1,
                   "the next session finds the analyses on disk, and asks again about the one missing",
                   juce::String (fresh.calls["info"]));
            check (fresh.calls["access"] == 0, "and a kept token needs no new Allow");
        }

        // The audio, once.
        auto file = lc->fetch (first.value);
        check (file.ok() && file.value.getFileExtension() == ".wav" && file.value.loadFileAsString() == "RIFFfake",
               "the sound's audio lands as WAV", file.error ? file.error->message : juce::String());
        const auto contents = fake.calls["content"];
        lc->fetch (first.value);
        check (fake.calls["content"] == contents, "and is fetched once");

        // Revoked: the token goes, the next click asks again.
        fake.revoke = true;
        auto refused = lc->random (DrumRole::snare, {}, rng);
        check (refused.error && refused.error->httpStatus == 401, "a revoked token says so");
        check (tokens.size() == 2 && tokens[1].isEmpty(), "and is forgotten by the plugin too");
        fake.revoke = false;
        fake.pendingPolls = 0;
        auto allowedAgain = lc->random (DrumRole::snare, {}, rng);
        check (allowedAgain.ok() && fake.calls["access"] == 2, "the next click asks for access again",
               juce::String (fake.calls["access"]));

        // Denied, logged out, not running.
        {
            FakeLoopcloud other;
            other.answer = "denied";
            other.pendingPolls = 0;
            LoopcloudSource denied ("", folder);
            other.source = &denied;
            denied.setTransportForTests ([&] (const juce::URL& u, const juce::String& b, juce::MemoryBlock& o) { return other (u, b, o); });
            auto no = denied.random (DrumRole::kick, {}, rng);
            check (no.error && no.error->message.contains ("not allowed"), "Deny in Loopcloud's window says so",
                   no.error ? no.error->message : juce::String());

            other.state = "logged_out";
            auto out = denied.random (DrumRole::kick, {}, rng);
            check (out.error && out.error->message.contains ("log in"), "nobody logged in says log in",
                   out.error ? out.error->message : juce::String());

            other.running = false;
            auto down = denied.random (DrumRole::kick, {}, rng);
            check (down.error && down.error->message.contains ("not running"), "Loopcloud closed says start it",
                   down.error ? down.error->message : juce::String());
        }

        for (auto role : allRoles)
        {
            // Loopcloud answers a malformed query with nothing, which would read as an empty library.
            const auto q = LoopcloudSource::queryFor (role, {});
            int depth = 0, lowest = 0;
            for (auto c : q)
                lowest = std::min (lowest, depth += (c == '(') - (c == ')'));
            const auto quotes = q.length() - q.removeCharacters ("\"").length();
            check (depth == 0 && lowest == 0 && quotes % 2 == 0,
                   juce::String ("the ") + info (role).label + " query is well formed", q);
        }

        // Names from a probed library, where Loopcloud's machine tags put
        // them under the wrong pad.
        const struct { DrumRole role; const char* name; bool fits; } names[] = {
            { DrumRole::hatOpen,   "F9 TK Closed Hat 87.wav",           false },
            { DrumRole::hatClosed, "F9 TK Closed Hat 87.wav",           true  },
            { DrumRole::hatOpen,   "LCD2_OpenHH_84.wav",                true  },
            { DrumRole::hatClosed, "LCD2_OpenHH_84.wav",                false },
            { DrumRole::hatOpen,   "SC_HIHAT_03.wav",                   true  },   // says neither: the tag decides
            { DrumRole::hatClosed, "mHH Bro3.wav",                      true  },
            { DrumRole::tom,       "Synth_Bass_04d.wav",                false },
            { DrumRole::tom,       "Perc VD 35.wav",                    false },
            { DrumRole::cymbal,    "Clap Stargate.wav",                 false },
            { DrumRole::shaker,    "08_F9 Origins Mini Hat.wav",        false },
            { DrumRole::sub,       "Conga_DX808Ton_014x_D#2.wav",       false },
            { DrumRole::sub,       "F9 TK Ana Bass 5 F#2.wav",          true  },
            { DrumRole::clap,      "wasc_bonus_snare_noise.wav",        false },
            { DrumRole::rim,       "F9 TK Single Clap 15.wav",          false },
            { DrumRole::rim,       "wasc_sp12_perc_grimehat.wav",       false },
            { DrumRole::fx,        "F9 Zuess Complex Crash 12.wav",     false },
            { DrumRole::perc,      "F9 21CB Zap 7-F#2-127-2ZZN.wav",    false },
            { DrumRole::kick,      "Klp05Kik.wav",                      true  },
            { DrumRole::snare,     "SDClap_VinylMonkeyBizz.wav",        true  },
            { DrumRole::snare,     "TempleDrum_Vinyl_70s_5.wav",        true  },   // names no drum
        };
        for (const auto& n : names)
            check (LoopcloudSource::nameFits (n.role, n.name) == n.fits,
                   juce::String (n.name) + (n.fits ? " fits " : " does not fit ") + info (n.role).label);

        check (LoopcloudSource::queryFor (DrumRole::snare, "trap") == "(tag:Snare OR snare) AND (\"tag:trap\" OR \"trap\") AND \"tag:One Shots\"",
               "a style narrows by tag or name", LoopcloudSource::queryFor (DrumRole::snare, "trap"));

        lc.reset();
        folder.deleteRecursively();
    }

    void checkSourceSwitch()
    {
        Rig rig;
        rig.discovery->randomize();

        // Freesound's sounds have no neighbours in Loopcloud: after a switch,
        // Vary gives those pads a random sound of their role instead.
        auto other = std::make_shared<FakeSource> (rig.folder);
        other->name = "Other";
        rig.discovery->setSource (other);
        rig.discovery->vary();

        int similarCalls = 0;
        for (int pad = 0; pad < KitDiscovery::numPads; ++pad)
            similarCalls += other->calls ("similar:" + rig.discovery->getSound (pad).id);
        check (other->calls ("random") > 0 && similarCalls == 0,
               "Vary after a source switch: random for the other source's sounds",
               juce::String (other->calls ("random")) + " random");
        check (rig.discovery->getStatus().startsWith ("Variation: 16 of 16"), "and every pad still changes",
               rig.discovery->getStatus());
    }

    void checkForgetAndRoles()
    {
        Rig rig;
        rig.discovery->randomize();
        rig.discovery->forgetPad (2);
        rig.discovery->setRole (2, DrumRole::clap);
        rig.discovery->vary();
        check (rig.discovery->getSound (2).id.startsWith ("clap-"), "a forgotten pad gets a random sound of its new role",
               rig.discovery->getSound (2).id);

        rig.discovery->setRole (15, DrumRole::none);
        rig.loads = 0;
        rig.discovery->randomize();
        check (rig.loads == 15, "a pad without a role is left out", juce::String (rig.loads));
    }

    void checkState()
    {
        Rig rig;
        rig.discovery->randomize();
        rig.discovery->setLocked (7, true);
        rig.discovery->setRole (12, DrumRole::cymbal);
        rig.discovery->setAmount (0.8);
        rig.discovery->setStyle ("  lofi ");

        const auto xml = rig.discovery->toValueTree().toXmlString();

        Rig other;
        other.discovery->fromValueTree (juce::ValueTree::fromXml (xml));
        check (other.discovery->isLocked (7) && ! other.discovery->isLocked (6), "locks survive the session");
        check (other.discovery->getRole (12) == DrumRole::cymbal, "roles too");
        check (std::abs (other.discovery->getAmount() - 0.8) < 1.0e-9 && other.discovery->getStyle() == "lofi",
               "amount and style too");
        check (other.discovery->getSound (3) == rig.discovery->getSound (3)
                   && other.discovery->getSound (3).name == rig.discovery->getSound (3).name,
               "and every pad's sound, so Vary goes on from it");
        check (other.discovery->getHistorySize() == 0, "the history does not");
    }

    //==============================================================================
    int live()
    {
        auto source = std::make_shared<FreesoundSource> (
            juce::SystemStats::getEnvironmentVariable ("KITBOX_FREESOUND_KEY", "via-proxy"),
            juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("KitboxFreesoundLive"));

        std::printf ("Freesound, live\n");
        juce::Random rng;
        auto kick = source->random (DrumRole::kick, {}, rng);
        check (kick.ok() && kick.value.isValid(), "a random kick",
               kick.error ? kick.error->message : juce::String());
        if (! kick.ok())
            return 1;
        std::printf ("  random kick: %s (%s, %s, %.2f s)\n", kick.value.name.toRawUTF8(), kick.value.author.toRawUTF8(),
                     kick.value.license.toRawUTF8(), kick.value.duration);

        auto near = source->similar (kick.value, DrumRole::kick, {}, 10);
        check (near.ok() && ! near.value.empty(), "its neighbours", near.error ? near.error->message : juce::String());
        for (const auto& s : near.value)
            std::printf ("  near %.3f: %s\n", s.distance, s.name.toRawUTF8());

        auto file = source->fetch (kick.value);
        check (file.ok() && file.value.getSize() > 1000, "its preview downloads",
               file.error ? file.error->message : juce::String());

        std::printf ("\nRequests:\n%s\n", source->getLog()->getSummary().toRawUTF8());
        return 0;
    }
}

int main (int argc, char** argv)
{
    juce::MessageManager::getInstance();

    if (argc > 1 && juce::String (argv[1]) == "--live")
    {
        live();
    }
    else if (argc > 1 && juce::String (argv[1]) == "--loopcloud-name-fits")
    {
        // For Scripts/loopcloud_probe.py: reads "label<tab>file name" lines,
        // answers 1 where the plugin keeps the sound for that pad, 0 where not.
        char line[4096];
        while (std::fgets (line, sizeof (line), stdin) != nullptr)
        {
            const auto text = juce::String::fromUTF8 (line).trimEnd();
            const auto label = text.upToFirstOccurrenceOf ("\t", false, false);
            auto role = DrumRole::none;
            for (auto r : allRoles)
                if (label == info (r).label)
                    role = r;
            std::printf ("%d\n", role != DrumRole::none
                                     && LoopcloudSource::nameFits (role, text.fromFirstOccurrenceOf ("\t", false, false)) ? 1 : 0);
        }
        juce::MessageManager::deleteInstance();
        return 0;
    }
    else if (argc > 1 && juce::String (argv[1]) == "--loopcloud-queries")
    {
        // For Scripts/loopcloud_probe.py: the searches Discover sends, one role a line.
        for (auto role : allRoles)
            std::printf ("%s\t%s\n", info (role).label, LoopcloudSource::queryFor (role, {}).toRawUTF8());
        juce::MessageManager::deleteInstance();
        return 0;
    }
    else
    {
        std::printf ("Window...\n");      checkWindow();
        std::printf ("Random...\n");      checkRandom();
        std::printf ("Lock...\n");        checkLock();
        std::printf ("Vary...\n");        checkVary();
        std::printf ("History...\n");     checkHistory();
        std::printf ("Cache...\n");       checkCache();
        std::printf ("Failures...\n");    checkFailures();
        std::printf ("Freesound forms...\n"); checkFreesoundForms();
        std::printf ("Loopcloud...\n");  checkLoopcloud();
        std::printf ("Source switch...\n"); checkSourceSwitch();
        std::printf ("Roles...\n");       checkForgetAndRoles();
        std::printf ("State...\n");       checkState();
    }

    std::printf ("\n%d checks, %d failure(s)\n", checks, failures);
    juce::MessageManager::deleteInstance();
    return failures == 0 ? 0 : 1;
}
