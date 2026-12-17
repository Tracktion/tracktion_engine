/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS

#include "../../3rd_party/doctest/tracktion_doctest.hpp"
#include "../../tracktion_graph/tracktion_graph/tracktion_TestUtilities.h"
#include "../testing/tracktion_EnginePlayer.h"
#include "tracktion_PluginScanHelpers.h"

namespace tracktion::inline engine
{

#if ENGINE_UNIT_TESTS_PDC

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("PitchShiftPlugin Latency")
    {
        HostedAudioDeviceInterface::Parameters p;

        auto& engine = *Engine::getEngines()[0];
        engine.getPluginManager().createBuiltInType<LatencyPlugin>();
        auto edit = engine::test_utilities::createTestEdit (engine, 2, Edit::EditRole::forEditing);

        const auto duration = 3_td;
        const auto numFrames = toSamples (duration, p.sampleRate);

        const auto transientPos = 1_tp;
        const auto transientFile = graph::test_utilities::getTransientFile<juce::WavAudioFormat> (p.sampleRate, duration, transientPos, 0.5f);
        const auto af = AudioFile (engine, transientFile->getFile());

        auto track1 = getAudioTracks (*edit)[0];
        insertWaveClip (*track1, {}, transientFile->getFile(), { { 0_tp, duration } }, DeleteExistingClips::no);

        auto track2 = getAudioTracks (*edit)[1];
        insertWaveClip (*track2, {}, transientFile->getFile(), { { 0_tp, duration } }, DeleteExistingClips::no);

        auto testTransient = [&] (auto plugin, bool shouldCheck)
        {
            auto player = test_utilities::createEnginePlayer (*edit, p, { af });
            player->process (numFrames);
            auto output = player->getOutput();
            const auto expectedTransientSample = toSamples (transientPos + TimeDuration::fromSeconds (plugin->getLatencySeconds()), p.sampleRate);

            auto f = graph::test_utilities::writeToTemporaryFile<juce::WavAudioFormat> (output, p.sampleRate, 0);
            auto transient = graph::test_utilities::findFirstNonZeroSample (output.getChannel (0));

            if (shouldCheck)
            {
                CHECK (transient);

                if (transient)
                {
                    CHECK_LT (std::abs (transient->first - expectedTransientSample), 5); // 5 sample tolerance
                    CHECK_GT (transient->first, 0.5f);
                }
            }
            else
            {
                MESSAGE (std::to_string (transient.has_value()));

                if (transient)
                {
                    MESSAGE ("Transient diff frames: " << std::to_string (std::abs (transient->first - expectedTransientSample))); // 5 sample tolerance
                    MESSAGE (std::to_string (static_cast<float> (transient->first) > 0.5f));
                }
            }
        };

        [[ maybe_unused ]] auto insertAndTest = [&] (auto mode, bool shouldCheck)
        {
            auto pitchShiftPlugin = insertNewPlugin<PitchShiftPlugin> (*track1);
            pitchShiftPlugin->mode = mode;
            testTransient (pitchShiftPlugin, shouldCheck);
        };

        SUBCASE ("LatencyPlugin")
        {
            auto latencyPlugin = insertNewPlugin<LatencyPlugin> (*track1);
            latencyPlugin->latencyTimeSeconds = 0.25f;
            testTransient (latencyPlugin, true);
        }

       #if TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH
        SUBCASE ("soundtouchNormal")
        {
            insertAndTest (TimeStretcher::soundtouchNormal, false);
        }

        SUBCASE ("soundtouchBetter")
        {
           insertAndTest (TimeStretcher::soundtouchBetter, false);
        }
       #endif

       #if TRACKTION_ENABLE_TIMESTRETCH_RUBBERBAND
        SUBCASE ("rubberbandPercussive")
        {
            insertAndTest (TimeStretcher::rubberbandPercussive, false);
        }

        SUBCASE ("rubberbandMelodic")
        {
            insertAndTest (TimeStretcher::rubberbandMelodic, false);
        }
       #endif
    }
}

