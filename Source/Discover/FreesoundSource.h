//
//  FreesoundSource.h
//  Kitbox
//
//  Discover's first backend: the Freesound APIv2 (freesound.org/docs/api).
//
//    random    GET /apiv2/search/?query=<role terms> <style>&filter=duration:[...]
//              a random page of the results, a random sound from it
//    similar   GET /apiv2/search/?similar_to=<id>&similarity_space=<space>
//              the same filter; results come nearest first with
//              distance_to_target. Where the service answers that with a
//              server error, the next simpler form is tried and kept: without
//              the distance field, without the filter (Discover filters by
//              duration itself), the sound's own /similar/ resource, and that
//              in the default space. The log names the form that answered.
//    fetch     the sound's preview (preview-hq-ogg, ~192 kbps) from Freesound's
//              CDN into a cache folder. Previews need no OAuth login and do not
//              count against the 500 original downloads a day.
//
//  Token authentication: the API key goes in an "Authorization: Token" header.
//  The service allows 60 requests a minute and 2000 a day; a 429 comes back
//  as a SourceError with httpStatus 429.
//

#pragma once

#include "ApiLog.h"
#include "SampleSource.h"

#include <atomic>
#include <functional>
#include <map>
#include <mutex>

namespace discover
{
    class FreesoundSource : public SampleSource
    {
    public:
        FreesoundSource (const juce::String& apiKey, const juce::File& cacheFolder);

        juce::String getName() const override { return "Freesound"; }
        bool isReady (juce::String& why) const override;

        Outcome<SoundRef> random (DrumRole role, const SearchOptions& options, juce::Random& rng) override;
        Outcome<std::vector<SoundRef>> similar (const SoundRef& seed, DrumRole role,
                                                const SearchOptions& options, int count) override;
        Outcome<juce::File> fetch (const SoundRef& sound) override;

        void setApiKey (const juce::String& key);

        /** "laion_clap" (default: acoustic and semantic) or "freesound_classic"
            (low-level audio features). */
        void setSimilaritySpace (const juce::String& space);
        juce::String getSimilaritySpace() const;

        ApiLog* getLog() override { return &log; }
        int getRequestLimitPerMinute() const override { return 60; }

        static constexpr const char* apiRoot = "https://freesound.org/apiv2/";
        static constexpr int pageSize = 50;
        static constexpr int maxRandomPages = 20;   // deeper pages rank too far from the role

        /** The filter for a role's one-shots, as sent. For the tests. */
        static juce::String filterFor (DrumRole role);

    private:
        struct Response
        {
            int status = 0;
            juce::var json;
            juce::String error;
        };

        Response get (const juce::String& operation, const juce::String& path,
                      const juce::StringPairArray& parameters);

        /** The forms of a similarity request, fullest first. */
        enum SimilarForm { searchFull, searchNoDistance, searchUnfiltered, soundSimilar, soundSimilarDefault, numSimilarForms };
        static const char* similarFormName (int form);
        static std::vector<SoundRef> parseResults (const juce::var& json);
        static std::optional<SourceError> errorFrom (const Response& response);

        juce::String key, space { "laion_clap" };
        juce::File cache;
        ApiLog log;

        mutable std::mutex lock;
        std::map<juce::String, int> resultCounts;   // by query: how many pages a random pick may draw from
        // Measured 2026-12-03 (Scripts/freesound_probe.sh): Freesound answers
        // similar_to with a filter by HTTP 500, in both spaces, and without
        // one fine. So Vary starts without the filter; the fuller forms stay
        // in the ladder for when the service is asked again.
        static constexpr int firstSimilarForm = searchUnfiltered;
        std::atomic<int> similarForm { firstSimilarForm };

    public:
        /** For the log and the tests: the form Vary currently asks in. */
        int getSimilarForm() const noexcept { return similarForm.load(); }

        /** For the tests: answers in place of the network. Gets the full URL,
            fills the body, returns the HTTP status. */
        using Transport = std::function<int (const juce::URL& url, juce::String& body)>;
        void setTransportForTests (Transport t) { transport = std::move (t); }
        void setSimilarFormForTests (int form) { similarForm = form; }

    private:
        Transport transport;
    };
}
