//
//  FreesoundSource.cpp
//  Kitbox
//

#include "FreesoundSource.h"

#include <algorithm>

namespace discover
{
    namespace
    {
        const char* const fields = "id,name,username,license,duration,previews";

        juce::String licenseShort (const juce::String& license)
        {
            // The API names them ("Attribution", "Creative Commons 0") or, in
            // older records, links them.
            const auto l = license.toLowerCase();
            if (l.contains ("noncommercial") || l.contains ("by-nc"))  return "CC BY-NC";
            if (l.contains ("creative commons 0") || l.contains ("zero") || l.contains ("cc0")) return "CC0";
            if (l.contains ("attribution") || l.contains ("/by/"))     return "CC BY";
            return license;
        }
    }

    FreesoundSource::FreesoundSource (const juce::String& apiKey, const juce::File& cacheFolder)
        : key (apiKey.trim()), cache (cacheFolder)
    {
        cache.createDirectory();
        log.setCsvFile (cache.getChildFile ("api-log.csv"));
    }

    bool FreesoundSource::isReady (juce::String& why) const
    {
        const std::lock_guard<std::mutex> guard (lock);
        if (key.isEmpty())
        {
            why = "Freesound needs an API key (Settings > Freesound API Key)";
            return false;
        }
        return true;
    }

    void FreesoundSource::setApiKey (const juce::String& newKey)
    {
        {
            const std::lock_guard<std::mutex> guard (lock);
            key = newKey.trim();
        }
        similarForm = searchFull;
    }

    void FreesoundSource::setSimilaritySpace (const juce::String& newSpace)
    {
        {
            const std::lock_guard<std::mutex> guard (lock);
            space = newSpace;
        }
        similarForm = searchFull;   // another space, another chance for the full form
    }

    juce::String FreesoundSource::getSimilaritySpace() const
    {
        const std::lock_guard<std::mutex> guard (lock);
        return space;
    }

    juce::String FreesoundSource::filterFor (DrumRole role)
    {
        return "duration:[0.02 TO " + juce::String (info (role).maxSeconds, 1) + "]";
    }

    //==============================================================================
    FreesoundSource::Response FreesoundSource::get (const juce::String& operation, const juce::String& path,
                                                    const juce::StringPairArray& parameters)
    {
        juce::String token;
        {
            const std::lock_guard<std::mutex> guard (lock);
            token = key;
        }

        juce::URL url (juce::String (apiRoot) + path);
        for (const auto& name : parameters.getAllKeys())
            url = url.withParameter (name, parameters[name]);

        Response response;
        const auto started = juce::Time::getMillisecondCounterHiRes();

        auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                           .withExtraHeaders ("Authorization: Token " + token)
                           .withConnectionTimeoutMs (15000)
                           .withStatusCode (&response.status);

        juce::String body;
        if (transport)
            response.status = transport (url, body);
        else if (auto stream = url.createInputStream (options))
            body = stream->readEntireStreamAsString();
        else
            response.error = "No connection to freesound.org";

        log.add ({ juce::Time::getCurrentTime(), operation, response.status,
                   juce::Time::getMillisecondCounterHiRes() - started, (juce::int64) body.getNumBytesAsUTF8() });

        if (body.isNotEmpty())
            response.json = juce::JSON::parse (body);

        if (response.error.isEmpty() && (response.status < 200 || response.status >= 300))
        {
            const auto detail = response.json.getProperty ("detail", {}).toString();
            response.error = "Freesound: HTTP " + juce::String (response.status)
                           + (detail.isNotEmpty() ? " - " + detail : juce::String());
        }

        return response;
    }

    std::optional<SourceError> FreesoundSource::errorFrom (const Response& response)
    {
        if (response.error.isEmpty())
            return {};
        return SourceError { response.error, response.status };
    }

    std::vector<SoundRef> FreesoundSource::parseResults (const juce::var& json)
    {
        std::vector<SoundRef> sounds;
        if (const auto* results = json.getProperty ("results", {}).getArray())
        {
            for (const auto& r : *results)
            {
                SoundRef s;
                s.source     = "freesound";
                s.id         = r.getProperty ("id", {}).toString();
                s.name       = r.getProperty ("name", {}).toString();
                s.author     = r.getProperty ("username", {}).toString();
                s.license    = licenseShort (r.getProperty ("license", {}).toString());
                s.duration   = (double) r.getProperty ("duration", 0.0);
                s.distance   = (double) r.getProperty ("distance_to_target", -1.0);
                s.previewUrl = r.getProperty ("previews", {}).getProperty ("preview-hq-ogg", {}).toString();

                if (s.id.isNotEmpty() && s.previewUrl.isNotEmpty())
                    sounds.push_back (s);
            }
        }
        return sounds;
    }