template<typename AudioFormatType>
static std::unique_ptr<juce::TemporaryFile> getSinFile (double sampleRate)
{
    // Create a 1s sin buffer
    juce::AudioBuffer<float> buffer (1, (int) sampleRate);
    juce::dsp::Oscillator<float> osc ([] (float in) { return std::sin (in); });
    osc.setFrequency (220.0);
    osc.prepare ({ double (sampleRate), uint32_t (sampleRate), 1 });

    float* samples = buffer.getWritePointer (0);
    int numSamples = buffer.getNumSamples();

    for (int i = 0; i < numSamples; ++i)
        samples[i] = osc.processSample (0.0);

    // Then write it to a temp file
    AudioFormatType format;
    auto f = std::make_unique<juce::TemporaryFile> (format.getFileExtensions()[0]);

    if (auto fileStream = std::unique_ptr<juce::OutputStream> (f->getFile().createOutputStream()))
    {
        const int numQualityOptions = format.getQualityOptions().size();
        const int qualityOptionIndex = numQualityOptions == 0 ? 0 : (numQualityOptions / 2);
        const int bitDepth = format.getPossibleBitDepths().contains (16) ? 16 : 32;

        if (auto writer = std::unique_ptr<juce::AudioFormatWriter> (AudioFormatType().createWriterFor (fileStream,
                                                                                                       juce::AudioFormatWriterOptions()
                                                                                                        .withSampleRate (sampleRate)
                                                                                                        .withNumChannels (1)
                                                                                                        .withBitsPerSample (bitDepth)
                                                                                                        .withQualityOptionIndex (qualityOptionIndex))))
        {
            fileStream.release();
            writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
        }
    }

    return f;
}

static void expectPeak (Edit& edit, TimeRange tr, juce::Array<Track*> tracks, float expectedPeak)
{
    auto blockSize = edit.engine.getDeviceManager().getBlockSize();
    auto stats = Renderer::measureStatistics ("PDC Tests", edit, tr, toBitSet (tracks), blockSize);
    MESSAGE ("Stats: peak " * juce::String (stats.peak).toStdString()
             * ", avg " * juce::String (stats.average).toStdString()
             * ", duration " * juce::String (stats.audioDuration).toStdString());
    CHECK_MESSAGE (juce::isWithin (stats.peak, expectedPeak, 0.001f), (juce::String ("Expected peak: ") + juce::String (expectedPeak, 4)).toStdString());
}

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("PDC")
    {
        auto sinFile = getSinFile<juce::WavAudioFormat> (44100.0);

        auto& engine = *Engine::getEngines()[0];
        engine.getPluginManager().createBuiltInType<LatencyPlugin>();

        SUBCASE ("No latency")
        {
            CHECK_EQ (sinFile->getFile().getFileExtension(), juce::String (".wav"));
            auto edit = engine::test_utilities::createTestEdit (engine, 2);
            auto track1 = getAudioTracks (*edit)[0];
            auto track2 = getAudioTracks (*edit)[1];
            CHECK (track1 != track2);

            // Add sin file
            {
                AudioFile af (engine, sinFile->getFile());
                CHECK (af.isValid());
                CHECK (af.getLength() == 1.0);

                for (auto t : { track1, track2 })
                {
                    auto clip = t->insertWaveClip ("sin", af.getFile(), {{ TimePosition(), TimePosition::fromSeconds (af.getLength()) }}, false);
                    CHECK_EQ (clip->getPosition().getStart(), TimePosition());
                    CHECK_EQ (clip->getPosition().getEnd(), TimePosition::fromSeconds (1.0));
                }
            }

            expectPeak (*edit, { 0.0s, TimePosition (1.0s) }, { track1, track2 }, 2.0f);

            // Set end to 0.5s for volume off
            track1->getClips()[0]->setPosition ({{ TimePosition(), TimePosition::fromSeconds (0.5) }});
            expectPeak (*edit, { 0.0s, TimePosition (0.5s) }, { track1, track2 }, 2.0f);
            expectPeak (*edit, { 0.5s, TimePosition (1.0s) }, { track1, track2 }, 1.0f);

            engine.getAudioFileManager().releaseAllFiles();
            edit->getTempDirectory (false).deleteRecursively();
        }

        SUBCASE ("Source file with different sample rate")
        {
            auto sinFile96Ogg = getSinFile<juce::OggVorbisAudioFormat> (96000.0);
            CHECK_EQ (sinFile96Ogg->getFile().getFileExtension(), juce::String (".ogg"));
            auto edit = engine::test_utilities::createTestEdit (engine, 2);
            auto track1 = getAudioTracks (*edit)[0];

            // Add sin file
            {
                AudioFile af (engine, sinFile96Ogg->getFile());
                CHECK (af.isValid());
                CHECK (af.getLength() == 1.0);

                for (auto t : { track1 })
                {
                    auto clip = t->insertWaveClip ("sin", af.getFile(), {{ TimePosition(), TimePosition::fromSeconds (af.getLength()) }}, false);
                    CHECK_EQ (clip->getPosition().getStart(), TimePosition());
                    CHECK_EQ (clip->getPosition().getEnd(), TimePosition::fromSeconds (1.0));
                }
            }

            expectPeak (*edit, { 0.0s, TimePosition (1.0s) }, { track1 }, 1.0f);

            engine.getAudioFileManager().releaseAllFiles();
            edit->getTempDirectory (false).deleteRecursively();
        }
    }
}

