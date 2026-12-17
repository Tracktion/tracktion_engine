/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_CLIPTRACK

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine {

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("ClipTrack: Destroyed before initialise")
    {
        // A track whose constructor throws (e.g. when an Edit load is cancelled)
        // is destroyed without initialise having been called, so it must have no
        // clips rather than crash
        auto& engine = *Engine::getEngines()[0];
        auto edit = test_utilities::createTestEdit (engine, 0);

        juce::ValueTree v (IDs::TRACK);
        edit->createNewItemID().writeID (v, nullptr);

        Track::Ptr track = new AudioTrack (*edit, v);
        auto clipTrack = dynamic_cast<ClipTrack*> (track.get());
        REQUIRE (clipTrack != nullptr);
        CHECK (clipTrack->getClips().isEmpty());

        track = nullptr;
    }
}

} // namespace tracktion::inline engine

#endif
