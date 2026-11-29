#pragma once

#include <juce_core/juce_core.h>

// The product's name, and where it keeps its things.
//
// It was called Stacks before it was Cuttlefish. The plug-in's identity for a
// host (the AU and VST3 codes) is the same as it was, so a project made with
// Stacks opens with Cuttlefish. Its folders are carried over: the first time a
// copy runs under the new name it renames the old folders, so the player's
// sounds, ratings, settings and downloaded model are all still there. If a
// folder cannot be renamed it goes on being used where it is; nothing is ever
// copied or deleted.
namespace stacks::product
{
    inline constexpr const char* name = "Cuttlefish";
    inline constexpr const char* formerName = "Stacks";

    namespace detail
    {
        // `former` becomes `now` unless `now` is already there; returns the one to use.
        inline juce::File carriedOver (const juce::File& former, const juce::File& now)
        {
            if (! now.exists() && former.isDirectory())
                former.moveFileTo (now);                       // a rename on the same disk
            return ! now.exists() && former.isDirectory() ? former : now;
        }

        inline juce::File formerLibraryDirectory()
        {
            return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile (juce::String (formerName) + " Patches");
        }

        inline juce::File formerAppDataDirectory()
        {
            return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support").getChildFile (formerName);
        }
    }

    // ~/Library/Application Support/Cuttlefish: settings, the downloaded model, logs, history.
    inline juce::File appDataDirectory()
    {
        static const juce::File dir = []
        {
            const auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support");
            return detail::carriedOver (detail::formerAppDataDirectory(), base.getChildFile (name));
        }();
        return dir;
    }

    // The shared settings file in there. One written under the former name is renamed with its folder.
    inline juce::File settingsFile()
    {
        static const juce::File file = []
        {
            const auto dir = appDataDirectory();
            const auto now = dir.getChildFile (juce::String (name) + ".settings"), former = dir.getChildFile (juce::String (formerName) + ".settings");
            if (! now.existsAsFile() && former.existsAsFile())
                former.moveFileTo (now);
            return ! now.existsAsFile() && former.existsAsFile() ? former : now;
        }();
        return file;
    }

    // ~/Music/Cuttlefish Patches: the player's library (sounds, samples, wavetables, ratings, their skin).
    // ~/Music rather than ~/Documents: Documents is behind a macOS privacy prompt that blocks the
    // plug-in on first launch inside a host.
    inline juce::File libraryDirectory()
    {
        static const juce::File dir = []
        {
            const auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
            return detail::carriedOver (detail::formerLibraryDirectory(), music.getChildFile (juce::String (name) + " Patches"));
        }();
        return dir;
    }

    // Where an installer puts what every account shares (the model): /Library/Application Support/Cuttlefish,
    // and the folder an installer of the former name used, which nobody but an administrator can rename.
    inline juce::File sharedDataDirectory()
    {
        return juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory).getChildFile ("Application Support").getChildFile (name);
    }

    inline juce::File formerSharedDataDirectory()
    {
        return juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory).getChildFile ("Application Support").getChildFile (formerName);
    }

    // A full path written down while the folders had their former names (in a project, a patch or the
    // settings), as it is now. Anything else comes back unchanged.
    inline juce::String adoptPath (const juce::String& path)
    {
        auto moved = [&path] (const juce::File& former, const juce::File& now) -> juce::String
        {
            const auto prefix = former.getFullPathName();
            if (now != former && (path == prefix || path.startsWith (prefix + juce::File::getSeparatorString())))
                return now.getFullPathName() + path.substring (prefix.length());
            return {};
        };
        if (const auto inLibrary = moved (detail::formerLibraryDirectory(), libraryDirectory()); inLibrary.isNotEmpty()) return inLibrary;
        if (const auto inAppData = moved (detail::formerAppDataDirectory(), appDataDirectory()); inAppData.isNotEmpty()) return inAppData;
        return path;
    }
}
