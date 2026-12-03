//
//  KitDiscovery.cpp
//  Kitbox
//

#include "KitDiscovery.h"

#include <algorithm>

namespace discover
{
    KitDiscovery::KitDiscovery (PadLoader loaderToUse, Runner runnerToUse)
        : loader (std::move (loaderToUse)), runner (std::move (runnerToUse))
    {
        for (int pad = 0; pad < numPads; ++pad)
            pads[(size_t) pad].role = defaultRole (pad);

        if (! runner)
        {
            runner = [this] (std::function<void()> workIn, std::function<void()> doneIn)
            {
                workers.addJob ([work = std::move (workIn), done = std::move (doneIn), flag = alive]
                {
                    work();
                    juce::MessageManager::callAsync ([done, flag]
                    {
                        if (*flag)
                            done();
                    });
                });
            };
        }
    }

    KitDiscovery::~KitDiscovery()
    {
        *alive = false;
        workers.removeAllJobs (true, 10000);
        padWorkers.removeAllJobs (true, 10000);
    }

    void KitDiscovery::setSource (std::shared_ptr<SampleSource> newSource)
    {
        source = std::move (newSource);
        {
            const std::lock_guard<std::mutex> guard (cacheLock);
            neighbourCache.clear();
        }
        sendChangeMessage();
    }

    //==============================================================================
    void KitDiscovery::randomize()
    {
        std::vector<int> todo;
        for (int pad = 0; pad < numPads; ++pad)
            if (! pads[(size_t) pad].locked && pads[(size_t) pad].role != DrumRole::none)
                todo.push_back (pad);
        run (todo, false, "Random kit");
    }

    void KitDiscovery::vary()
    {
        std::vector<int> todo;
        for (int pad = 0; pad < numPads; ++pad)
            if (! pads[(size_t) pad].locked && pads[(size_t) pad].role != DrumRole::none)
                todo.push_back (pad);
        run (todo, true, "Variation");
    }

    void KitDiscovery::randomizePad (int pad)
    {
        if (pad >= 0 && pad < numPads && pads[(size_t) pad].role != DrumRole::none)
            run ({ pad }, false, "Random pad");
    }

    void KitDiscovery::varyPad (int pad)
    {
        if (pad >= 0 && pad < numPads && pads[(size_t) pad].role != DrumRole::none)
            run ({ pad }, true, "Similar pad");
    }

    int KitDiscovery::windowFor (double amountToUse, int available)
    {
        if (available <= 0)
            return 0;
        const auto a = juce::jlimit (0.0, 1.0, amountToUse);
        return juce::jlimit (1, available, 1 + juce::roundToInt (a * (available - 1)));
    }

    juce::StringArray KitDiscovery::idsInPlay() const
    {
        juce::StringArray ids (recentIds);
        for (const auto& pad : pads)
            if (pad.sound.isValid())
                ids.addIfNotAlreadyThere (pad.sound.id);
        return ids;
    }

