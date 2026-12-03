//
//  ApiLog.h
//  Kitbox
//
//  Every request a source makes, timed: the raw material for judging an API
//  by how it feels in a plugin, not by its documentation. Kept in memory for
//  the panel's status line and appended to a CSV next to the cache, so a
//  session with Freesound and one with Loopcloud can be compared afterwards.
//

#pragma once

#include <juce_core/juce_core.h>

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

namespace discover
{
    class ApiLog
    {
    public:
        struct Entry
        {
            juce::Time time;
            juce::String operation;   // "random", "similar", "preview"
            int status = 0;           // HTTP status; 0 when there was no answer
            double milliseconds = 0;
            juce::int64 bytes = 0;
        };

        void setCsvFile (const juce::File& file)
        {
            const std::lock_guard<std::mutex> guard (lock);
            csv = file;
        }

        void add (Entry entry)
        {
            const std::lock_guard<std::mutex> guard (lock);
            entries.push_back (entry);
            while (entries.size() > 2000)
                entries.pop_front();

            if (csv != juce::File())
            {
                if (! csv.existsAsFile())
                    csv.appendText ("time,operation,status,ms,bytes\n");
                csv.appendText (entry.time.toISO8601 (true) + "," + entry.operation + "," + juce::String (entry.status)
                                + "," + juce::String (entry.milliseconds, 1) + "," + juce::String (entry.bytes) + "\n");
            }
        }

        /** Requests to the service (not counting downloads) in the last minute. */
        int requestsInLastMinute() const
        {
            const std::lock_guard<std::mutex> guard (lock);
            const auto since = juce::Time::getCurrentTime() - juce::RelativeTime::minutes (1);
            int n = 0;
            for (const auto& e : entries)
                if (e.time > since && e.operation != "preview")
                    ++n;
            return n;
        }

        /** Per operation: how many, how many failed, median and slowest time. */
        juce::String getSummary() const
        {
            const std::lock_guard<std::mutex> guard (lock);
            std::map<juce::String, std::vector<const Entry*>> byOperation;
            for (const auto& e : entries)
                byOperation[e.operation].push_back (&e);

            juce::String text;
            for (auto& [operation, list] : byOperation)
            {
                std::vector<double> ms;
                int failed = 0;
                for (auto* e : list)
                {
                    ms.push_back (e->milliseconds);
                    failed += (e->status < 200 || e->status >= 300) ? 1 : 0;
                }
                std::sort (ms.begin(), ms.end());
                text << operation << ": " << (int) list.size() << " requests, " << failed << " failed, median "
                     << juce::String (ms[ms.size() / 2], 0) << " ms, slowest " << juce::String (ms.back(), 0) << " ms\n";
            }
            return text;
        }

    private:
        mutable std::mutex lock;
        std::deque<Entry> entries;
        juce::File csv;
    };
}