#endif

#if ENGINE_UNIT_TESTS_MODIFIERS

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("Modified Parameter Values")
    {
        auto& engine = *Engine::getEngines()[0];

        const juce::TemporaryFile tempFile (".tracktionedit");
        const auto editFile = tempFile.getFile();

        const float macroParameterValue = 0.3f;
        const float modifierValue = 0.5f;
        const float modifierOffset = 0.2f;

        // 1. create a new edit and add rack with a macro parameter
        {
            editFile.deleteFile();

            auto edit = createEmptyEdit (engine, editFile);
            auto rackType = edit->getRackList().addNewRack();
            auto volumePlugin = edit->getPluginCache().createNewPlugin (VolumeAndPanPlugin::xmlTypeName, {});

            // Add plugin to rack
            rackType->addPlugin (volumePlugin, {}, true);

            // Add macro parameter
            const auto macroParameter = rackType->getMacroParameterListForWriting().createMacroParameter();
            macroParameter->setNormalisedParameter (macroParameterValue, juce::NotificationType::sendNotification);
            CHECK (std::abs (getValueAt (*macroParameter, -1s) - macroParameterValue) <= 0.001f);

            auto volumeAndPan = dynamic_cast<VolumeAndPanPlugin*> (volumePlugin.get());
            auto volParam = volumeAndPan->volParam;
            volParam->setNormalisedParameter (0.0f, juce::NotificationType::sendNotification);
            volParam->addModifier (*macroParameter, modifierValue, modifierOffset, 0.5f);
            CHECK (volParam->isAutomationActive());

            CHECK (std::abs (volParam->getCurrentValue() - 0.35f) <= 0.001f);

            CHECK (std::abs (volParam->getCurrentBaseValue() - volParam->valueRange.convertFrom0to1 (0.0f)) <= 0.001f);
            CHECK (std::abs (volParam->getCurrentValue() - volParam->valueRange.convertFrom0to1 (modifierOffset + modifierValue * macroParameterValue)) <= 0.001f);
            CHECK (std::abs (volParam->getCurrentModifierValue() - (volParam->valueRange.convertFrom0to1 (modifierOffset + modifierValue * macroParameterValue) - volParam->getCurrentBaseValue())) <= 0.001f);

            // volume="0.35" is saved in the plugin state xml
            EditFileOperations (*edit).save (true, true, false);
        }

        // 2. Load previously saved edit and check the parameter value
        {
            auto edit = loadEditFromFile (engine, editFile);
            auto rackType = edit->getRackList().getRackType (0);

            auto mpl = rackType->getMacroParameterList();
            CHECK (mpl != nullptr);
            CHECK_EQ (mpl->getMacroParameters().size(), 1);
            const auto macroParameter = mpl->getMacroParameters()[0];
            CHECK (macroParameter != nullptr);
            CHECK (std::abs (getValueAt (*macroParameter, -1s) - macroParameterValue) <= 0.001f);

            auto volumeAndPan = dynamic_cast<VolumeAndPanPlugin*> (rackType->getPlugins().getFirst());
            auto volParam = volumeAndPan->volParam;
            CHECK (volParam->isAutomationActive());

            CHECK (std::abs (volParam->getCurrentBaseValue() - volParam->valueRange.convertFrom0to1 (0.0f)) <= 0.001f);
            CHECK (std::abs (volParam->getCurrentValue() - volParam->valueRange.convertFrom0to1 (modifierOffset + modifierValue * macroParameterValue)) <= 0.001f);
            CHECK (std::abs (volParam->getCurrentModifierValue() - (volParam->valueRange.convertFrom0to1 (modifierOffset + modifierValue * macroParameterValue) - volParam->getCurrentBaseValue())) <= 0.001f);

            CHECK (std::abs (volParam->getCurrentValue() - 0.35f) <= 0.001f);
        }
    }
}


