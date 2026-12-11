/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_LOOPINGMIDINODE

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine {

//==============================================================================
namespace looping_midi_test_helpers
{
    static juce::MidiMessageSequence getSeqFromFile (juce::File f)
    {
        juce::MidiFile midiFile;

        {
            juce::FileInputStream in (f);

            if (! in.openedOk() || ! midiFile.readFrom (in))
                return {};
        }

        midiFile.convertTimestampTicksToSeconds();

        // Track 0 contains meta events from the tempo track etc.
        return *midiFile.getTrack (1);
    }

    static juce::MidiMessageSequence renderMidiClip (MidiClip& mc, graph::test_utilities::TestSetup ts,
                                                     TimeRange rangeToRender)
    {
        auto renderOpts = RenderOptions::forClipRender ({ &mc }, true);
        renderOpts->setFormat (RenderOptions::midi);
        renderOpts->setIncludePlugins (false);
        auto params = renderOpts->getRenderParameters (mc);
        params.sampleRateForAudio = ts.sampleRate;
        params.blockSizeForAudio = ts.blockSize;
        params.time = rangeToRender;

        juce::TemporaryFile t1;
        params.destFile = t1.getFile();
        const auto seqFile = Renderer::renderToFile ("proxy", params);

        return getSeqFromFile (seqFile);
    }

    static void testMidiClip (MidiClip& mc, graph::test_utilities::TestSetup ts)
    {
        auto renderOpts = RenderOptions::forClipRender ({ &mc }, true);
        renderOpts->setFormat (RenderOptions::midi);
        renderOpts->setIncludePlugins (false);
        auto params = renderOpts->getRenderParameters (mc);
        params.sampleRateForAudio = ts.sampleRate;
        params.blockSizeForAudio = ts.blockSize;

        juce::TemporaryFile t1, t2;

        mc.setUsesProxy (true);
        CHECK (mc.canUseProxy());
        params.destFile = t1.getFile();
        const auto seqWithProxyFile = Renderer::renderToFile ("proxy", params);

        mc.setUsesProxy (false);
        CHECK (! mc.canUseProxy());
        params.destFile = t2.getFile();
        const auto seqWithoutProxyFile = Renderer::renderToFile ("non-proxy", params);

        graph::test_utilities::expectMidiMessageSequence (graph::test_utilities::stripMetaEvents (getSeqFromFile (seqWithoutProxyFile)),
                                                          graph::test_utilities::stripMetaEvents (getSeqFromFile (seqWithProxyFile)));
    }

    struct BytesAndTimeStamp
    {
        uint8_t bytes[3];
        double timestamp;
    };

    static void runSequenceClippingTest (std::vector<BytesAndTimeStamp> data, juce::Range<double> clipRange, size_t numEventsExpected)
    {
        choc::midi::Sequence seq;

        for (auto d : data)
            seq.events.push_back ({ d.timestamp, choc::midi::ShortMessage (d.bytes[0], d.bytes[1], d.bytes[2]) });

        std::vector<std::pair<size_t, size_t>> noteOffMap;
        MidiHelpers::createNoteOffMap (noteOffMap, seq);
        MidiHelpers::clipSequenceToRange (seq, clipRange, noteOffMap);

        CHECK_EQ (seq.events.size(), numEventsExpected);

        bool allEventsWithinRange = true;

        for (auto e : seq)
            if (! clipRange.contains (e.timeStamp))
                allEventsWithinRange = false;

        CHECK_MESSAGE (allEventsWithinRange, "Not all events within the expected range");
    }
} // namespace looping_midi_test_helpers

/** Lets the tests see which generator a node plays. */
struct LoopingMidiNodeTestAccess
{
    static const void* getGenerator (const LoopingMidiNode& node)
    {
        return node.generatorAndNoteList->getGenerator();
    }
};

TEST_SUITE ("tracktion_engine")
{

TEST_CASE ("LoopingMidiNode")
{
    using namespace looping_midi_test_helpers;

    for (auto setup : tracktion::graph::test_utilities::getTestSetups())
    {
        MESSAGE (juce::String ("Test setup: sample rate SR, block size BS, random blocks RND")
                    .replace ("SR", juce::String (setup.sampleRate))
                    .replace ("BS", juce::String (setup.blockSize))
                    .replace ("RND", setup.randomiseBlockSizes ? "Y" : "N").toStdString());

        // runMidiTests
        {
            auto ts = setup;

            // Setup
            auto& engine = *tracktion::engine::Engine::getEngines()[0];
            auto edit = Edit::createSingleTrackEdit (engine);

            auto r = ts.random;
            const auto duration = edit->tempoSequence.toTime ({ 4, 0_bd });
            const auto seq = graph::test_utilities::createRandomMidiMessageSequence (duration.inSeconds(), r);

            auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ 0_tp, duration }, nullptr);
            CHECK (mc->canUseProxy());
            mc->getSequence().importMidiSequence (seq, nullptr, 0_tp, nullptr);
            mc->setNumberOfLoops (1);
            const auto loopStart    = 1.0 + r.nextDouble() * 3.0;
            const auto loopEnd      = 16.0 - (1.0 + r.nextDouble() * 3.0);
            mc->setLoopRangeBeats ({ BeatPosition::fromBeats (loopStart), BeatPosition::fromBeats (loopEnd) });

            mc->setEnd (30_tp, true);

            // Basic sequence - Looped sequence
            testMidiClip (*mc, ts);

            // Quantised sequence
            QuantisationType quantisation;
            quantisation.setType ("1/16");
            mc->setQuantisation (quantisation);
            testMidiClip (*mc, ts);

            // Grooved sequence
            auto& gtm = engine.getGrooveTemplateManager();
            CHECK (gtm.getNumTemplates() > 0);
            mc->setGrooveTemplate (gtm.getTemplateName (0));
            mc->setGrooveStrength (1.0f);
            testMidiClip (*mc, ts);
        }

        // runStuckNotesTests (usesProxy=true, numLoopIterations=1)
        for (auto [usesProxy, numLoopIterations] : std::initializer_list<std::pair<bool, int>> { { true, 1 }, { false, 1 }, { true, 2 }, { false, 2 } })
        {
            auto ts = setup;

            // Stuck notes
            auto& engine = *tracktion::engine::Engine::getEngines()[0];
            auto edit = Edit::createSingleTrackEdit (engine);
            auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ 0_tp, 0_tp }, nullptr);
            auto& sequence = mc->getSequence();

            for (int i = 0; i < 8; ++i)
                sequence.addNote (40 + i, BeatPosition::fromBeats (i), 1_bd, 127, 0, nullptr);

            mc->setUsesProxy (usesProxy);
            mc->setEnd (edit->tempoSequence.toTime (sequence.getLastBeatNumber()), true);

            if (numLoopIterations > 0)
                mc->setNumberOfLoops (numLoopIterations);

            std::vector<juce::MidiMessage> noteEvents;
            const auto renderedSequence = renderMidiClip (*mc, ts, { 0_tp, 100_tp });

            for (auto meh : renderedSequence)
            {
                if (! meh->message.isNoteOnOrOff())
                    continue;

                if (meh->message.isNoteOn())
                {
                    const auto duration = meh->noteOffObject->message.getTimeStamp() - meh->message.getTimeStamp();
                    CHECK_EQ (duration, 0.5); // duration of 1 beat
                }

                noteEvents.push_back (meh->message);
            }

            // Check we have the correct number of notes
            CHECK_EQ ((int) noteEvents.size(), 16 * numLoopIterations);

            // Check the last note ends before the end of the clip
            CHECK_LE (noteEvents.back().getTimeStamp(), mc->getPosition().getEnd().inSeconds());
        }

        // runOffsetTests
        {
            auto ts = setup;

            // MIDI clip with offset
            auto& engine = *tracktion::engine::Engine::getEngines()[0];
            auto edit = Edit::createSingleTrackEdit (engine);
            auto& tempoSeq = edit->tempoSequence;
            auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ tempoSeq.toTime (tempo::BarsAndBeats { 1 }),
                                                                   tempoSeq.toTime (tempo::BarsAndBeats { 2 }) },
                                                                 nullptr);
            mc->setOffset (toDuration (tempoSeq.toTime (1.5_bp)));

            auto& sequence = mc->getSequence();
            sequence.addNote (49, 0_bp, 1_bd, 127, 0, nullptr);
            sequence.addNote (50, 1_bp, 1_bd, 127, 0, nullptr);

            auto seq = graph::test_utilities::stripNonNoteOnOffMessages (renderMidiClip (*mc, ts, { 0_tp, mc->getPosition().getEnd() }));
            CHECK_EQ (seq.getNumEvents(), 2);

            testMidiClip (*mc, ts);
        }
    }

    // runProgramChangeTests
    for (bool sendBankSelect : { false, true })
    {
        const auto seqXml = R"(
        <SEQUENCE ver="1" channelNumber="1">
          <CONTROL b="0.0" type="4097" val="6784"/>
          <CONTROL b="0.0" type="7" val="12800"/>
          <CONTROL b="0.0" type="39" val="5376"/>
          <CONTROL b="0.0" type="10" val="8192"/>
          <CONTROL b="0.0" type="42" val="0"/>
          <NOTE p="46" b="0.0" l="0.7139999999999986" v="100" c="0"/>
          <NOTE p="47" b="1.186" l="0.7139999999999986" v="100" c="0"/>
          <NOTE p="50" b="1.899999999999999" l="0.7680000000000007" v="90" c="0"/>
          <NOTE p="53" b="2.667999999999999" l="1.536000000000001" v="110" c="0"/>
          <NOTE p="58" b="3.204000000000001" l="0.7699999999999996" v="95" c="0"/>
          <NOTE p="57" b="3.974" l="0.7519999999999989" v="100" c="0"/>
          <NOTE p="56" b="4.726" l="0.75" v="100" c="0"/>
          <NOTE p="57" b="5.476" l="0.7760000000000034" v="102" c="0"/>
          <NOTE p="53" b="6.252" l="1.043999999999997" v="105" c="0"/>
        </SEQUENCE>)";

        // Program/bank changes
        auto& engine = *tracktion::engine::Engine::getEngines()[0];
        auto edit = Edit::createSingleTrackEdit (engine);
        auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ 0_tp, 0_tp }, nullptr);
        mc->setSendingBankChanges (sendBankSelect);

        auto& sequence = mc->getSequence();
        sequence.copyFrom (MidiList (juce::ValueTree::fromXml (seqXml), nullptr), nullptr);
        mc->setEnd (edit->tempoSequence.toTime (sequence.getLastBeatNumber()), true);

        for (auto timeBase : { MidiList::TimeBase::seconds, MidiList::TimeBase::beats, MidiList::TimeBase::beatsRaw })
        {
            bool hasFoundNoteEvents = false;
            int numNonNoteEventsAferNoteEvents = 0, numCCEvents = 0, numPCEvents = 0, numNoteOnEvents = 0, numNoteOffEvents = 0;

            const auto midiMessageSequence = sequence.exportToPlaybackMidiSequence (*mc, timeBase, false);

            for (auto meh : midiMessageSequence)
            {
                if (meh->message.isNoteOnOrOff())
                    hasFoundNoteEvents = true;

                if (meh->message.isController())
                {
                    ++numCCEvents;

                    if (hasFoundNoteEvents)
                        ++numNonNoteEventsAferNoteEvents;
                }
                else if (meh->message.isProgramChange())
                {
                    ++numPCEvents;

                    if (hasFoundNoteEvents)
                        ++numNonNoteEventsAferNoteEvents;
                }
                else if (meh->message.isNoteOn())
                {
                    ++numNoteOnEvents;
                }
                else if (meh->message.isNoteOff())
                {
                    ++numNoteOffEvents;
                }
            }

            CHECK_EQ (numNoteOnEvents, numNoteOffEvents);
            CHECK_EQ (numNoteOnEvents, 9);
            CHECK_EQ (numCCEvents, 4 + (sendBankSelect ? 2 : 0));
            CHECK_EQ (numPCEvents, 1);
            CHECK_EQ (numNonNoteEventsAferNoteEvents, 0);

            // Check round-trip import of sequence
            {
                MidiList importedList;
                importedList.setMidiChannel (MidiChannel (1));
                importedList.importMidiSequence (midiMessageSequence, nullptr, 0_tp, nullptr);

                CHECK_EQ (importedList.getNotes().size(), sequence.getNotes().size());
                CHECK_EQ (importedList.getControllerEvents().size(), sequence.getControllerEvents().size() + (sendBankSelect ? 2 : 0));
                CHECK_EQ (importedList.getSysexEvents().size(), sequence.getSysexEvents().size());
            }
        }
    }

    // runSequenceClippingTests
    // Clipping sequence to range
    {
        looping_midi_test_helpers::BytesAndTimeStamp data[] = {
            { { 0x90, 0x4e, 0x7c }, 12.0 },
            { { 0x90, 0x42, 0x7c }, 12.0 },
            { { 0x90, 0x49, 0x7c }, 12.0 },
            { { 0x80, 0x42, 0x00 }, 12.4354 },
            { { 0x80, 0x49, 0x00 }, 12.4578 },
            { { 0x80, 0x4e, 0x00 }, 12.4764 },
            { { 0x90, 0x4e, 0x7c }, 14.5 },
            { { 0x90, 0x49, 0x7f }, 14.5 },
            { { 0x90, 0x42, 0x7c }, 14.5 },
            { { 0x80, 0x4e, 0x00 }, 14.9335 },
            { { 0x80, 0x42, 0x00 }, 14.9519 },
            { { 0x80, 0x49, 0x00 }, 14.9752 },
            { { 0x90, 0x42, 0x7b }, 15.5 },
            { { 0x80, 0x42, 0x00 }, 15.9744 },
            { { 0x90, 0x4e, 0x7b }, 16.0 },
            { { 0x90, 0x49, 0x7b }, 16.0 },
            { { 0x80, 0x49, 0x00 }, 17.0 },
            { { 0x80, 0x4e, 0x00 }, 17.0312 },
            { { 0x90, 0x42, 0x7b }, 20.0 },
            { { 0x80, 0x42, 0x00 }, 20.3751 },
            { { 0x90, 0x49, 0x7b }, 22.0 },
            { { 0x90, 0x42, 0x7a }, 22.0 },
            { { 0x90, 0x4e, 0x7b }, 22.5 },
            { { 0x80, 0x42, 0x00 }, 22.5101 },
            { { 0x80, 0x49, 0x00 }, 22.5207 },
            { { 0x80, 0x4e, 0x00 }, 23.0279 },
            { { 0x90, 0x4e, 0x79 }, 24.0 },
            { { 0x90, 0x42, 0x7a }, 24.0 },
            { { 0x90, 0x49, 0x7a }, 24.0 },
            { { 0x80, 0x49, 0x00 }, 24.1976 },
            { { 0x80, 0x42, 0x00 }, 24.2033 },
            { { 0x80, 0x4e, 0x00 }, 24.2284 } };

        runSequenceClippingTest ({ std::begin (data), std::end (data) },
                                 { 12.0, 24.0 }, static_cast<size_t> (26));
    }

    {
        looping_midi_test_helpers::BytesAndTimeStamp data[] = {
            { { 0x90, 0x4e, 0x7c }, 0.0 },
            { { 0x90, 0x42, 0x7c }, 0.0 },
            { { 0x90, 0x49, 0x7c }, 0.0 },
            { { 0x80, 0x42, 0x00 }, 0.4354 },
            { { 0x80, 0x49, 0x00 }, 0.4578 },
            { { 0x80, 0x4e, 0x00 }, 0.4764 },
            { { 0x90, 0x4e, 0x7c }, 2.5 },
            { { 0x90, 0x49, 0x7f }, 2.5 },
            { { 0x90, 0x42, 0x7c }, 2.5 },
            { { 0x80, 0x4e, 0x00 }, 2.9335 },
            { { 0x80, 0x42, 0x00 }, 2.9519 },
            { { 0x80, 0x49, 0x00 }, 2.9752 },
            { { 0x90, 0x42, 0x7b }, 3.5 },
            { { 0x80, 0x42, 0x00 }, 3.9744 },
            { { 0x90, 0x4e, 0x7b }, 4.0 },
            { { 0x90, 0x49, 0x7b }, 4.0 },
            { { 0x80, 0x49, 0x00 }, 5.0 },
            { { 0x80, 0x4e, 0x00 }, 5.0312 },
            { { 0x90, 0x42, 0x7b }, 8.0 },
            { { 0x80, 0x42, 0x00 }, 8.3751 },
            { { 0x90, 0x49, 0x7b }, 10.0 },
            { { 0x90, 0x42, 0x7a }, 10.0 },
            { { 0x90, 0x4e, 0x7b }, 10.5 },
            { { 0x80, 0x42, 0x00 }, 10.5101 },
            { { 0x80, 0x49, 0x00 }, 10.5207 },
            { { 0x80, 0x4e, 0x00 }, 11.0279 },
            { { 0x90, 0x4e, 0x79 }, 12.0 },
            { { 0x90, 0x42, 0x7a }, 12.0 },
            { { 0x90, 0x49, 0x7a }, 12.0 },
            { { 0x80, 0x49, 0x00 }, 12.1976 },
            { { 0x80, 0x42, 0x00 }, 12.2033 },
            { { 0x80, 0x4e, 0x00 }, 12.2284 } };

        runSequenceClippingTest ({ std::begin (data), std::end (data) },
                                 { 0.0, 12.0 }, static_cast<size_t> (26));
    }
}

