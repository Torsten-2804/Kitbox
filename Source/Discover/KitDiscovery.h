//
//  KitDiscovery.h
//  Kitbox
//
//  Random kits and variations of them, the idea behind XO's and Rando's dice:
//
//    Random   every unlocked pad gets a random sound of its role.
//    Vary     every unlocked pad gets a sound near the one it has now, found
//             by the source's similarity search. Amount sets how near: at 0
//             the nearest neighbour, at 1 anywhere in the neighbour list. A
//             variation of a variation keeps walking away from where it
//             started; History is the way back.
//    Lock     a locked pad is left alone by Random, Vary and History.
//
//  A whole kit lands at once: the pads are searched and downloaded in
//  parallel on workers, and only when every pad has its file does the
//  message thread hand them to the processor. A variation is heard as one
//  change, not as sixteen.
//
//  Threading: every public call is message thread only. The source is called
//  from the workers.
//

#pragma once

#include <juce_events/juce_events.h>

#include "SampleSource.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace discover
{
    class KitDiscovery : public juce::ChangeBroadcaster
    {
    public:
        static constexpr int numPads = 16;
        static constexpr int neighbourCount = 30;   // asked for per seed; the window is a part of it
        static constexpr int maxHistory = 64;

        /** Puts a file on a pad. The processor's loader in the plugin. */
        using PadLoader = std::function<void (int pad, const juce::File& file)>;

        /** Runs `work` off the message thread and `done` on it afterwards.
            The default uses a worker thread and MessageManager::callAsync;
            tests pass one that simply calls both. */
        using Runner = std::function<void (std::function<void()> work, std::function<void()> done)>;

        KitDiscovery (PadLoader loader, Runner runner = {});
        ~KitDiscovery() override;

        void setSource (std::shared_ptr<SampleSource> newSource);
        std::shared_ptr<SampleSource> getSource() const { return source; }

        //==============================================================================
        void randomize();
        void vary();
        void randomizePad (int pad);
        void varyPad (int pad);

        bool canGoBack() const noexcept    { return historyIndex > 0; }
        bool canGoForward() const noexcept { return historyIndex + 1 < (int) history.size(); }
        void back();
        void forward();
        int getHistoryIndex() const noexcept { return historyIndex; }
        int getHistorySize() const noexcept  { return (int) history.size(); }

        bool isBusy() const noexcept { return busy; }

        /** What the status line says: the last operation's outcome and timing,
            or why nothing can happen yet. */
        juce::String getStatus() const { return status; }

        //==============================================================================
        DrumRole getRole (int pad) const          { return pads[(size_t) pad].role; }
        void setRole (int pad, DrumRole role);
        bool isLocked (int pad) const             { return pads[(size_t) pad].locked; }
        void setLocked (int pad, bool shouldLock);
        const SoundRef& getSound (int pad) const  { return pads[(size_t) pad].sound; }

        /** The pad was filled from elsewhere (a drop, a kit): it no longer holds
            a discovered sound, so Vary treats it as empty. */
        void forgetPad (int pad);

        /** Two pads exchange places: role, lock and sound go with them. */
        void swapPads (int a, int b);

        double getAmount() const noexcept { return amount; }
        void setAmount (double newAmount);
        juce::String getStyle() const { return style; }
        void setStyle (const juce::String& newStyle);

        /** Roles, locks, sounds, amount and style - what a session keeps. The
            history is for this sitting only. */
        juce::ValueTree toValueTree() const;
        void fromValueTree (const juce::ValueTree& tree);
        static constexpr const char* treeType = "Discover";

        /** For the tests: the window of neighbours Vary picks from. */
        static int windowFor (double amount, int available);

        /** For the tests: seeds the dice. */
        void setSeed (juce::int64 seed) { rng.setSeed (seed); }

    private:
        struct Pad
        {
            DrumRole role = DrumRole::none;
            bool locked = false;
            SoundRef sound;
            juce::File file;
        };

        struct Job
        {
            int pad;
            DrumRole role;
            double amount;
            bool similar;           // vary from `seed`; else random
            SoundRef seed;
            juce::int64 diceSeed;
            // Out
            SoundRef sound;
            juce::File file;
            std::optional<SourceError> error;
        };

        struct Snapshot
        {
            std::array<SoundRef, numPads> sounds;
            std::array<juce::File, numPads> files;
        };

        void run (std::vector<int> padsToChange, bool similar, const juce::String& verb);
        void runJob (Job& job, SampleSource& src, const SearchOptions& options);
        void finish (std::vector<Job>& jobs, const juce::String& verb, double seconds);
        void restore (int index);
        void pushHistory();
        juce::StringArray idsInPlay() const;
        void parallelFor (int count, const std::function<void (int)>& work);

        std::vector<SoundRef> neighbours (SampleSource& src, const SoundRef& seed, DrumRole role,
                                          const SearchOptions& options, std::optional<SourceError>& error);

        PadLoader loader;
        Runner runner;
        std::shared_ptr<SampleSource> source;

        std::array<Pad, numPads> pads;
        double amount = 0.35;
        juce::String style;

        std::vector<Snapshot> history;
        int historyIndex = -1;
        juce::StringArray recentIds;   // just heard: a variation does not bring them straight back

        bool busy = false;
        juce::String status;
        juce::Random rng;

        // Neighbour lists by seed, role and style: Vary from the same sound
        // asks the service once.
        std::mutex cacheLock;
        std::map<juce::String, std::vector<SoundRef>> neighbourCache;

        juce::ThreadPool workers { 1 };
        juce::ThreadPool padWorkers { 4 };
        std::shared_ptr<bool> alive = std::make_shared<bool> (true);

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KitDiscovery)
    };
}