//==============================================================================
//==============================================================================
TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("Modifiers in Racks")
    {
        // Add a Modifier to a Rack and ensure the input isn't present on the output
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 1, Edit::forEditing);

        auto rackType = edit->getRackList().addNewRack();
        auto modifier = rackType->getModifierList().insertModifier (juce::ValueTree (IDs::ENVELOPEFOLLOWER), 0, nullptr);
        CHECK(rackType->addConnection (EditItemID(), 1, modifier->itemID, 1));
        CHECK(rackType->addConnection (EditItemID(), 2, modifier->itemID, 2));

        auto& track = *getAudioTracks (*edit)[0];
        auto fileLength = 5_td;
        auto squareFile = graph::test_utilities::getSquareFile<juce::WavAudioFormat> (44100.0, fileLength.inSeconds());
        auto squareAudioFile = AudioFile (engine, squareFile->getFile());
        insertWaveClip (track, {}, squareFile->getFile(),
                        ClipPosition {{ 0_tp, fileLength }}, DeleteExistingClips::no);

        // Check square clip is audible
        {
            auto player = test_utilities::createEnginePlayer (*edit, {}, { squareAudioFile });
            auto buffer = process (*player, fileLength);

            CHECK_GT(getRMS (toBufferView (buffer).getChannel (0)), 0.98f);
        }

        // Now add Rack and clip shouldn't be heard
        {
            [[maybe_unused]] auto rackInstance = track.pluginList.insertPlugin (RackInstance::create (*rackType), 0);

            edit->getTransport().setPosition (0_tp);
            auto player = test_utilities::createEnginePlayer (*edit, {}, { squareAudioFile });
            auto buffer = process (*player, fileLength);

            CHECK_LT(getRMS (toBufferView (buffer).getChannel (0)), 0.01f);
        }
    }

    TEST_CASE ("Modifier value history")
    {
        // Plays an LFO for longer than the stored history so the ring buffer
        // wraps, then checks getValues returns the most recent values first
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 1, Edit::forEditing);
        auto& track = *getAudioTracks (*edit)[0];

        auto lfo = track.getModifierList()->insertModifier (juce::ValueTree (IDs::LFO), 0, nullptr);
        REQUIRE (lfo != nullptr);
        track.getVolumePlugin()->volParam->addModifier (*lfo);

        auto player = test_utilities::createEnginePlayer (*edit, {});
        process (*player, Modifier::maxHistoryTime + 1s);

        const auto sampleRate = lfo->getSampleRate();
        const auto values = lfo->getValues (Modifier::maxHistoryTime);
        REQUIRE (values.size() == (size_t) tracktion::toSamples (Modifier::maxHistoryTime, sampleRate));

        for (auto i : { 0, 1, 100, 1000, 44100, (int) values.size() - 1 })
            CHECK (std::abs (values[(size_t) i] - lfo->getValueAt (TimeDuration::fromSamples (i, sampleRate))) < 0.001f);

        // The values aren't all the same so the order is actually being tested
        CHECK (*std::min_element (values.begin(), values.end()) < *std::max_element (values.begin(), values.end()));

        const auto halfSecond = TimeDuration::fromSeconds (0.5);
        CHECK (lfo->getValues (halfSecond).size() == (size_t) tracktion::toSamples (halfSecond, sampleRate));
    }

    TEST_CASE ("Custom Modifier types")
    {
        // An app can add its own Modifier type by registering it with the ModifierManager
        // and adjust the value an assignment uses with getSourceValue
        static const juce::Identifier constantModifierType ("CONSTANTMODIFIER");

        struct ConstantModifier : public Modifier
        {
            ConstantModifier (Edit& e, const juce::ValueTree& v) : Modifier (e, v) {}

            ~ConstantModifier() override
            {
                notifyListenersOfDeletion();

                for (auto p : getAutomatableParameters())
                    p->detachFromCurrentValue();

                deleteAutomatableParameters();
            }

            using Modifier::initialise;
            void initialise() override                                  { restoreChangedParametersFromState(); }
            float getCurrentValue() override                            { return 0.5f; }
            ProcessingPosition getProcessingPosition() override         { return ProcessingPosition::preFX; }
            void applyToBuffer (const PluginRenderContext&) override    { ++numBuffersProcessed; }
            juce::String getName() const override                       { return "Constant"; }
            juce::String getSelectableDescription() override            { return getName(); }

            struct Assignment : public AutomatableParameter::ModifierAssignment
            {
                Assignment (const juce::ValueTree& v, const ConstantModifier& m)
                    : AutomatableParameter::ModifierAssignment (m.edit, v), modifierID (m.itemID)
                {
                }

                bool isForModifierSource (const ModifierSource& source) const override
                {
                    if (auto m = dynamic_cast<const ConstantModifier*> (&source))
                        return m->itemID == modifierID;

                    return false;
                }

                float getSourceValue (float sourceValue) override
                {
                    const auto v = sourceValueOverride.load();
                    return v >= 0.0f ? v : sourceValue;
                }

                const EditItemID modifierID;
                std::atomic<float> sourceValueOverride { -1.0f };
            };

            AutomatableParameter::ModifierAssignment* createAssignment (const juce::ValueTree& v) override
            {
                return new Assignment (v, *this);
            }

            std::atomic<int> numBuffersProcessed { 0 };
        };

        struct NoDeviceManagerBehaviour : public EngineBehaviour
        {
            bool autoInitialiseDeviceManager() override     { return false; }
        };

        // NB: this temporarily becomes Engine::instance; safe here because the engine
        // TestRunner never calls Engine::getInstance() and other tests use getEngines().
        // A type is registered with one Engine, so the test uses its own
        Engine engine { juce::String ("tracktion_custom_modifier_test"), nullptr, std::make_unique<NoDeviceManagerBehaviour>() };
        auto& otherEngine = *Engine::getEngines()[0];
        REQUIRE (&otherEngine != &engine);

        // The engine's own Modifiers are registered in the same way
        CHECK (ModifierList::isModifier (engine, IDs::LFO));
        CHECK (ModifierList::isModifier (otherEngine, IDs::LFO));

        CHECK (! ModifierList::isModifier (engine, constantModifierType));
        engine.getModifierManager().createBuiltInType<ConstantModifier> (constantModifierType);
        CHECK (ModifierList::isModifier (engine, constantModifierType));
        CHECK (! ModifierList::isModifier (otherEngine, constantModifierType));
        CHECK (ModifierList::isModifier (constantModifierType));

        const juce::TemporaryFile tempFile (".tracktionedit");
        const auto editFile = tempFile.getFile();

        auto getCurrentNormalisedValue = [] (AutomatableParameter& p)
        {
            return p.valueRange.convertTo0to1 (p.getCurrentValue());
        };

        {
            auto edit = createEmptyEdit (engine, editFile);
            edit->ensureNumberOfAudioTracks (1);
            auto& track = *getAudioTracks (*edit)[0];
            auto volParam = track.getVolumePlugin()->volParam;
            volParam->setNormalisedParameter (0.0f, juce::sendNotification);

            // Builds the graph and clears any restart building it leaves pending
            auto player = test_utilities::createEnginePlayer (*edit, {});
            process (*player, 0.1s);
            edit->dispatchPendingUpdatesSynchronously();
            process (*player, 0.1s);

            // Adding the Modifier while playing has to restart the graph for it to be processed
            auto mod = track.getModifierList()->insertModifier (juce::ValueTree (constantModifierType), 0, nullptr);
            auto constantMod = dynamic_cast<ConstantModifier*> (mod.get());
            REQUIRE (constantMod != nullptr);
            CHECK_EQ (track.getModifierList()->getModifiers().size(), 1);

            edit->dispatchPendingUpdatesSynchronously();
            process (*player, 0.1s);
            CHECK (constantMod->numBuffersProcessed > 0);

            // Assigned, it modulates the parameter
            auto assignment = volParam->addModifier (*mod);
            REQUIRE (assignment != nullptr);
            CHECK (volParam->isAutomationActive());

            edit->dispatchPendingUpdatesSynchronously();
            process (*player, 0.1s);
            CHECK (std::abs (getCurrentNormalisedValue (*volParam) - 0.5f) <= 0.001f);

            // The assignment can change the source value it uses
            auto constantAssignment = dynamic_cast<ConstantModifier::Assignment*> (assignment.get());
            REQUIRE (constantAssignment != nullptr);
            constantAssignment->sourceValueOverride = 0.25f;
            process (*player, 0.1s);
            CHECK (std::abs (getCurrentNormalisedValue (*volParam) - 0.25f) <= 0.001f);
            constantAssignment->sourceValueOverride = -1.0f;

            player.reset();
            EditFileOperations (*edit).save (true, true, false);
        }

        // It survives a save and reload
        {
            auto edit = loadEditFromFile (engine, editFile);
            auto& track = *getAudioTracks (*edit)[0];
            auto mods = track.getModifierList()->getModifiers();
            REQUIRE_EQ (mods.size(), 1);
            CHECK (dynamic_cast<ConstantModifier*> (mods.getFirst().get()) != nullptr);

            auto volParam = track.getVolumePlugin()->volParam;
            CHECK_EQ (volParam->getAssignments().size(), 1);
            CHECK (volParam->isAutomationActive());

            auto player = test_utilities::createEnginePlayer (*edit, {});
            process (*player, 0.1s);
            CHECK (std::abs (getCurrentNormalisedValue (*volParam) - 0.5f) <= 0.001f);
        }
    }
}