TEST_CASE ("LoopingMidiNode two-byte messages in note-off map")
{
    // A 2-byte message (e.g. program change or channel pressure) whose data byte
    // matches a sounding note's pitch and channel used to be probed with
    // choc::midi::Message::isNoteOff(), which reads the non-existent velocity
    // byte and asserts
    choc::midi::Sequence seq;

    const uint8_t noteOn[]          = { 0x92, 53, 100 };
    const uint8_t programChange[]   = { 0xc2, 53 };
    const uint8_t channelPressure[] = { 0xd2, 53 };
    const uint8_t noteOff[]         = { 0x82, 53, 0 };

    seq.events.push_back ({ 0.0,  choc::midi::LongMessage (noteOn, sizeof (noteOn)) });
    seq.events.push_back ({ 0.25, choc::midi::LongMessage (programChange, sizeof (programChange)) });
    seq.events.push_back ({ 0.5,  choc::midi::LongMessage (channelPressure, sizeof (channelPressure)) });
    seq.events.push_back ({ 1.0,  choc::midi::LongMessage (noteOff, sizeof (noteOff)) });

    std::vector<std::pair<size_t, size_t>> noteOffMap;
    MidiHelpers::createNoteOffMap (noteOffMap, seq);

    // The note-on must map to the real note-off, not the program change
    REQUIRE_EQ (noteOffMap.size(), static_cast<size_t> (1));
    CHECK_EQ (noteOffMap[0].first, static_cast<size_t> (0));
    CHECK_EQ (noteOffMap[0].second, static_cast<size_t> (3));

    // The rest of the sequence-caching pipeline also probes these messages
    QuantisationType quantisation;
    quantisation.setType ("1/16");
    quantisation.setIsQuantisingNoteOffs (true);
    MidiHelpers::applyQuantisationToSequence (quantisation, true, seq, noteOffMap);

    auto& gtm = tracktion::engine::Engine::getEngines()[0]->getGrooveTemplateManager();
    REQUIRE (gtm.getNumTemplates() > 0);
    MidiHelpers::applyGrooveToSequence (*gtm.getTemplate (0), 1.0f, seq);

    seq.sortEvents();
    MidiHelpers::createNoteOffMap (noteOffMap, seq);
    MidiHelpers::clipSequenceToRange (seq, { 0.0, 4.0 }, noteOffMap);

    CHECK_EQ (seq.events.size(), static_cast<size_t> (4));
}

