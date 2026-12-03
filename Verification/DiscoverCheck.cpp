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

        juce::String getName() const override { return "Fake"; }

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

        std::printf ("\nRequests:\n%s\n", source->getLog().getSummary().toRawUTF8());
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
        std::printf ("Roles...\n");       checkForgetAndRoles();
        std::printf ("State...\n");       checkState();
    }

    std::printf ("\n%d checks, %d failure(s)\n", checks, failures);
    juce::MessageManager::deleteInstance();
    return failures == 0 ? 0 : 1;
}