#endif


#if ENGINE_UNIT_TESTS_AUTOMATION
TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("Plugin automation")
    {
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 1);
        auto volParam = getAudioTracks(*edit)[0]->getVolumePlugin()->volParam;
        auto& volCurve = volParam->getCurve();

        // Add point with curve=1 to give a square shape
        volCurve.addPoint (0_tp, 1.0f, 1.0f, nullptr);
        CHECK_EQ (getValueAt (*volParam, 0_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 5_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 10_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 15_tp), 1.0f);

        volCurve.addPoint (10_tp, 0.0f, 1.0f, nullptr);
        CHECK_EQ (getValueAt (*volParam, 0_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 5_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 9.9_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 10_tp), 1.0f);
        CHECK_EQ (getValueAt (*volParam, 10.1_tp), 0.0f);
        CHECK_EQ (getValueAt (*volParam, 15_tp), 0.0f);

        // Now check the same with an automation iterator
        {
            AutomationIterator iter (*volParam);
            auto setAndGet = [&iter] (auto t) { iter.setPosition (t); return iter.getCurrentValue(); };
            CHECK_EQ (setAndGet (0_tp), 1.0f);
            CHECK_EQ (setAndGet (5_tp), 1.0f);
            CHECK_EQ (setAndGet (9.9_tp), 1.0f);
            CHECK_EQ (setAndGet (10_tp), 1.0f);
            CHECK_EQ (setAndGet (10.1_tp), 0.0f);
            CHECK_EQ (setAndGet (15_tp), 0.0f);
        }
    }

    TEST_CASE ("Automation active")
    {
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 1);
        auto track = getAudioTracks(*edit)[0];
        auto volPlugin = track->getVolumePlugin();
        auto volParam = volPlugin->volParam;
        CHECK(! volPlugin->isAutomationNeeded());
        CHECK(! volParam->isAutomationActive());
        CHECK(! volPlugin->isActiveParameter (*volParam));

        auto& volCurve = volParam->getCurve();

        SUBCASE("AutomationCurve")
        {
            volCurve.addPoint (0_tp, 1.0f, 0.0f, nullptr);
            CHECK(volParam->isAutomationActive());
            CHECK(volPlugin->isAutomationNeeded());
            CHECK(volPlugin->isActiveParameter (*volParam));

            volCurve.removePoint (0, nullptr);
            CHECK(! volParam->isAutomationActive());
            CHECK(! volPlugin->isAutomationNeeded());
            CHECK(! volPlugin->isActiveParameter (*volParam));
        }

        SUBCASE("AutomationCurve after Edit load")
        {
            // Need to add two points as a curve with a single point is considered empty
            volCurve.addPoint (0_tp, 1.0f, 0.0f, nullptr);
            volCurve.addPoint (1_tp, 0.0f, 0.0f, nullptr);

            CHECK(volParam->isAutomationActive());
            CHECK(volPlugin->isAutomationNeeded());
            CHECK(volPlugin->isActiveParameter (*volParam));

            auto editState = edit->state.createCopy();
            volParam.reset();
            edit.reset();

            {
                auto newEdit = loadEditFromState (engine, editState);
                auto newTrack = getAudioTracks (*newEdit)[0];
                auto newVolPlugin = newTrack->getVolumePlugin();
                auto newVolParam = newVolPlugin->volParam;
                CHECK(newVolParam->isAutomationActive());
                CHECK(newVolPlugin->isAutomationNeeded());
                CHECK(newVolPlugin->isActiveParameter (*newVolParam));
            }
        }

        SUBCASE("Macro")
        {
            auto& macroList = volPlugin->getMacroParameterListForWriting();
            auto macroParam = macroList.createMacroParameter();
            auto assignment = volParam->addModifier (*macroParam);
            CHECK(volParam->isAutomationActive());
            CHECK(volPlugin->isAutomationNeeded());
            CHECK(volPlugin->isActiveParameter (*volParam));
            CHECK(! macroParam->isAutomationActive());
            CHECK(! macroList.isAutomationNeeded());

            auto& macroParamCurve = macroParam->getCurve();
            macroParamCurve.addPoint (0_tp, 1.0f, 0.0f, nullptr);
            CHECK(macroParam->isAutomationActive());
            CHECK(macroList.isAutomationNeeded());

            volParam->removeModifier (*assignment);
            CHECK(! volParam->isAutomationActive());
            CHECK(! volPlugin->isAutomationNeeded());
            CHECK(! volPlugin->isActiveParameter (*volParam));
            CHECK(macroParam->isAutomationActive());
            CHECK(macroList.isAutomationNeeded());
        }

        SUBCASE("Modifier")
        {
            auto modifierList = track->getModifierList();
            auto lfo = modifierList->insertModifier (juce::ValueTree (IDs::LFO), 0, nullptr);
            volParam->addModifier (*lfo);
            CHECK(volParam->isAutomationActive());
            CHECK(volPlugin->isAutomationNeeded());
            CHECK(volPlugin->isActiveParameter (*volParam));

            volParam->removeModifier (*lfo);
            CHECK(! volParam->isAutomationActive());
            CHECK(! volPlugin->isAutomationNeeded());
            CHECK(! volPlugin->isActiveParameter (*volParam));
        }

        SUBCASE("AutomationCurveSource")
        {
            auto clip = insertMIDIClip (*track, {}, { 0_tp, 4_tp });
            auto curveList = clip->getAutomationCurveList (true);
            auto curve = curveList->addCurve (*volParam);
            CHECK(volParam->isAutomationActive());
            CHECK(volPlugin->isAutomationNeeded());
            CHECK(volPlugin->isActiveParameter (*volParam));

            curve->remove();
            CHECK(! volParam->isAutomationActive());
            CHECK(! volPlugin->isAutomationNeeded());
            CHECK(! volPlugin->isActiveParameter (*volParam));
        }
    }

    TEST_CASE ("Modifier assignment added to the tree")
    {
        // An assignment added straight to the MODIFIERASSIGNMENTS tree, without going
        // through addModifier or getAssignments, must still modulate the parameter
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 1, Edit::forEditing);
        auto track = getAudioTracks (*edit)[0];
        auto volPlugin = track->getVolumePlugin();
        auto volParam = volPlugin->volParam;
        auto& um = edit->getUndoManager();

        auto lfo = track->getModifierList()->insertModifier (juce::ValueTree (IDs::LFO), 0, nullptr);
        REQUIRE (lfo != nullptr);

        auto modifiersState = volPlugin->state.getChildWithName (IDs::MODIFIERASSIGNMENTS);
        REQUIRE (modifiersState.isValid());

        um.beginNewTransaction();
        modifiersState.addChild (createValueTree (IDs::LFO,
                                                  IDs::source, lfo->itemID,
                                                  IDs::paramID, volParam->paramID,
                                                  IDs::value, 1.0f),
                                 -1, &um);

        auto checkActive = [&] (bool shouldBeActive)
        {
            CHECK_EQ (volParam->isAutomationActive(), shouldBeActive);
            CHECK_EQ (volPlugin->isAutomationNeeded(), shouldBeActive);
            CHECK_EQ (volPlugin->isActiveParameter (*volParam), shouldBeActive);
        };

        checkActive (true);

        um.beginNewTransaction();
        um.undo();
        checkActive (false);

        um.redo();
        checkActive (true);

        // The LFO modulates the volume during playback
        auto player = test_utilities::createEnginePlayer (*edit, {});
        test_utilities::process (*player, 0.3s);
        CHECK (std::abs (volParam->getCurrentModifierValue()) > 0.001f);
    }
}
#endif