TEST_CASE ("LoopingMidiNode program change colliding with note pitch")
{
    // End-to-end version of the above: a mid-clip program change whose program
    // number matches an earlier note's pitch used to assert when the clip's
    // playback sequence was cached
    using namespace looping_midi_test_helpers;

    auto& engine = *tracktion::engine::Engine::getEngines()[0];
    auto edit = Edit::createSingleTrackEdit (engine);
    auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ 0_tp, 0_tp }, nullptr);

    auto& sequence = mc->getSequence();
    sequence.addNote (53, 0_bp, 2_bd, 100, 0, nullptr);
    sequence.addControllerEvent (1_bp, MidiControllerEvent::programChangeType, 53 << 7, nullptr);

    mc->setUsesProxy (false);
    mc->setEnd (edit->tempoSequence.toTime (4_bp), true);
    mc->setNumberOfLoops (1);

    const auto ts = tracktion::graph::test_utilities::getTestSetups()[0];
    const auto rendered = renderMidiClip (*mc, ts, { 0_tp, mc->getPosition().getEnd() });

    int numNoteOns = 0, numNoteOffs = 0, numProgramChanges = 0;

    for (auto meh : rendered)
    {
        if (meh->message.isNoteOn())            ++numNoteOns;
        else if (meh->message.isNoteOff())      ++numNoteOffs;
        else if (meh->message.isProgramChange()) ++numProgramChanges;
    }

    CHECK_EQ (numNoteOns, 1);
    CHECK_EQ (numNoteOffs, 1);
    CHECK_EQ (numProgramChanges, 1);
}

