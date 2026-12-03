//
//  LoopcloudSource.cpp
//  Kitbox
//

#include "LoopcloudSource.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace discover
{
    namespace
    {
        // The tags and words a role is found by. Loopcloud's Instruments tags, as a library carries them (seen with
        // Scripts/loopcloud_probe.py): "Closed Hi Hat", "Open Hi Hat", "Rim Shot",
        // "Effects"... A tag search seems to take in related tags too - a
        // search for Cymbal found hats - so roles that border on each other
        // shut the neighbours out by name. Words match file names, for the
        // user's own files, which have no tags.
        juce::String without (std::initializer_list<const char*> terms)
        {
            juce::String s;
            for (auto* t : terms)
                s << " AND (NOT " << t << ")";
            return s;
        }

        juce::String roleTerms (DrumRole role)
        {
            const auto closedHat = "\"tag:Closed Hi Hat\"", openHat = "\"tag:Open Hi Hat\"";
            switch (role)
            {
                case DrumRole::kick:      return "(tag:Kick OR kick)";
                case DrumRole::sub:       return "(((tag:808 OR 808)" + without ({ "tag:Tom", "tom", "tag:Snare", "tag:Clap", "tag:Cowbell",
                                                                                   closedHat, openHat, "hat", "hh", "tag:Cymbal" })
                                                 + ") OR tag:Sub OR \"tag:Synth Bass\")";
                case DrumRole::tom:       return "(tag:Tom OR tom)";
                case DrumRole::snare:     return "(tag:Snare OR snare)";
                case DrumRole::clap:      return "(tag:Clap OR tag:Snap OR clap)";
                // Words match inside names: "rim" alone found GrimeBass.
                case DrumRole::rim:       return "(\"tag:Rim Shot\" OR rimshot OR (rim" + without ({ "grime", "prime", "tag:Bass", "\"tag:Synth Bass\"" }) + "))";
                // "hh": Maschine's ClosedHH, OpenHH.
                case DrumRole::hatClosed: return "(" + juce::String (closedHat) + " OR ((hat OR hihat OR hh)"
                                                 + without ({ openHat, "open", "opn" }) + "))";
                case DrumRole::hatOpen:   return "(" + juce::String (openHat) + " OR ((hat OR hihat OR hh) AND (open OR opn)))";
                case DrumRole::cymbal:    return "((tag:Crash OR tag:Ride OR tag:Cymbal OR crash OR ride OR cymbal)"
                                                 + without ({ closedHat, openHat, "hat", "hh" }) + ")";
                case DrumRole::shaker:    return "(tag:Shaker OR tag:Tambourine OR shaker OR tamb)";
                case DrumRole::perc:      return "((tag:Percussion OR tag:Conga OR tag:Bongo OR tag:Cowbell OR perc)"
                                                 + without ({ "tag:Tom", "tom", "tag:Shaker", "shaker", "tag:Tambourine", "tamb",
                                                              "tag:Clap", "clap", "\"tag:Rim Shot\"", "rimshot" }) + ")";
                case DrumRole::fx:        return "(tag:Effects OR tag:Noise OR fx OR impact)";
                case DrumRole::none:      break;
            }
            return {};
        }

        // Kits carry silent files to fill a slot ("Empty.wav" in a probed
        // library); a pad should never land on one.
        bool isPlaceholder (const juce::String& fileName)
        {
            const auto base = juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension().trim();
            return base.equalsIgnoreCase ("empty") || base.equalsIgnoreCase ("silence") || base.equalsIgnoreCase ("blank");
        }

        // A file name's words: split at anything not a letter or digit, where
        // letters turn into digits, and at camel case - "SDClap_Vinyl" is SD,
        // Clap, Vinyl; "ClosedHH" Closed, HH; "Klp05Kik" Klp, 05, Kik.
        juce::StringArray wordsOf (const juce::String& name)
        {
            juce::StringArray words;
            juce::String word;
            const auto flush = [&] { if (word.isNotEmpty()) words.add (word.toLowerCase()); word.clear(); };
            for (int i = 0; i < name.length(); ++i)
            {
                const auto c = name[i];
                if (! juce::CharacterFunctions::isLetterOrDigit (c)) { flush(); continue; }
                if (word.isNotEmpty())
                {
                    const auto prev = word.getLastCharacter();
                    const auto next = i + 1 < name.length() ? name[i + 1] : juce::juce_wchar (0);
                    const bool digitTurn = juce::CharacterFunctions::isDigit (prev) != juce::CharacterFunctions::isDigit (c);
                    const bool camel = juce::CharacterFunctions::isUpperCase (c)
                                       && (juce::CharacterFunctions::isLowerCase (prev)
                                           || (juce::CharacterFunctions::isUpperCase (prev) && juce::CharacterFunctions::isLowerCase (next)));
                    if (digitTurn || camel)
                        flush();
                }
                word += juce::String::charToString (c);
            }
            flush();
            return words;
        }

        bool says (const juce::StringArray& words, std::initializer_list<const char*> vocabulary)
        {
            for (const auto& w : words)
                for (auto* v : vocabulary)
                {
                    const juce::String term (v);
                    if (w == term || (term.length() >= 4 && w.startsWith (term)))
                        return true;
                }
            return false;
        }

        /** The drums a name names. Hats count as open or closed only when the
            name says which; otherwise as both. */
        std::vector<DrumRole> drumsNamed (const juce::String& fileName)
        {
            const auto w = wordsOf (juce::File::createFileWithoutCheckingPath ("/" + fileName).getFileNameWithoutExtension());
            std::vector<DrumRole> named;
            const auto add = [&] (DrumRole r, std::initializer_list<const char*> v) { if (says (w, v)) named.push_back (r); };

            add (DrumRole::kick,   { "kick", "kik", "bd", "bassdrum" });
            add (DrumRole::sub,    { "sub", "bass" });
            add (DrumRole::snare,  { "snare", "snr", "sd" });
            add (DrumRole::clap,   { "clap", "clp", "snap" });
            add (DrumRole::rim,    { "rim", "rims", "rimshot", "sidestick" });
            add (DrumRole::tom,    { "tom", "toms", "tomtom" });
            add (DrumRole::cymbal, { "cymbal", "cym", "crash", "ride", "china", "splash" });
            add (DrumRole::shaker, { "shaker", "shk", "tamb", "maraca" });
            add (DrumRole::perc,   { "perc", "conga", "bongo", "cowbell", "clave", "woodblock", "tabla", "timbale", "agogo", "guiro" });
            add (DrumRole::fx,     { "fx", "sfx", "impact", "riser", "sweep", "zap", "laser", "noise" });

            if (says (w, { "hat", "hats", "hh", "hihat", "chh", "ohh" }))
            {
                const bool open = says (w, { "open", "opn", "op", "ohh" });
                const bool closed = says (w, { "closed", "cl", "chh" });
                if (open || ! closed) named.push_back (DrumRole::hatOpen);
                if (closed || ! open) named.push_back (DrumRole::hatClosed);
            }
            return named;
        }

        juce::String ownershipText (const juce::String& ownership)
        {
            if (ownership == "BoughtContent") return "bought";
            if (ownership == "UserContent")   return "your file";
            if (ownership == "CloudStorage")  return "cloud storage";
            return {};
        }

        double attribute (const juce::var& attributes, const char* name)
        {
            return attributes.getProperty (name, "0").toString().getDoubleValue();
        }
    }

    LoopcloudSource::LoopcloudSource (const juce::String& initialToken, const juce::File& cacheFolder)
        : token (initialToken.trim()), cache (cacheFolder), featureFile (cacheFolder.getChildFile ("analyses.csv"))
    {
        cache.createDirectory();
        log.setCsvFile (cache.getChildFile ("api-log.csv"));
        loadFeatureCache();
    }

    bool LoopcloudSource::isReady (juce::String&) const
    {
        // Access is asked for on the first click: Loopcloud shows its own
        // window, so there is nothing to set up beforehand.
        return true;
    }

    juce::String LoopcloudSource::getNotice() const
    {
        const std::lock_guard<std::mutex> guard (lock);
        return notice;
    }

    juce::String LoopcloudSource::queryFor (DrumRole role, const juce::String& style)
    {
        juce::String query = roleTerms (role);
        const auto words = style.trim();
        if (words.isNotEmpty())
            query << " AND (\"tag:" << words << "\" OR \"" << words << "\")";
        // Grouped from the right, as Loopcloud reads it: role AND (style AND one-shot).
        return query + " AND \"tag:One Shots\"";
    }

    bool LoopcloudSource::nameFits (DrumRole role, const juce::String& fileName)
    {
        const auto named = drumsNamed (fileName);
        return named.empty() || std::find (named.begin(), named.end(), role) != named.end();
    }

    LoopcloudSource::Features LoopcloudSource::featuresFrom (const juce::var& attributes)
    {
        if (attribute (attributes, "audio_analysisVersion") <= 0.0)
            return {};

        const auto logOf = [] (double v, double floor) { return std::log (std::max (v, 0.0) + floor); };

        // Brightness and spectrum, punch and attack, envelope, balance, width:
        // the measures that tell one kick from another by ear. Logs where the
        // ear hears ratios.
        return {
            logOf (attribute (attributes, "audio_spectralCentroid"), 1.0),
            logOf (attribute (attributes, "audio_rolloffLF"), 1.0),
            logOf (attribute (attributes, "audio_rolloffHF"), 1.0),
            attribute (attributes, "audio_thumpStrength"),
            attribute (attributes, "audio_transientStrength"),
            logOf (attribute (attributes, "audio_oneShotAttackTime"), 0.001),
            logOf (attribute (attributes, "audio_oneShotDecayTime"), 0.001),
            logOf (attribute (attributes, "audio_lengthExcludingSilence"), 0.001),
            attribute (attributes, "audio_bassProportion"),
            attribute (attributes, "audio_trebleProportion"),
            attribute (attributes, "audio_stereoWidth"),
            logOf (attribute (attributes, "audio_maximumRMS"), 0.0001)
        };
    }

    //==============================================================================
    LoopcloudSource::Response LoopcloudSource::request (const juce::String& operation, const juce::String& path,
                                                        const juce::StringPairArray& parameters, const juce::String& postBody)
    {
        juce::String bearer;
        {
            const std::lock_guard<std::mutex> guard (lock);
            bearer = token;
        }

        juce::URL url (juce::String (apiRoot) + path);
        for (const auto& name : parameters.getAllKeys())
            url = url.withParameter (name, parameters[name]);

        Response response;
        const auto started = juce::Time::getMillisecondCounterHiRes();

        if (transport)
        {
            response.status = transport (url, postBody, response.data);
        }
        else
        {
            juce::String headers;
            if (bearer.isNotEmpty())
                headers << "Authorization: Bearer " << bearer << "\r\n";

            const bool post = postBody.isNotEmpty();
            if (post)
                headers << "Content-Type: application/json\r\n";

            const auto target = post ? url.withPOSTData (postBody) : url;
            const auto options = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                     .withConnectionTimeoutMs (60000)   // a search waits for its page, content for a download
                                     .withStatusCode (&response.status)
                                     .withHttpRequestCmd (post ? "POST" : "GET")
                                     .withExtraHeaders (headers);

            if (auto stream = target.createInputStream (options))
                stream->readIntoMemoryBlock (response.data);
            else
                response.status = 0;
        }

        log.add ({ juce::Time::getCurrentTime(), operation, response.status,
                   juce::Time::getMillisecondCounterHiRes() - started, (juce::int64) response.data.getSize() });

        const auto text = response.data.toString();
        if (text.startsWithChar ('{') || text.startsWithChar ('['))
            response.json = juce::JSON::parse (text);

        if (response.status == 0)
            response.error = "Loopcloud is not running - start it, then try again";
        else if (response.status < 200 || response.status >= 300)
        {
            const auto detail = response.json.getProperty ("error", {}).toString();
            response.error = "Loopcloud: HTTP " + juce::String (response.status)
                           + (detail.isNotEmpty() ? " - " + detail : juce::String());
        }

        return response;
    }

    std::optional<SourceError> LoopcloudSource::errorFrom (const Response& response)
    {
        if (response.error.isEmpty())
            return {};

        if (response.status == 401)
        {
            // Revoked, or another account logged in: forget the token, and
            // the next click asks the user again.
            {
                const std::lock_guard<std::mutex> guard (lock);
                token.clear();
            }
            if (onToken)
                onToken ({});
            return SourceError { "Loopcloud no longer accepts Kitbox - click again to allow it", 401 };
        }

        return SourceError { response.error, response.status };
    }

    std::optional<SourceError> LoopcloudSource::ensureAccess()
    {
        const std::lock_guard<std::mutex> once (accessLock);
        {
            const std::lock_guard<std::mutex> guard (lock);
            if (token.isNotEmpty())
                return {};
        }

        const auto status = request ("status", "status", {});
        if (auto error = errorFrom (status))
            return error;

        const auto state = status.json.getProperty ("state", {}).toString();
        if (state == "logged_out")
            return SourceError { "Loopcloud is running, but nobody is logged in - log in to Loopcloud", 503 };
        if (state != "ready")
            return SourceError { "Loopcloud is still opening the library - try again in a moment", 503 };

        juce::DynamicObject::Ptr body = new juce::DynamicObject();
        body->setProperty ("name", toolName);
        const auto asked = request ("access", "access/request", {}, juce::JSON::toString (juce::var (body.get()), true));
        if (auto error = errorFrom (asked))
            return error;

        const auto id = asked.json.getProperty ("request", {}).toString();
        if (id.isEmpty())
            return SourceError { "Loopcloud did not take the request for access" };

        {
            const std::lock_guard<std::mutex> guard (lock);
            notice = "Allow Kitbox in Loopcloud's window";
        }

        std::optional<SourceError> outcome;
        const auto clearNotice = [this]
        {
            const std::lock_guard<std::mutex> guard (lock);
            notice.clear();
        };

        // Loopcloud gives the user two minutes; a little longer here.
        const auto deadline = juce::Time::getMillisecondCounter() + 130000u;
        for (;;)
        {
            const auto answer = request ("access", "access/request/" + id, {});
            if (auto error = errorFrom (answer))
            {
                outcome = error;
                break;
            }

            const auto said = answer.json.getProperty ("status", {}).toString();
            if (said == "approved")
            {
                const auto given = answer.json.getProperty ("token", {}).toString();
                {
                    const std::lock_guard<std::mutex> guard (lock);
                    token = given;
                }
                if (onToken)
                    onToken (given);
                break;
            }
            if (said == "denied")
            {
                outcome = SourceError { "Loopcloud: Kitbox was not allowed" };
                break;
            }
            if (said != "pending" || juce::Time::getMillisecondCounter() > deadline)
            {
                outcome = SourceError { "Loopcloud: nobody answered its window - click again" };
                break;
            }
            juce::Thread::sleep (pollMs);
        }

        clearNotice();
        return outcome;
    }

    //==============================================================================
    LoopcloudSource::Response LoopcloudSource::search (const juce::String& query, int page, juce::int64 randomSeed)
    {
        juce::StringPairArray p;
        p.set ("query", query);
        p.set ("page", juce::String (page));
        if (randomSeed >= 0)
            p.set ("randomSeed", juce::String (randomSeed));

        // One search per tool at a time: another would throw this one's pages away.
        const std::lock_guard<std::mutex> one (searchLock);
        return request ("search", "search", p);
    }

    std::vector<SoundRef> LoopcloudSource::parseItems (const juce::var& json)
    {
        std::vector<SoundRef> sounds;
        if (const auto* items = json.getArray())
        {
            for (const auto& item : *items)
            {
                if (! (bool) item.getProperty ("isAudio", false) || (bool) item.getProperty ("isOffline", false))
                    continue;
                if (isPlaceholder (item.getProperty ("name", {}).toString()))
                    continue;

                SoundRef s;
                s.source = "loopcloud";
                s.id     = item.getProperty ("uuid", {}).toString();
                s.name   = juce::File::createFileWithoutCheckingPath ("/" + item.getProperty ("name", {}).toString())
                               .getFileNameWithoutExtension();
                s.author = ownershipText (item.getProperty ("ownership", {}).toString());
                if (const auto product = (int) item.getProperty ("productId", -1); product > 0)
                    s.license = "pack " + juce::String (product);

                if (s.id.isNotEmpty())
                    sounds.push_back (s);
            }
        }
        return sounds;
    }

    Outcome<SoundRef> LoopcloudSource::random (DrumRole role, const SearchOptions& options, juce::Random& rng)
    {
        if (auto error = ensureAccess())
            return { {}, error };

        const auto query = queryFor (role, options.style);
        const auto seed = (juce::int64) rng.nextInt (std::numeric_limits<int>::max());

        // Pages are not a fixed size, and the first is often small: read on
        // until one holds a sound that is not already in play.
        for (int page = 0; page < 3; ++page)
        {
            const auto response = search (query, page, seed);
            if (auto error = errorFrom (response))
                return { {}, error };

            auto sounds = parseItems (response.json);
            sounds.erase (std::remove_if (sounds.begin(), sounds.end(),
                                          [&] (const SoundRef& s) { return ! nameFits (role, s.name); }),
                          sounds.end());
            if (response.json.getArray() == nullptr || response.json.getArray()->isEmpty())
                break;

            sounds.erase (std::remove_if (sounds.begin(), sounds.end(),
                                          [&] (const SoundRef& s) { return options.excludeIds.contains (s.id); }),
                          sounds.end());
            if (! sounds.empty())
                return { sounds[(size_t) rng.nextInt ((int) sounds.size())], {} };
        }

        return { {}, SourceError { "No " + juce::String (info (role).label) + " in your Loopcloud library"
                                   + (options.style.isNotEmpty() ? " for \"" + options.style + "\"" : juce::String()) } };
    }

    //==============================================================================
    void LoopcloudSource::loadFeatureCache()
    {
        juce::StringArray lines;
        featureFile.readLines (lines);
        for (const auto& line : lines)
        {
            const auto cells = juce::StringArray::fromTokens (line, ",", {});
            if (cells.size() < 3)   // no measures: not analysed then, maybe by now
                continue;
            Analysis a;
            a.duration = cells[1].getDoubleValue();
            for (int i = 2; i < cells.size(); ++i)
                a.features.push_back (cells[i].getDoubleValue());
            analyses[cells[0]] = std::move (a);
        }
    }

    void LoopcloudSource::storeFeatures (const juce::String& uuid, const Features& features, double duration)
    {
        juce::String line = uuid + "," + juce::String (duration, 4);
        for (auto f : features)
            line << "," << juce::String (f, 6);

        const std::lock_guard<std::mutex> guard (lock);
        analyses[uuid] = { features, duration };
        featureFile.appendText (line + "\n");
    }

    Outcome<LoopcloudSource::Features> LoopcloudSource::featuresFor (const juce::String& uuid, double& duration)
    {
        {
            const std::lock_guard<std::mutex> guard (lock);
            if (auto found = analyses.find (uuid); found != analyses.end())
            {
                duration = found->second.duration;
                return { found->second.features, {} };
            }
        }

        const auto response = request ("info", "item/" + uuid + "/info", {});
        if (auto error = errorFrom (response))
            return { {}, error };

        const auto attributes = response.json.getProperty ("attributes", {});
        duration = attribute (attributes, "audio_lengthExcludingSilence");
        if (duration <= 0.0)
            duration = attribute (attributes, "audio_fileDuration");

        auto features = featuresFrom (attributes);
        if (features.empty())
        {
            // Loopcloud analyses new files in its own time (a library just
            // added): not asked again this session, asked again the next.
            const std::lock_guard<std::mutex> guard (lock);
            analyses[uuid] = { features, duration };
        }
        else
        {
            storeFeatures (uuid, features, duration);
        }
        return { features, {} };
    }

    Outcome<std::vector<SoundRef>> LoopcloudSource::poolFor (DrumRole role, const juce::String& style)
    {
        const auto key = juce::String (info (role).id) + "|" + style;
        {
            const std::lock_guard<std::mutex> guard (lock);
            if (auto found = pools.find (key); found != pools.end())
                return { found->second, {} };
        }

        // A random order, so the pool is a sample of the whole library rather
        // than its first pages; the seed is fixed for the pool's pages.
        const auto query = queryFor (role, style);
        const auto seed = (juce::int64) juce::Random().nextInt (std::numeric_limits<int>::max());

        std::vector<SoundRef> pool;
        for (int page = 0; page < maxPoolPages && (int) pool.size() < poolSize; ++page)
        {
            const auto response = search (query, page, seed);
            if (auto error = errorFrom (response))
                return { {}, error };
            if (response.json.getArray() == nullptr || response.json.getArray()->isEmpty())
                break;

            for (auto& s : parseItems (response.json))
                if ((int) pool.size() < poolSize && nameFits (role, s.name))
                    pool.push_back (s);
        }

        const std::lock_guard<std::mutex> guard (lock);
        pools[key] = pool;
        return { pool, {} };
    }

    Outcome<std::vector<SoundRef>> LoopcloudSource::similar (const SoundRef& seed, DrumRole role,
                                                             const SearchOptions& options, int count)
    {
        if (auto error = ensureAccess())
            return { {}, error };

        double seedDuration = 0.0;
        auto seedFeatures = featuresFor (seed.id, seedDuration);
        if (! seedFeatures.ok())
            return { {}, seedFeatures.error };
        if (seedFeatures.value.empty())
            return { {}, {} };   // not analysed: nothing to be near to, Discover picks at random

        auto pool = poolFor (role, options.style);
        if (! pool.ok())
            return { {}, pool.error };

        struct Candidate { SoundRef sound; Features features; };
        std::vector<Candidate> candidates;
        const auto maxSeconds = info (role).maxSeconds;

        for (const auto& s : pool.value)
        {
            if (s.id == seed.id || options.excludeIds.contains (s.id))
                continue;

            double duration = 0.0;
            auto features = featuresFor (s.id, duration);
            if (! features.ok())
                return { {}, features.error };
            if (features.value.size() != seedFeatures.value.size() || duration > maxSeconds)
                continue;

            auto sound = s;
            sound.duration = duration;
            candidates.push_back ({ sound, features.value });
        }

        if (candidates.empty())
            return { {}, {} };

        // Each measure in units of its spread over the pool, so the thump of a
        // kick and the brightness in Hz weigh alike.
        const auto dims = seedFeatures.value.size();
        std::vector<double> mean (dims, 0.0), spread (dims, 0.0);
        for (const auto& c : candidates)
            for (size_t d = 0; d < dims; ++d)
                mean[d] += c.features[d];
        for (auto& m : mean)
            m /= (double) candidates.size();
        for (const auto& c : candidates)
            for (size_t d = 0; d < dims; ++d)
                spread[d] += (c.features[d] - mean[d]) * (c.features[d] - mean[d]);
        for (auto& s : spread)
            s = std::sqrt (s / (double) candidates.size());

        for (auto& c : candidates)
        {
            double sum = 0.0;
            for (size_t d = 0; d < dims; ++d)
            {
                if (spread[d] <= 1.0e-9)
                    continue;
                const auto diff = (c.features[d] - seedFeatures.value[d]) / spread[d];
                sum += diff * diff;
            }
            c.sound.distance = std::sqrt (sum / (double) dims);
        }

        std::sort (candidates.begin(), candidates.end(),
                   [] (const Candidate& a, const Candidate& b) { return a.sound.distance < b.sound.distance; });

        std::vector<SoundRef> nearest;
        for (const auto& c : candidates)
            if ((int) nearest.size() < count)
                nearest.push_back (c.sound);
        return { nearest, {} };
    }

    //==============================================================================
    Outcome<juce::File> LoopcloudSource::fetch (const SoundRef& sound)
    {
        auto name = juce::File::createLegalFileName (sound.name.trim());
        if (name.isEmpty())
            name = sound.id;

        const auto file = cache.getChildFile (sound.id).getChildFile (name + ".wav");
        if (file.existsAsFile() && file.getSize() > 0)
            return { file, {} };

        if (auto error = ensureAccess())
            return { {}, error };

        juce::StringPairArray p;
        p.set ("wav", "true");
        const auto response = request ("content", "item/" + sound.id + "/content", p);
        if (auto error = errorFrom (response))
            return { {}, error };

        file.getParentDirectory().createDirectory();
        const auto part = file.withFileExtension (".part");
        if (! part.replaceWithData (response.data.getData(), response.data.getSize()) || ! part.moveFileTo (file))
            return { {}, SourceError { "Could not save " + file.getFileName() } };

        return { file, {} };
    }
}