#if ENGINE_UNIT_TESTS_AUX_SEND
TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("Aux send initialising")
    {
        auto& engine = *Engine::getEngines()[0];
        auto edit = engine::test_utilities::createTestEdit (engine, 2, Edit::EditRole::forEditing);
        auto& tc = edit->getTransport();
        auto player = test_utilities::createEnginePlayer (*edit, {});

        auto audioTracks = getTracksOfType<AudioTrack> (*edit, false);
        auto send = insertNewPlugin<AuxSendPlugin> (*audioTracks[0]);
        CHECK (send->baseClassNeedsInitialising());
        edit->dispatchPendingUpdatesSynchronously();

        tc.ensureContextAllocated();
        CHECK (send->isOwnedBy (*audioTracks[0]));
        CHECK (! send->baseClassNeedsInitialising());

        send->removeFromParent();
        audioTracks[1]->pluginList.insertPlugin (send, 0, {});
        tc.ensureContextAllocated (true);
        CHECK (send->isOwnedBy (*audioTracks[1]));
        CHECK (! send->baseClassNeedsInitialising());
    }
}
#endif

TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("Rescanning an unchanged plugin keeps its info update time")
    {
        // Mimics LV2, which always gets re-described when scanning for new or updated plugins
        struct ScanTestFormat  : public juce::AudioPluginFormat
        {
            juce::PluginDescription desc;

            juce::String getName() const override                                           { return "ScanTestFormat"; }
            bool fileMightContainThisPluginType (const juce::String&) override              { return true; }
            juce::String getNameOfPluginFromIdentifier (const juce::String& s) override     { return s; }
            bool pluginNeedsRescanning (const juce::PluginDescription&) override            { return true; }
            bool doesPluginStillExist (const juce::PluginDescription&) override             { return true; }
            bool canScanForPlugins() const override                                         { return true; }
            bool isTrivialToScan() const override                                           { return true; }
            juce::FileSearchPath getDefaultLocationsToSearch() override                     { return {}; }
            bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override { return false; }

            juce::StringArray searchPathsForPlugins (const juce::FileSearchPath&, bool, bool) override
            {
                return { desc.fileOrIdentifier };
            }

            void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results, const juce::String&) override
            {
                auto d = desc;
                d.lastInfoUpdateTime = juce::Time::getCurrentTime();
                results.add (new juce::PluginDescription (d));
            }

            void createPluginInstance (const juce::PluginDescription&, double, int, PluginCreationCallback callback) override
            {
                callback (nullptr, {});
            }
        };

        auto& engine = *Engine::getEngines()[0];
        auto& list = engine.getPluginManager().knownPluginList;

        ScanTestFormat format;
        format.desc.name = "Scan Test";
        format.desc.pluginFormatName = format.getName();
        format.desc.fileOrIdentifier = "urn:tracktion:scan-test";
        format.desc.uniqueId = 1202;
        format.desc.version = "1.0";
        format.desc.lastFileModTime = juce::Time (1'000'000);

        const auto originalUpdateTime = juce::Time (2'000'000);
        auto existing = format.desc;
        existing.lastInfoUpdateTime = originalUpdateTime;
        list.addType (existing);
        const juce::ScopeGuard removeTestType { [&] { list.removeType (existing); } };

        auto rescan = [&]
        {
            juce::OwnedArray<juce::PluginDescription> found;
            list.scanAndAddFile (format.desc.fileOrIdentifier, false, found, format);
            auto desc = list.getTypeForFile (format.desc.fileOrIdentifier);
            REQUIRE (desc != nullptr);
            return desc->lastInfoUpdateTime;
        };

        SUBCASE ("Unchanged plugin")
        {
            CHECK (rescan() == originalUpdateTime);
        }

        SUBCASE ("Modified plugin file")
        {
            format.desc.lastFileModTime = juce::Time (3'000'000);
            CHECK (rescan() > originalUpdateTime);
        }

        SUBCASE ("New plugin version")
        {
            format.desc.version = "1.1";
            CHECK (rescan() > originalUpdateTime);
        }
    }
}