TEST_CASE ("LoopingMidiNode overlapping notes of the same pitch")
{
    // A note overlapping the next note of the same pitch used to be exported with
    // no note-off, giving on, on, off. ExternalPlugin ignores a note-on for a note
    // that is already sounding, so the second note was never sent to the plugin
    // (Tracktion/waveform_beta#1179)
    auto& engine = *tracktion::engine::Engine::getEngines()[0];
    auto edit = Edit::createSingleTrackEdit (engine);
    auto mc = getAudioTracks (*edit)[0]->insertMIDIClip ({ 0_tp, edit->tempoSequence.toTime (8_bp) }, nullptr);

    auto& sequence = mc->getSequence();
    sequence.addNote (48, 0_bp, 2_bd, 127, 0, nullptr);
    sequence.addNote (48, BeatPosition::fromBeats (1.999999999999989), 2_bd, 100, 0, nullptr); // Overlaps by a rounding error
    sequence.addNote (60, 4_bp, 2_bd, 127, 0, nullptr);
    sequence.addNote (60, 5_bp, 2_bd, 100, 0, nullptr); // Overlaps by a beat

    for (auto timeBase : { MidiList::TimeBase::seconds, MidiList::TimeBase::beats, MidiList::TimeBase::beatsRaw })
    {
        const auto midiMessageSequence = sequence.exportToPlaybackMidiSequence (*mc, timeBase, false);

        for (int noteNumber : { 48, 60 })
        {
            std::vector<juce::MidiMessage> noteEvents;

            for (auto meh : midiMessageSequence)
                if (meh->message.isNoteOnOrOff() && meh->message.getNoteNumber() == noteNumber)
                    noteEvents.push_back (meh->message);

            REQUIRE_EQ (noteEvents.size(), static_cast<size_t> (4));
            CHECK (noteEvents[0].isNoteOn());
            CHECK (noteEvents[1].isNoteOff());
            CHECK (noteEvents[2].isNoteOn());
            CHECK (noteEvents[3].isNoteOff());

            // The first note is cut short where the second one starts
            // (the beats and seconds time bases nudge note-offs back slightly)
            CHECK_LE (noteEvents[1].getTimeStamp(), noteEvents[2].getTimeStamp());
            CHECK (juce::isWithin (noteEvents[1].getTimeStamp(), noteEvents[2].getTimeStamp(), 0.001));
        }
    }
}

