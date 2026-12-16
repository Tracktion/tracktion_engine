/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && GRAPH_UNIT_TESTS_MIDINODE

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine {

//==============================================================================
namespace midinode_test_helpers
{
    static std::shared_ptr<graph::test_utilities::TestContext> createTracktionTestContext (ProcessState& processState, std::unique_ptr<Node> node,
                                                                                          graph::test_utilities::TestSetup ts, int numChannels, double durationInSeconds)
    {
        graph::test_utilities::TestProcess<TracktionNodePlayer> testProcess (std::make_unique<TracktionNodePlayer> (std::move (node), processState, ts.sampleRate, ts.blockSize,
                                                                                                                    getPoolCreatorFunction (ThreadPoolStrategy::realTime)),
                                                                             ts, numChannels, durationInSeconds, true);
        testProcess.setPlayHead (&processState.playHeadState.playHead);

        return testProcess.processAll();
    }
} // namespace midinode_test_helpers

TEST_SUITE ("tracktion_engine")
{

TEST_CASE ("MidiNode")
{
    using namespace midinode_test_helpers;

    for (auto setup : tracktion::graph::test_utilities::getTestSetups())
    {
        MESSAGE (juce::String ("Test setup: sample rate SR, block size BS, random blocks RND")
                    .replace ("SR", juce::String (setup.sampleRate))
                    .replace ("BS", juce::String (setup.blockSize))
                    .replace ("RND", setup.randomiseBlockSizes ? "Y" : "N").toStdString());

        for (bool playSyncedToRange : { true, false })
        {
            auto ts = setup;
            using namespace tracktion::graph::test_utilities;

            const double sampleRate = 44100.0;
            const double duration = 5.0;

            // Avoid creating events at the end of the duration as they'll get lost after latency is applied
            const auto masterSequence = createRandomMidiMessageSequence (duration - 0.5, ts.random);

            tracktion::graph::PlayHead playHead;
            playHead.setScrubbingBlockLength (timeToSample (0.08, ts.sampleRate));
            tracktion::graph::PlayHeadState playHeadState (playHead);
            ProcessState processState (playHeadState);

            if (playSyncedToRange)
                playHead.play ({ 0, std::numeric_limits<int64_t>::max() }, false);
            else
                playHead.playSyncedToRange ({ 0, std::numeric_limits<int64_t>::max() });

            // Basic MIDI
            {
                auto sequence = masterSequence;
                auto node = std::make_unique<tracktion::engine::MidiNode> (std::vector<juce::MidiMessageSequence> ({ sequence }),
                                                                           MidiList::TimeBase::seconds,
                                                                           juce::Range<int>::withStartAndLength (1, 1),
                                                                           false,
                                                                           juce::Range<double> (0.0, duration),
                                                                           LiveClipLevel(),
                                                                           processState,
                                                                           EditItemID());

                auto testContext = createTracktionTestContext (processState, std::move (node), ts, 0, duration);

                CHECK_GT (sequence.getNumEvents(), 0);
                expectMidiBuffer (testContext->midi, sampleRate, sequence);
            }

            // Offset MIDI
            {
                const auto editTimeRange = juce::Range<double>::withStartAndLength (1.0, duration);
                auto node = std::make_unique<tracktion::engine::MidiNode> (std::vector<juce::MidiMessageSequence> ({ masterSequence }),
                                                                           MidiList::TimeBase::seconds,
                                                                           juce::Range<int>::withStartAndLength (1, 1),
                                                                           false,
                                                                           editTimeRange,
                                                                           LiveClipLevel(),
                                                                           processState,
                                                                           EditItemID());

                auto testContext = createTracktionTestContext (processState, std::move (node), ts, 0, editTimeRange.getEnd());

                juce::MidiMessageSequence expectedSequence;
                expectedSequence.addSequence (masterSequence,
                                              1.0,
                                              editTimeRange.getStart(),
                                              editTimeRange.getEnd());

                CHECK_GT (expectedSequence.getNumEvents(), 0);
                CHECK_EQ (expectedSequence.getNumEvents(), masterSequence.getNumEvents());
                expectMidiBuffer (testContext->midi, sampleRate, expectedSequence);
            }
        }
    }
}

TEST_CASE ("MidiNode: shared sequences")
{
    using namespace midinode_test_helpers;
    using namespace tracktion::graph::test_utilities;

    for (auto ts : getTestSetups())
    {
        const double duration = 5.0;
        const auto masterSequence = createRandomMidiMessageSequence (duration - 0.5, ts.random);
        REQUIRE_GT (masterSequence.getNumEvents(), 0);

        tracktion::graph::PlayHead playHead;
        tracktion::graph::PlayHeadState playHeadState (playHead);
        ProcessState processState (playHeadState);
        playHead.play ({ 0, std::numeric_limits<int64_t>::max() }, false);

        auto createNode = [&] (std::shared_ptr<const std::vector<juce::MidiMessageSequence>> sequences)
        {
            return std::make_unique<tracktion::engine::MidiNode> (std::move (sequences),
                                                                  MidiList::TimeBase::seconds,
                                                                  juce::Range<int>::withStartAndLength (1, 1),
                                                                  false,
                                                                  juce::Range<double> (0.0, duration),
                                                                  LiveClipLevel(),
                                                                  processState,
                                                                  EditItemID());
        };

        auto matchedSequence = masterSequence;
        matchedSequence.updateMatchedPairs();
        auto sharedSequences = std::make_shared<const std::vector<juce::MidiMessageSequence>> (std::vector<juce::MidiMessageSequence> ({ matchedSequence }));

        // Two nodes share one vector without copying it, and each renders the same as the by-value constructor
        auto node1 = createNode (sharedSequences);
        auto node2 = createNode (sharedSequences);
        CHECK_EQ (sharedSequences.use_count(), 3);

        auto byValueContext = createTracktionTestContext (processState,
                                                          std::make_unique<tracktion::engine::MidiNode> (std::vector<juce::MidiMessageSequence> ({ masterSequence }),
                                                                                                         MidiList::TimeBase::seconds,
                                                                                                         juce::Range<int>::withStartAndLength (1, 1),
                                                                                                         false,
                                                                                                         juce::Range<double> (0.0, duration),
                                                                                                         LiveClipLevel(),
                                                                                                         processState,
                                                                                                         EditItemID()),
                                                          ts, 0, duration);
        auto context1 = createTracktionTestContext (processState, std::move (node1), ts, 0, duration);
        auto context2 = createTracktionTestContext (processState, std::move (node2), ts, 0, duration);

        expectMidiBuffer (byValueContext->midi, ts.sampleRate, masterSequence);
        expectMidiBuffer (context1->midi, ts.sampleRate, masterSequence);
        expectMidiBuffer (context2->midi, ts.sampleRate, masterSequence);
        CHECK_EQ (sharedSequences.use_count(), 1);
    }
}

TEST_CASE ("MidiNode: by-value constructor matches note pairs")
{
    using namespace midinode_test_helpers;
    using namespace tracktion::graph::test_utilities;

    for (auto ts : getTestSetups())
    {
        // A note that starts before playback does and ends after it, left unmatched
        juce::MidiMessageSequence sequence;
        sequence.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0.5);
        sequence.addEvent (juce::MidiMessage::noteOff (1, 60), 2.0);
        REQUIRE (sequence.getEventPointer (0)->noteOffObject == nullptr);

        tracktion::graph::PlayHead playHead;
        tracktion::graph::PlayHeadState playHeadState (playHead);
        ProcessState processState (playHeadState);
        playHead.play ({ 0, std::numeric_limits<int64_t>::max() }, false);

        // The clip starts 1s before the edit, so playback starts part way through the note
        const double duration = 3.0;
        auto node = std::make_unique<tracktion::engine::MidiNode> (std::vector<juce::MidiMessageSequence> ({ sequence }),
                                                                   MidiList::TimeBase::seconds,
                                                                   juce::Range<int>::withStartAndLength (1, 1),
                                                                   false,
                                                                   juce::Range<double> (-1.0, duration),
                                                                   LiveClipLevel(),
                                                                   processState,
                                                                   EditItemID());

        auto testContext = createTracktionTestContext (processState, std::move (node), ts, 0, duration);

        // The note in progress is only played at the start if its note-off was matched to it
        int numNoteOns = 0, numNoteOffs = 0;

        for (const auto metadata : testContext->midi)
        {
            const auto m = metadata.getMessage();

            if (m.isNoteOn() && m.getNoteNumber() == 60)
                ++numNoteOns;
            else if (m.isNoteOff() && m.getNoteNumber() == 60)
                ++numNoteOffs;
        }

        CHECK_EQ (numNoteOns, 1);
        CHECK_EQ (numNoteOffs, 1);
    }
}

} // TEST_SUITE

} // namespace tracktion::inline engine

#endif //TRACKTION_UNIT_TESTS
