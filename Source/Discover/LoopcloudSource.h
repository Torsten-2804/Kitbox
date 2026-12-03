//
//  LoopcloudSource.h
//  Kitbox
//
//  Discover's second backend: the Loopcloud Local API (v1.0), served by the
//  Loopcloud app itself on http://127.0.0.1:45758/open/v1 while it runs.
//
//    access    POST /access/request, then GET /access/request/<id> until the
//              user answers Loopcloud's Allow window. The token comes once and
//              is kept by the plugin (onToken); a 401 later means it was
//              revoked, and the next call asks again.
//    random    GET /search?query=<role tags> AND "tag:One Shots"&randomSeed=n
//              a random order of the user's library; a sound from page 0.
//    similar   The API has no similarity search (v1.0). Discover makes one:
//              a pool of the role's one-shots from the search, each one's
//              audio_ analysis from GET /item/<uuid>/info, and the nearest by
//              distance over those measures. Analyses are kept on disk, so a
//              role is read once per library, not once per click.
//    fetch     GET /item/<uuid>/content?wav=true: the full file when it is on
//              this machine, otherwise its preview, as WAV.
//
//  The API searches the user's own library only - what they bought, uploaded
//  or added from their folders - not the store. That is a finding, not a
//  choice made here.
//
//  Loopcloud keeps one search at a time per tool, so searches go through one
//  lock; info and content requests do not need it.
//

#pragma once

#include "ApiLog.h"
#include "SampleSource.h"

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>

namespace discover
{
    class LoopcloudSource : public SampleSource
    {
    public:
        /** `token` from an earlier approval, or empty. */
        LoopcloudSource (const juce::String& token, const juce::File& cacheFolder);

        juce::String getName() const override { return "Loopcloud"; }
        bool isReady (juce::String& why) const override;
        juce::String getNotice() const override;
        ApiLog* getLog() override { return &log; }

        Outcome<SoundRef> random (DrumRole role, const SearchOptions& options, juce::Random& rng) override;
        Outcome<std::vector<SoundRef>> similar (const SoundRef& seed, DrumRole role,
                                                const SearchOptions& options, int count) override;
        Outcome<juce::File> fetch (const SoundRef& sound) override;

        /** Called, from a worker, with a new token once the user allows the
            plugin, and with an empty one when Loopcloud no longer accepts it. */
        std::function<void (const juce::String& token)> onToken;

        static constexpr const char* apiRoot = "http://127.0.0.1:45758/open/v1/";
        static constexpr const char* toolName = "Kitbox";
        static constexpr int poolSize = 160;     // one-shots of a role Vary compares
        static constexpr int maxPoolPages = 12;

        /** The search a role starts from, as sent. For the tests and the probe. */
        static juce::String queryFor (DrumRole role, const juce::String& style);

        /** The measures Vary compares, from an item's attributes; empty when
            the item has not been analysed. */
        using Features = std::vector<double>;
        static Features featuresFrom (const juce::var& attributes);

        /** False when the file's name says it is another drum than `role`
            ("Closed Hat" found as an open hat). Loopcloud tags imported files
            by machine, and gets some wrong; where the name names a drum, the
            name wins. A name that names none leaves it to the tag. */
        static bool nameFits (DrumRole role, const juce::String& fileName);

        //==============================================================================
        /** For the tests: answers in place of the network. Gets the URL and
            the POST body (empty for a GET), fills the reply, returns the HTTP
            status - 0 for no answer at all. */
        using Transport = std::function<int (const juce::URL& url, const juce::String& postBody, juce::MemoryBlock& reply)>;
        void setTransportForTests (Transport t) { transport = std::move (t); }
        /** For the tests: how long to wait between asking whether the user has answered. */
        void setPollIntervalForTests (int ms) { pollMs = ms; }

    private:
        struct Response
        {
            int status = 0;
            juce::MemoryBlock data;
            juce::var json;
            juce::String error;
        };

        Response request (const juce::String& operation, const juce::String& path,
                          const juce::StringPairArray& parameters, const juce::String& postBody = {});
        std::optional<SourceError> errorFrom (const Response& response);

        /** A token Loopcloud accepts, asking the user for one if there is none. */
        std::optional<SourceError> ensureAccess();

        Response search (const juce::String& query, int page, juce::int64 randomSeed);
        static std::vector<SoundRef> parseItems (const juce::var& json);

        /** The role's pool of one-shots, read once a session. */
        Outcome<std::vector<SoundRef>> poolFor (DrumRole role, const juce::String& style);
        /** An item's measures, from the disk cache or its info. */
        Outcome<Features> featuresFor (const juce::String& uuid, double& duration);
        void loadFeatureCache();
        void storeFeatures (const juce::String& uuid, const Features& features, double duration);

        juce::String token;
        juce::File cache, featureFile;
        ApiLog log;
        Transport transport;
        int pollMs = 1000;

        mutable std::mutex lock;          // token, notice, pools, features
        std::mutex accessLock;            // one Allow window at a time
        std::mutex searchLock;            // one search at a time, as Loopcloud keeps them
        juce::String notice;

        std::map<juce::String, std::vector<SoundRef>> pools;   // by role and style
        struct Analysis { Features features; double duration = 0.0; };
        std::map<juce::String, Analysis> analyses;              // by uuid
    };
}
