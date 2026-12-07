/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && ENGINE_UNIT_TESTS_CLICKNODE

#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>
#include <tracktion_engine/testing/tracktion_EnginePlayer.h>
#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

namespace tracktion::inline engine
{
    namespace click_node_tests
    {
        /** An EngineBehaviour where one beat is always a crotchet. */
        struct CrotchetEngineBehaviour : public EngineBehaviour
        {
            bool autoInitialiseDeviceManager() override                 { return false; }
            bool lengthOfOneBeatDependsOnTimeSignature() override       { return false; }
        };

        struct RenderedClicks
        {
            std::vector<double> midiTimes;
            std::vector<int> midiNotes;
            std::vector<double> audioOnsets;
        };

        /** Runs a ClickGenerator over an Edit at 120bpm in the given time signature,
            returning the times of its MIDI clicks, their notes and the onsets of its audio clicks.
        */
        inline RenderedClicks renderClicks (Engine& engine, const juce::String& timeSig, TimeDuration duration)
        {
            auto edit = test_utilities::createTestEdit (engine, 1, Edit::EditRole::forEditing);
            edit->tempoSequence.getTempo (0)->setBpm (120.0);
            edit->tempoSequence.getTimeSig (0)->setStringTimeSig (timeSig);
            edit->clickTrackEnabled = true;
            edit->clickTrackEmphasiseBars = true;
            edit->setClickTrackVolume (1.0f);
            edit->getTransport().ensureContextAllocated();
            [[maybe_unused]] auto bpm = edit->tempoSequence.getBpmAt (0_tp); // Updates the internal sequence

            constexpr double sampleRate = 44100.0;
            constexpr int blockSize = 512;
            const auto totalNumSamples = toSamples (duration, sampleRate);

            ClickGenerator midiGenerator (*edit, true), audioGenerator (*edit, false);
            midiGenerator.prepareToPlay (sampleRate, 0_tp);
            audioGenerator.prepareToPlay (sampleRate, 0_tp);

            RenderedClicks result;
            std::vector<float> audio;
            choc::buffer::ChannelArrayBuffer<float> block (1u, (choc::buffer::FrameCount) blockSize);
            MidiMessageArray midi;

            for (int64_t start = 0; start < totalNumSamples; start += blockSize)
            {
                const auto editTime = TimeRange (TimePosition::fromSamples (start, sampleRate),
                                                 TimePosition::fromSamples (start + blockSize, sampleRate));

                midi.clear();
                midiGenerator.processBlock (nullptr, &midi, editTime);

                for (auto& m : midi)
                {
                    if (editTime.getStart().inSeconds() + m.getTimeStamp() >= duration.inSeconds())
                        continue;

                    result.midiTimes.push_back (editTime.getStart().inSeconds() + m.getTimeStamp());
                    result.midiNotes.push_back (m.getNoteNumber());
                }

                block.clear();
                auto view = block.getView();
                audioGenerator.processBlock (&view, nullptr, editTime);

                for (choc::buffer::FrameCount i = 0; i < view.getNumFrames(); ++i)
                    audio.push_back (view.getSample (0, i));
            }

            // An onset is the first loud sample after a stretch of silence
            constexpr float threshold = 1.0e-3f;
            constexpr int minSilence = 2000;
            int samplesSinceLoud = minSilence;

            for (size_t i = 0; i < (size_t) totalNumSamples; ++i)
            {
                if (std::abs (audio[i]) > threshold)
                {
                    if (samplesSinceLoud >= minSilence)
                        result.audioOnsets.push_back ((double) i / sampleRate);

                    samplesSinceLoud = 0;
                }
                else
                {
                    ++samplesSinceLoud;
                }
            }

            return result;
        }