    //==============================================================================
    Outcome<SoundRef> FreesoundSource::random (DrumRole role, const SearchOptions& options, juce::Random& rng)
    {
        const auto query = (juce::String (info (role).query) + " " + options.style).trim();

        int pages = 0;
        {
            const std::lock_guard<std::mutex> guard (lock);
            if (auto found = resultCounts.find (query); found != resultCounts.end())
                pages = juce::jlimit (1, maxRandomPages, (found->second + pageSize - 1) / pageSize);
        }

        // The first pick of a query learns how many results there are from
        // page 1; later ones draw from any of the first pages.
        const int page = pages > 0 ? 1 + rng.nextInt (pages) : 1;

        juce::StringPairArray p;
        p.set ("query", query);
        p.set ("filter", filterFor (role));
        p.set ("fields", fields);
        p.set ("page_size", juce::String (pageSize));
        p.set ("page", juce::String (page));

        const auto response = get ("random", "search/", p);
        if (auto error = errorFrom (response))
            return { {}, error };

        {
            const std::lock_guard<std::mutex> guard (lock);
            resultCounts[query] = (int) response.json.getProperty ("count", 0);
        }

        auto sounds = parseResults (response.json);
        sounds.erase (std::remove_if (sounds.begin(), sounds.end(),
                                      [&] (const SoundRef& s) { return options.excludeIds.contains (s.id); }),
                      sounds.end());

        if (sounds.empty())
            return { {}, SourceError { "Freesound found no " + juce::String (info (role).label)
                                       + (options.style.isNotEmpty() ? " for \"" + options.style + "\"" : juce::String()) } };

        return { sounds[(size_t) rng.nextInt ((int) sounds.size())], {} };
    }

    const char* FreesoundSource::similarFormName (int form)
    {
        switch (form)
        {
            case searchFull:          return "similar";
            case searchNoDistance:    return "similar-nodistance";
            case searchUnfiltered:    return "similar-unfiltered";
            case soundSimilar:        return "similar-sound";
            case soundSimilarDefault: return "similar-sound-default";
            default:                  break;
        }
        return "similar";
    }

    Outcome<std::vector<SoundRef>> FreesoundSource::similar (const SoundRef& seed, DrumRole role,
                                                             const SearchOptions& options, int count)
    {
        const auto maxSeconds = info (role).maxSeconds;
        std::optional<SourceError> lastError;

        for (int form = similarForm.load(); form < numSimilarForms; ++form)
        {
            // Without the server-side filter the role's long sounds come back
            // too; ask for more and drop them here.
            const bool filtered = form <= searchNoDistance;
            const int wanted = filtered ? count + 1 : count * 3 + 1;   // +1: the seed itself may come first

            juce::StringPairArray p;
            juce::String path = "search/";

            if (form <= searchUnfiltered)
            {
                p.set ("similar_to", seed.id);
                p.set ("similarity_space", getSimilaritySpace());
                if (filtered)
                {
                    if (options.style.isNotEmpty())
                        p.set ("query", options.style);
                    p.set ("filter", filterFor (role));
                }
            }
            else
            {
                path = "sounds/" + seed.id + "/similar/";
                if (form == soundSimilar)
                    p.set ("similarity_space", getSimilaritySpace());
            }

            p.set ("fields", form == searchFull ? juce::String (fields) + ",distance_to_target" : juce::String (fields));
            p.set ("page_size", juce::String (juce::jlimit (1, 150, wanted)));

            const auto response = get (similarFormName (form), path, p);

            if (auto error = errorFrom (response))
            {
                // A server error is the service failing on this form of the
                // question: step down to the next and stay there. Anything
                // else - the rate limit, a bad key, no connection - is not
                // about the form.
                if (response.status >= 500 && form + 1 < numSimilarForms)
                {
                    auto expected = form;
                    similarForm.compare_exchange_strong (expected, form + 1);
                    lastError = error;
                    continue;
                }
                return { {}, error };
            }

            auto sounds = parseResults (response.json);
            sounds.erase (std::remove_if (sounds.begin(), sounds.end(), [&] (const SoundRef& s)
                                          {
                                              return s.id == seed.id || options.excludeIds.contains (s.id)
                                                  || (! filtered && (s.duration < 0.02 || s.duration > maxSeconds));
                                          }),
                          sounds.end());

            if ((int) sounds.size() > count)
                sounds.resize ((size_t) count);

            return { sounds, {} };
        }

        return { {}, lastError };
    }

    Outcome<juce::File> FreesoundSource::fetch (const SoundRef& sound)
    {
        // One folder per sound, the file named after the sound: the pad shows
        // the file's name.
        auto name = juce::File::createLegalFileName (sound.name.upToLastOccurrenceOf (".", false, false).trim());
        if (name.isEmpty())
            name = sound.id;

        const auto file = cache.getChildFile (sound.id).getChildFile (name + ".ogg");
        if (file.existsAsFile() && file.getSize() > 0)
            return { file, {} };

        const auto started = juce::Time::getMillisecondCounterHiRes();
        int status = 0;
        juce::MemoryBlock data;

        auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                           .withConnectionTimeoutMs (15000)
                           .withStatusCode (&status);

        if (auto stream = juce::URL (sound.previewUrl).createInputStream (options))
            stream->readIntoMemoryBlock (data);

        log.add ({ juce::Time::getCurrentTime(), "preview", status,
                   juce::Time::getMillisecondCounterHiRes() - started, (juce::int64) data.getSize() });

        if (status < 200 || status >= 300 || data.getSize() == 0)
            return { {}, SourceError { "Preview download failed (HTTP " + juce::String (status) + ")", status } };

        file.getParentDirectory().createDirectory();
        const auto temporary = file.getSiblingFile (file.getFileName() + ".part");
        if (! temporary.replaceWithData (data.getData(), data.getSize()) || ! temporary.moveFileTo (file))
            return { {}, SourceError { "Could not write " + file.getFullPathName() } };

        return { file, {} };
    }
}