TEST_CASE ("LoopingMidiNode graph rebuilds")
{
    // A rebuild that doesn't change the clip carries on with the old node's generator, so
    // it doesn't have to be recreated and walked from the clip's start (Tracktion/tracktion_engine#524)
    using namespace looping_midi_test_helpers;

    auto& engine = *tracktion::engine::Engine::getEngines()[0];
    auto edit = Edit::createSingleTrackEdit (engine);

    const auto loopRange = BeatRange (0_bp, 4_bp);
    const auto clipRange = BeatRange (0_bp, 16_bp);
    const auto clipID = EditItemID::fromRawID (1234);
    const auto duration = edit->tempoSequence.toTime (16_bp).inSeconds();

    // Notes every half beat, three quarters of a beat long, so one is always on
    auto createSequence = [] (int firstNoteNumber)
    {
        juce::MidiMessageSequence seq;

        for (int i = 0; i < 8; ++i)
        {
            seq.addEvent (juce::MidiMessage::noteOn (1, firstNoteNumber + i, (juce::uint8) 100), i * 0.5);
            seq.addEvent (juce::MidiMessage::noteOff (1, firstNoteNumber + i), i * 0.5 + 0.75);
        }

        seq.updateMatchedPairs();
        return seq;
    };

    // A rebuild reuses the generator only if the clip is unchanged
    {
        const QuantisationType noQuantisation;
        auto dynamicOffset = std::make_shared<BeatDuration>();

        auto createGenerator = [&] (juce::MidiMessageSequence seq, BeatDuration offset, const QuantisationType& quantisation)
        {
            return std::make_unique<GeneratorAndNoteList> (std::vector<juce::MidiMessageSequence> { std::move (seq) },
                                                           clipRange, loopRange, offset, quantisation, nullptr, 0.0f);
        };

        auto rebuild = [&] (GeneratorAndNoteList& newOne, const GeneratorAndNoteList& oldOne)
        {
            newOne.initialise (oldOne.getActiveNoteList(), ! newOne.hasSameContentAs (oldOne),
                               oldOne.getSequencesHash(), dynamicOffset, &oldOne);
        };

        auto original = createGenerator (createSequence (60), 0_bd, noQuantisation);
        original->initialise (nullptr, false, 0, dynamicOffset, nullptr);
        REQUIRE (original->getGenerator() != nullptr);

        auto unchanged = createGenerator (createSequence (60), 0_bd, noQuantisation);
        rebuild (*unchanged, *original);
        CHECK (unchanged->getGenerator() == original->getGenerator());
        CHECK_EQ (unchanged->getSequencesHash(), original->getSequencesHash());

        // A chain of unchanged rebuilds keeps the same one
        auto unchangedAgain = createGenerator (createSequence (60), 0_bd, noQuantisation);
        rebuild (*unchangedAgain, *unchanged);
        CHECK (unchangedAgain->getGenerator() == original->getGenerator());

        auto changedNotes = createGenerator (createSequence (72), 0_bd, noQuantisation);
        rebuild (*changedNotes, *original);
        CHECK (changedNotes->getGenerator() != nullptr);
        CHECK (changedNotes->getGenerator() != original->getGenerator());

        auto changedOffset = createGenerator (createSequence (60), 0.25_bd, noQuantisation);
        rebuild (*changedOffset, *original);
        CHECK (changedOffset->getGenerator() != nullptr);
        CHECK (changedOffset->getGenerator() != original->getGenerator());

        QuantisationType quantised;
        quantised.setType ("1/4");
        auto changedQuantisation = createGenerator (createSequence (60), 0_bd, quantised);
        rebuild (*changedQuantisation, *original);
        CHECK (changedQuantisation->getGenerator() != nullptr);
        CHECK (changedQuantisation->getGenerator() != original->getGenerator());
    }

    for (auto ts : tracktion::graph::test_utilities::getTestSetups())
    {
        MESSAGE (juce::String ("Test setup: sample rate SR, block size BS, random blocks RND")
                    .replace ("SR", juce::String (ts.sampleRate))
                    .replace ("BS", juce::String (ts.blockSize))
                    .replace ("RND", ts.randomiseBlockSizes ? "Y" : "N").toStdString());

        // Plays the clip with notes starting at firstNoteNumber, then replaces the graph with one with notes
        // starting at secondNoteNumber (or doesn't) at 6.2 beats, in the middle of a note, and plays the rest.
        // onSwap is called with the playing node and the one replacing it, once that has been initialised
        using OnSwap = std::function<void (const LoopingMidiNode&, const LoopingMidiNode&)>;

        auto play = [&] (int firstNoteNumber, std::optional<int> secondNoteNumber, OnSwap onSwap = {})
        {
            tracktion::graph::PlayHead playHead;
            playHead.setScrubbingBlockLength (timeToSample (0.08, ts.sampleRate));
            tracktion::graph::PlayHeadState playHeadState (playHead);
            ProcessState processState (playHeadState, edit->tempoSequence);
            playHead.playSyncedToRange ({ 0, std::numeric_limits<int64_t>::max() });

            auto createNode = [&] (int firstNote)
            {
                return std::make_unique<LoopingMidiNode> (std::vector<juce::MidiMessageSequence> { createSequence (firstNote) },
                                                          juce::Range<int> (1, 2), false,
                                                          clipRange, loopRange, 0_bd,
                                                          LiveClipLevel(), processState, clipID,
                                                          QuantisationType(), nullptr, 0.0f);
            };

            auto firstNode = createNode (firstNoteNumber);
            const auto& firstNodeRef = *firstNode;

            graph::test_utilities::TestProcess<TracktionNodePlayer> testProcess (std::make_unique<TracktionNodePlayer> (std::move (firstNode), processState,
                                                                                                                        ts.sampleRate, ts.blockSize,
                                                                                                                        getPoolCreatorFunction (ThreadPoolStrategy::realTime)),
                                                                                 ts, 0, duration, false);
            testProcess.setPlayHead (&playHead);

            const auto swapSample = (int) std::llround (edit->tempoSequence.toTime (BeatPosition::fromBeats (6.2)).inSeconds() * ts.sampleRate);
            testProcess.process (swapSample);

            if (secondNoteNumber)
            {
                auto secondNode = createNode (*secondNoteNumber);
                const auto& secondNodeRef = *secondNode;
                testProcess.setNode (std::move (secondNode));

                // The first node is still the one playing until the next block is processed
                if (onSwap)
                    onSwap (firstNodeRef, secondNodeRef);
            }

            return std::pair { testProcess.processAll(), swapSample };
        };

        // An unchanged rebuild plays the same as no rebuild
        {
            const auto [uninterrupted, swapSample] = play (60, std::nullopt);
            int numSwaps = 0;
            const auto [rebuilt, unused] = play (60, 60, [&] (auto& playing, auto& replacement)
                                                         {
                                                             ++numSwaps;
                                                             REQUIRE (LoopingMidiNodeTestAccess::getGenerator (playing) != nullptr);
                                                             CHECK (LoopingMidiNodeTestAccess::getGenerator (replacement)
                                                                      == LoopingMidiNodeTestAccess::getGenerator (playing));
                                                         });
            CHECK_EQ (numSwaps, 1);
            juce::ignoreUnused (swapSample, unused);

            CHECK_GT (uninterrupted->midi.getNumEvents(), 0);
            CHECK_EQ (rebuilt->midi.getNumEvents(), uninterrupted->midi.getNumEvents());

            auto rebuiltIter = rebuilt->midi.begin();

            for (const auto metadata : uninterrupted->midi)
            {
                REQUIRE (rebuiltIter != rebuilt->midi.end());
                const auto rebuiltMetadata = *rebuiltIter++;

                CHECK_EQ (rebuiltMetadata.samplePosition, metadata.samplePosition);
                CHECK (rebuiltMetadata.getMessage().getRawDataSize() == metadata.getMessage().getRawDataSize());
                CHECK (std::memcmp (rebuiltMetadata.data, metadata.data, (size_t) metadata.numBytes) == 0);
            }
        }

        // A rebuild with changed notes stops notes no longer playing
        {
            int numSwaps = 0;
            const auto [rebuilt, swapSample] = play (60, 72, [&] (auto& playing, auto& replacement)
                                                             {
                                                                 ++numSwaps;
                                                                 REQUIRE (LoopingMidiNodeTestAccess::getGenerator (replacement) != nullptr);
                                                                 CHECK (LoopingMidiNodeTestAccess::getGenerator (replacement)
                                                                          != LoopingMidiNodeTestAccess::getGenerator (playing));
                                                             });
            CHECK_EQ (numSwaps, 1);

            // At 6.2 beats, note 64 (from 6 to 6.75 beats) is on and has to be stopped at the swap
            bool noteStoppedAtSwap = false;
            std::array<int, 128> numNotesOn {};

            for (const auto metadata : rebuilt->midi)
            {
                const auto m = metadata.getMessage();

                if (m.isNoteOn())
                {
                    ++numNotesOn[(size_t) m.getNoteNumber()];
                }
                else if (m.isNoteOff())
                {
                    --numNotesOn[(size_t) m.getNoteNumber()];

                    if (m.getNoteNumber() == 64 && metadata.samplePosition == swapSample)
                        noteStoppedAtSwap = true;
                }

                if (metadata.samplePosition >= swapSample && m.isNoteOn())
                    CHECK_GE (m.getNoteNumber(), 72);
            }

            CHECK (noteStoppedAtSwap);

            for (auto n : numNotesOn)
                CHECK_EQ (n, 0);
        }
    }
}

} // TEST_SUITE

} // namespace tracktion::inline engine

#endif //ENGINE_UNIT_TESTS_LOOPINGMIDINODE