        /** Checks the clicks fall every interval, with the accent (big click) every clicksPerBar clicks. */
        inline void checkClicks (Engine& engine, const RenderedClicks& clicks, double interval, int clicksPerBar, TimeDuration duration)
        {
            const auto numClicks = (size_t) std::ceil (duration.inSeconds() / interval);
            const auto bigNote = Click::getMidiClickNote (engine, true);
            const auto littleNote = Click::getMidiClickNote (engine, false);

            CHECK_EQ (clicks.midiTimes.size(), numClicks);
            CHECK_EQ (clicks.audioOnsets.size(), numClicks);

            for (size_t i = 0; i < std::min ({ numClicks, clicks.midiTimes.size(), clicks.audioOnsets.size() }); ++i)
            {
                INFO ("Click " << i);
                const auto expectedTime = (double) i * interval;
                CHECK_LE (std::abs (clicks.midiTimes[i] - expectedTime), 1.0e-6);
                CHECK_EQ (clicks.midiNotes[i], (i % (size_t) clicksPerBar) == 0 ? bigNote : littleNote);
                CHECK_LE (std::abs (clicks.audioOnsets[i] - expectedTime), 1.5 / 44100.0);
            }
        }
    }

    TEST_SUITE ("tracktion_engine")
    {
        TEST_CASE ("ClickNode: clicks follow the beat when it depends on the time signature")
        {
            // A beat is a division of the time signature, so this is what isAlwaysACrotchet mode should match
            auto& engine = *Engine::getEngines()[0];
            REQUIRE (engine.getEngineBehaviour().lengthOfOneBeatDependsOnTimeSignature());

            const auto duration = 8_td;

            SUBCASE ("7/8 clicks every eighth note")
            {
                const auto clicks = click_node_tests::renderClicks (engine, "7/8", duration);
                click_node_tests::checkClicks (engine, clicks, 0.25, 7, duration);
            }

            SUBCASE ("3/2 clicks every half note")
            {
                const auto clicks = click_node_tests::renderClicks (engine, "3/2", duration);
                click_node_tests::checkClicks (engine, clicks, 1.0, 3, duration);
            }
        }

        TEST_CASE ("ClickNode: clicks follow time signature divisions in isAlwaysACrotchet mode")
        {
            // NB: this temporarily becomes Engine::instance; safe here because the
            // engine TestRunner never calls Engine::getInstance() and other tests use
            // getEngines().
            Engine engine { juce::String ("tracktion_click_node_test"), nullptr,
                            std::make_unique<click_node_tests::CrotchetEngineBehaviour>() };

            const auto duration = 8_td;

            SUBCASE ("7/8 clicks every eighth note")
            {
                const auto clicks = click_node_tests::renderClicks (engine, "7/8", duration);
                click_node_tests::checkClicks (engine, clicks, 0.25, 7, duration);
            }

            SUBCASE ("3/2 clicks every half note")
            {
                const auto clicks = click_node_tests::renderClicks (engine, "3/2", duration);
                click_node_tests::checkClicks (engine, clicks, 1.0, 3, duration);
            }
        }

        TEST_CASE("ClickNode")
        {
            auto& engine = *Engine::getEngines()[0];

            for (auto srbs : std::array<SampleRateAndBlockSize, 4>{{ { 44100.0, 2048 },
                                                                     { 44100.0, 512 },
                                                                     { 44100.0, 64 },
                                                                     { 96000.0, 2048 } }})
            {
                HostedAudioDeviceInterface::Parameters params { .sampleRate = srbs.sampleRate, .blockSize = srbs.blockSize,
                                                                .inputChannels = 0, .outputChannels = 1,
                                                                .inputNames = {}, .outputNames = {} };
                test_utilities::EnginePlayer player (engine, params);

                auto edit = engine::test_utilities::createTestEdit (engine, 1, Edit::EditRole::forEditing);
                auto& tc = edit->getTransport();

                edit->clickTrackEnabled = true;
                edit->setClickTrackVolume (1.0f);
                CHECK_EQ (edit->clickTrackGain.get(), 1.0f);
                tc.play (false);

                const auto totalNumSamples = toSamples (60_td, params.sampleRate);
                auto resultBuffer = player.process (totalNumSamples);

                auto f = graph::test_utilities::writeToTemporaryFile<juce::WavAudioFormat> (toBufferView (resultBuffer), params.sampleRate);

                CHECK_GT (resultBuffer.getRMSLevel (0, 0, resultBuffer.getNumSamples()), 0.01f);
                CHECK_GT (resultBuffer.getMagnitude (0, 0, resultBuffer.getNumSamples()), 0.5f);
            }
        }
    }
} // namespace tracktion::inline engine

#endif