#if ENGINE_UNIT_TESTS_PLUGINS
TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("PluginScanHelpers: scan time limit")
    {
        auto& engine = *Engine::getEngines()[0];

        SUBCASE ("There's no time limit by default")
        {
            EngineBehaviour defaultBehaviour;
            CHECK_FALSE (defaultBehaviour.getPluginScanTimeout().has_value());
        }

        SUBCASE ("Waiting for a reply that never comes times out")
        {
            PluginScanHelpers::CustomScanner scanner (engine);
            PluginScanHelpers::PluginScanMasterProcess master (engine);
            master.launched = true; // Stands in for a child process that never replies
            master.timeout = std::chrono::milliseconds (50);

            juce::OwnedArray<juce::PluginDescription> found;
            const auto start = juce::Time::getMillisecondCounterHiRes();
            CHECK_FALSE (master.waitForReply (1, "Blocked Plugin", found, scanner));
            CHECK (juce::Time::getMillisecondCounterHiRes() - start >= 50.0);
            CHECK (master.timedOut);
            CHECK (found.isEmpty());
        }

        SUBCASE ("Without a time limit a crash is still a crash, not a time out")
        {
            PluginScanHelpers::CustomScanner scanner (engine);
            PluginScanHelpers::PluginScanMasterProcess master (engine);
            master.launched = true;
            master.crashed = true;
            master.timeout = std::nullopt;

            juce::OwnedArray<juce::PluginDescription> found;
            CHECK_FALSE (master.waitForReply (1, "Crashed Plugin", found, scanner));
            CHECK_FALSE (master.timedOut);
        }

        SUBCASE ("A crash before the time limit isn't a time out")
        {
            PluginScanHelpers::CustomScanner scanner (engine);
            PluginScanHelpers::PluginScanMasterProcess master (engine);
            master.launched = true;
            master.crashed = true;
            master.timeout = std::chrono::milliseconds (10'000);

            juce::OwnedArray<juce::PluginDescription> found;
            CHECK_FALSE (master.waitForReply (1, "Crashed Plugin", found, scanner));
            CHECK_FALSE (master.timedOut);
        }

        SUBCASE ("The child process watchdog only fires if a scan doesn't finish in time")
        {
            using Watchdog = PluginScanHelpers::PluginScanChildProcess::Watchdog;

            {
                juce::WaitableEvent fired;
                {
                    Watchdog watchdog (std::chrono::milliseconds (10'000), [&] { fired.signal(); });
                }
                CHECK_FALSE (fired.wait (100));
            }

            {
                juce::WaitableEvent fired;
                Watchdog watchdog (std::chrono::milliseconds (20), [&] { fired.signal(); });
                CHECK (fired.wait (5'000));
            }
        }
    }
}
#endif

} // namespace tracktion::inline engine

#endif //TRACKTION_UNIT_TESTS