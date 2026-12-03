//
//  SampleSource.h
//  Kitbox
//
//  The one seam between Discover and a sample service. Everything Discover
//  needs from a catalogue is three calls: a random sound for a role, the
//  sounds nearest to one it already has, and the audio of a sound on disk.
//  Freesound is the first backend behind it; the Loopcloud Open API is meant
//  to be the second, and whatever has to change in the controller to fit it
//  is a finding about that API, not about this plugin.
//
//  All three calls block and are made from worker threads, never from the
//  message or audio thread. An implementation must be safe to call from
//  several workers at once.
//

#pragma once

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>

#include "DrumRole.h"

#include <optional>
#include <vector>

namespace discover
{
    /** A sound in a catalogue, as much as the panel shows and a session keeps. */
    struct SoundRef
    {
        juce::String source;      // "freesound", "loopcloud", "fake"...
        juce::String id;          // the catalogue's own id, kept as text
        juce::String name;
        juce::String author;
        juce::String license;
        juce::String previewUrl;
        double duration = 0.0;
        double distance = -1.0;   // to the seed of a similarity search; -1 for none

        bool isValid() const noexcept { return id.isNotEmpty(); }
        bool operator== (const SoundRef& other) const noexcept { return source == other.source && id == other.id; }

        juce::ValueTree toValueTree() const
        {
            juce::ValueTree tree ("Sound");
            tree.setProperty ("source", source, nullptr);
            tree.setProperty ("id", id, nullptr);
            tree.setProperty ("name", name, nullptr);
            tree.setProperty ("author", author, nullptr);
            tree.setProperty ("license", license, nullptr);
            tree.setProperty ("preview", previewUrl, nullptr);
            tree.setProperty ("duration", duration, nullptr);
            return tree;
        }

        static SoundRef fromValueTree (const juce::ValueTree& tree)
        {
            SoundRef s;
            s.source     = tree.getProperty ("source").toString();
            s.id         = tree.getProperty ("id").toString();
            s.name       = tree.getProperty ("name").toString();
            s.author     = tree.getProperty ("author").toString();
            s.license    = tree.getProperty ("license").toString();
            s.previewUrl = tree.getProperty ("preview").toString();
            s.duration   = (double) tree.getProperty ("duration", 0.0);
            return s;
        }
    };

    /** What a search may be narrowed by, beyond the role. */
    struct SearchOptions
    {
        juce::String style;              // free words, e.g. "808", "lofi", "acoustic"
        juce::StringArray excludeIds;    // already on a pad or just heard
    };

    /** A failed call: the text for the status line. */
    struct SourceError
    {
        juce::String message;
        int httpStatus = 0;              // 429 is the rate limit
    };

    template <typename T>
    struct Outcome
    {
        T value {};
        std::optional<SourceError> error;
        bool ok() const noexcept { return ! error.has_value(); }
    };

    class SampleSource
    {
    public:
        virtual ~SampleSource() = default;

        virtual juce::String getName() const = 0;

        /** What SoundRef::source says for this source's sounds. */
        virtual juce::String getId() const { return getName().toLowerCase(); }

        /** Something the user has to do while a call waits - "answer
            Loopcloud's window" - or empty. Read from the message thread. */
        virtual juce::String getNotice() const { return {}; }

        /** The requests made, timed; nullptr for a source that keeps none. */
        virtual class ApiLog* getLog() { return nullptr; }

        /** The service's limit on requests a minute, 0 for none known. */
        virtual int getRequestLimitPerMinute() const { return 0; }

        /** False until the backend has what it needs to talk to its service
            (a key, a login); `why` says what is missing. */
        virtual bool isReady (juce::String& why) const = 0;

        /** One sound for the role, picked at random from the catalogue. */
        virtual Outcome<SoundRef> random (DrumRole role, const SearchOptions& options, juce::Random& rng) = 0;

        /** Up to `count` sounds nearest to `seed`, nearest first, without the
            seed itself and without `options.excludeIds`. */
        virtual Outcome<std::vector<SoundRef>> similar (const SoundRef& seed, DrumRole role,
                                                        const SearchOptions& options, int count) = 0;

        /** The sound's audio as a file on disk, downloading it if needed. */
        virtual Outcome<juce::File> fetch (const SoundRef& sound) = 0;
    };
}