    //==============================================================================
    void KitDiscovery::run (std::vector<int> padsToChange, bool similar, const juce::String& verb)
    {
        if (busy)
            return;

        juce::String why;
        if (source == nullptr)
            why = "No sample source";
        else if (! source->isReady (why) && why.isEmpty())
            why = source->getName() + " is not ready";

        if (why.isNotEmpty())
        {
            status = why;
            sendChangeMessage();
            return;
        }

        if (padsToChange.empty())
        {
            status = "Every pad is locked";
            sendChangeMessage();
            return;
        }

        auto jobs = std::make_shared<std::vector<Job>>();
        for (auto pad : padsToChange)
        {
            const auto& p = pads[(size_t) pad];
            // A sound from another source has no neighbours in this one: that pad
            // gets a random sound of its role instead.
            const bool fromHere = p.sound.isValid() && p.sound.source == source->getId();
            jobs->push_back ({ pad, p.role, amount, similar && fromHere, p.sound, rng.nextInt64(), {}, {}, {} });
        }

        SearchOptions options;
        options.style = style;
        options.excludeIds = idsInPlay();

        busy = true;
        status = verb + juce::String::fromUTF8 ("\xe2\x80\xa6");
        sendChangeMessage();

        const auto started = juce::Time::getMillisecondCounterHiRes();
        auto src = source;

        runner ([this, jobs, src, options]
                {
                    parallelFor ((int) jobs->size(), [this, jobs, src, options] (int i)
                    {
                        runJob ((*jobs)[(size_t) i], *src, options);
                    });
                },
                [this, jobs, verb, started]
                {
                    finish (*jobs, verb, (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0);
                });
    }

    void KitDiscovery::parallelFor (int count, const std::function<void (int)>& work)
    {
        if (count <= 0)
            return;

        std::atomic<int> remaining { count };
        juce::WaitableEvent allDone;

        for (int i = 0; i < count; ++i)
            padWorkers.addJob ([&, i]
            {
                work (i);
                if (--remaining == 0)
                    allDone.signal();
            });

        allDone.wait (-1);
    }

    std::vector<SoundRef> KitDiscovery::neighbours (SampleSource& src, const SoundRef& seed, DrumRole role,
                                                    const SearchOptions& options, std::optional<SourceError>& error)
    {
        const auto key = seed.source + ":" + seed.id + "|" + info (role).id + "|" + options.style;
        {
            const std::lock_guard<std::mutex> guard (cacheLock);
            if (auto found = neighbourCache.find (key); found != neighbourCache.end())
                return found->second;
        }

        // Asked without the exclusions, so the cached list serves later
        // variations whose kit is different; exclusions are applied after.
        SearchOptions plain;
        plain.style = options.style;
        auto outcome = src.similar (seed, role, plain, neighbourCount);

        if (! outcome.ok())
        {
            error = outcome.error;
            return {};
        }

        const std::lock_guard<std::mutex> guard (cacheLock);
        neighbourCache[key] = outcome.value;
        return outcome.value;
    }

    void KitDiscovery::runJob (Job& job, SampleSource& src, const SearchOptions& options)
    {
        juce::Random dice (job.diceSeed);
        const auto role = job.role;
        std::vector<SoundRef> candidates;

        if (job.similar)
        {
            auto list = neighbours (src, job.seed, role, options, job.error);
            list.erase (std::remove_if (list.begin(), list.end(), [&] (const SoundRef& s)
                        {
                            return s == job.seed || options.excludeIds.contains (s.id);
                        }),
                        list.end());

            if (! list.empty())
            {
                const auto window = windowFor (job.amount, (int) list.size());
                const auto first = dice.nextInt (window);
                candidates.push_back (list[(size_t) first]);
                // Fallbacks if a download fails: the rest of the window.
                for (int i = 0; i < window && candidates.size() < 3; ++i)
                    if (i != first)
                        candidates.push_back (list[(size_t) i]);
            }
            else if (job.error)
            {
                return;
            }
        }

        // Random, or a variation without neighbours (the service found none
        // left after the exclusions): a random sound of the role.
        for (int attempt = 0; candidates.empty() && attempt < 2; ++attempt)
        {
            auto outcome = src.random (role, options, dice);
            if (outcome.ok() && outcome.value.isValid())
                candidates.push_back (outcome.value);
            else if (! outcome.ok())
                job.error = outcome.error;
        }

        for (const auto& candidate : candidates)
        {
            auto file = src.fetch (candidate);
            if (file.ok() && file.value.existsAsFile())
            {
                job.sound = candidate;
                job.file = file.value;
                job.error.reset();
                return;
            }
            job.error = file.error ? file.error : std::optional<SourceError> (SourceError { "Download failed" });
        }

        if (! job.error)
            job.error = SourceError { "No " + juce::String (info (role).label) + " found" };
    }

    void KitDiscovery::finish (std::vector<Job>& jobs, const juce::String& verb, double seconds)
    {
        busy = false;

        // The kit as it was, so the first step can be undone - when it held
        // anything Discover could bring back.
        if (history.empty() && std::any_of (pads.begin(), pads.end(), [] (const Pad& p) { return p.sound.isValid() && p.file.existsAsFile(); }))
            pushHistory();

        int changed = 0;
        std::optional<SourceError> firstError;

        for (auto& job : jobs)
        {
            if (job.sound.isValid())
            {
                auto& pad = pads[(size_t) job.pad];
                pad.sound = job.sound;
                pad.file = job.file;
                loader (job.pad, job.file);
                recentIds.add (job.sound.id);
                ++changed;
            }
            else if (job.error && ! firstError)
            {
                firstError = job.error;
            }
        }

        while (recentIds.size() > 64)
            recentIds.remove (0);

        if (changed > 0)
            pushHistory();

        status = verb + ": " + juce::String (changed) + " of " + juce::String ((int) jobs.size()) + " pads in "
               + juce::String (seconds, 1) + " s";

        if (firstError)
            status << " - " << (firstError->httpStatus == 429 ? juce::String ("rate limit reached, wait a moment")
                                                              : firstError->message);

        sendChangeMessage();
    }

    //==============================================================================
    void KitDiscovery::pushHistory()
    {
        Snapshot snapshot;
        for (int pad = 0; pad < numPads; ++pad)
        {
            snapshot.sounds[(size_t) pad] = pads[(size_t) pad].sound;
            snapshot.files[(size_t) pad] = pads[(size_t) pad].file;
        }

        // A new step after going back drops the steps that were ahead.
        history.resize ((size_t) (historyIndex + 1));
        history.push_back (std::move (snapshot));

        if ((int) history.size() > maxHistory)
            history.erase (history.begin());

        historyIndex = (int) history.size() - 1;
    }

    void KitDiscovery::back()
    {
        if (! busy && canGoBack())
            restore (historyIndex - 1);
    }

    void KitDiscovery::forward()
    {
        if (! busy && canGoForward())
            restore (historyIndex + 1);
    }

    void KitDiscovery::restore (int index)
    {
        historyIndex = index;
        const auto& snapshot = history[(size_t) index];
        int changed = 0;

        for (int pad = 0; pad < numPads; ++pad)
        {
            auto& current = pads[(size_t) pad];
            const auto& sound = snapshot.sounds[(size_t) pad];
            const auto& file = snapshot.files[(size_t) pad];

            if (current.locked || ! sound.isValid() || sound == current.sound || ! file.existsAsFile())
                continue;

            current.sound = sound;
            current.file = file;
            loader (pad, file);
            ++changed;
        }

        status = "Kit " + juce::String (historyIndex + 1) + " of " + juce::String ((int) history.size())
               + " (" + juce::String (changed) + " pads changed)";
        sendChangeMessage();
    }

    //==============================================================================
    void KitDiscovery::setRole (int pad, DrumRole role)
    {
        pads[(size_t) pad].role = role;
        sendChangeMessage();
    }

    void KitDiscovery::setLocked (int pad, bool shouldLock)
    {
        pads[(size_t) pad].locked = shouldLock;
        sendChangeMessage();
    }

    void KitDiscovery::forgetPad (int pad)
    {
        if (pad < 0 || pad >= numPads)
            return;
        pads[(size_t) pad].sound = {};
        pads[(size_t) pad].file = juce::File();
        sendChangeMessage();
    }

    void KitDiscovery::swapPads (int a, int b)
    {
        if (a == b || a < 0 || b < 0 || a >= numPads || b >= numPads)
            return;
        std::swap (pads[(size_t) a], pads[(size_t) b]);
        for (auto& snapshot : history)
        {
            std::swap (snapshot.sounds[(size_t) a], snapshot.sounds[(size_t) b]);
            std::swap (snapshot.files[(size_t) a], snapshot.files[(size_t) b]);
        }
        sendChangeMessage();
    }

    void KitDiscovery::setAmount (double newAmount)
    {
        amount = juce::jlimit (0.0, 1.0, newAmount);
    }

    void KitDiscovery::setStyle (const juce::String& newStyle)
    {
        style = newStyle.trim();
    }

    juce::ValueTree KitDiscovery::toValueTree() const
    {
        juce::ValueTree tree (treeType);
        tree.setProperty ("amount", amount, nullptr);
        tree.setProperty ("style", style, nullptr);

        for (int pad = 0; pad < numPads; ++pad)
        {
            const auto& p = pads[(size_t) pad];
            juce::ValueTree child ("Pad");
            child.setProperty ("index", pad, nullptr);
            child.setProperty ("role", info (p.role).id, nullptr);
            child.setProperty ("locked", p.locked, nullptr);
            if (p.sound.isValid())
                child.appendChild (p.sound.toValueTree(), nullptr);
            tree.appendChild (child, nullptr);
        }
        return tree;
    }

    void KitDiscovery::fromValueTree (const juce::ValueTree& tree)
    {
        if (! tree.hasType (treeType))
            return;

        amount = juce::jlimit (0.0, 1.0, (double) tree.getProperty ("amount", 0.35));
        style = tree.getProperty ("style").toString();

        for (const auto& child : tree)
        {
            const int pad = child.getProperty ("index", -1);
            if (pad < 0 || pad >= numPads)
                continue;

            auto& p = pads[(size_t) pad];
            p.role = roleFromId (child.getProperty ("role").toString());
            p.locked = child.getProperty ("locked", false);
            p.sound = SoundRef::fromValueTree (child.getChildWithName ("Sound"));
            p.file = juce::File();
        }

        history.clear();
        historyIndex = -1;
        sendChangeMessage();
    }
}
