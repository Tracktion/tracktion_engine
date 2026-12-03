/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS

#include "../../playback/graph/tracktion_EditNodeBuilder.h"
#include "../../playback/graph/tracktion_PluginNode.h"
#include "../../playback/graph/tracktion_TracktionNodePlayer.h"
#include "../../../tracktion_graph/tracktion_graph/tracktion_TestUtilities.h"
#include <tracktion_engine/../3rd_party/doctest/tracktion_doctest.hpp>

namespace tracktion::inline engine
{

#if ENGINE_UNIT_TESTS_EXTERNALPLUGIN

//==============================================================================
/** A minimal AudioPluginInstance with sidechain input and output buses for testing.
    Stereo main I/O + mono sidechain input + mono sidechain output.
    Total: 3 input channels, 3 output channels. Main bus: 2 in, 2 out.
*/
class SidechainTestPlugin  : public juce::AudioPluginInstance
{
public:
    SidechainTestPlugin()
        : juce::AudioPluginInstance (BusesProperties()
                                        .withInput  ("Input",     juce::AudioChannelSet::stereo(), true)
                                        .withOutput ("Output",    juce::AudioChannelSet::stereo(), true)
                                        .withInput  ("Sidechain", juce::AudioChannelSet::mono(),   true)
                                        .withOutput ("SC Monitor", juce::AudioChannelSet::mono(),  true))
    {
    }

    void fillInPluginDescription (juce::PluginDescription& d) const override
    {
        d.name = "SidechainTestPlugin";
        d.pluginFormatName = "Test";
        d.fileOrIdentifier = "SidechainTestPlugin";
        d.descriptiveName = "Test plugin with sidechain";
        d.numInputChannels = getTotalNumInputChannels();
        d.numOutputChannels = getTotalNumOutputChannels();
        d.isInstrument = false;
    }

    const juce::String getName() const override { return "SidechainTestPlugin"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    using juce::AudioProcessor::processBlock;

    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        // Recorded so a test can check which signal arrived on which input channel.
        // Only read these once processing has finished
        numInputChannelsSeen = std::max (numInputChannelsSeen, b.getNumChannels());

        for (int ch = 0; ch < std::min (b.getNumChannels(), maxRecordedChannels); ++ch)
            inputPeaks[ch] = std::max (inputPeaks[ch], b.getMagnitude (ch, 0, b.getNumSamples()));
    }

    static constexpr int maxRecordedChannels = 8;
    float inputPeaks[maxRecordedChannels] = {};
    int numInputChannelsSeen = 0;
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
};

//==============================================================================
/** A plugin which replaces its parameters and what it's running when it's rebuilt, in the same
    way as a Cmajor patch, recording if anything is still in use when it's replaced.
*/
class ReplaceableParameterTestPlugin  : public SidechainTestPlugin,
                                        public ReplaceableParameterSource
{
public:
    /** What the plugin is "running". This is kept after being replaced so misuse can be recorded. */
    struct Build
    {
        std::atomic<int> numUsers { 0 };
        std::atomic<bool> isReplaced { false };

        void use (std::atomic<int>& misuseCounter)
        {
            // Replacing happens on the message thread so using an old build there is safe
            if (juce::MessageManager::existsAndIsCurrentThread())
                return;

            ++numUsers;

            if (isReplaced)
                ++misuseCounter;

            for (int i = 0; i < 200; ++i)
                core::pause();

            if (isReplaced)
                ++misuseCounter;

            --numUsers;
        }
    };

    struct Param  : public ReplaceableParameter
    {
        Param (ReplaceableParameterTestPlugin& p, juce::String paramID, float defaultValue, float max)
            : owner (p), build (*p.build.load()), pid (std::move (paramID)), value (defaultValue), maxValue (max)
        {}

        float convertValueFrom (const ReplaceableParameter& previous, float v) const override
        {
            return juce::jlimit (0.0f, 1.0f, v * static_cast<const Param&> (previous).maxValue / maxValue);
        }

        juce::String getParameterID() const override        { return pid; }
        juce::String getName (int) const override           { return pid; }
        juce::String getLabel() const override              { return {}; }
        float getDefaultValue() const override              { return 0.0f; }
        float getValue() const override                     { return value; }
        float getValueForText (const juce::String& t) const override    { return t.getFloatValue(); }

        void setValue (float v) override
        {
            build.use (owner.numMisuses);

            if (! juce::MessageManager::existsAndIsCurrentThread())
                ++owner.numValuesFromAudioThread;

            value = v;
        }

        /** Changes the value as if from the plugin's own UI. */
        void setFromPluginUI (float v)
        {
            value = v;
            sendValueChangedMessageToListeners (v);
        }

        ReplaceableParameterTestPlugin& owner;
        Build& build;
        const juce::String pid;
        std::atomic<float> value;
        const float maxValue;
    };

    struct Spec
    {
        juce::String id;
        float value = 0.0f, maxValue = 1.0f;
    };

    ReplaceableParameterTestPlugin()
    {
        rebuild ({ { "a" }, { "b" } });
        finishRebuild();
    }

    /** Swaps in a new build, suspending whilst it's swapped. N.B. no specs is a failed build. */
    void rebuild (const std::vector<Spec>& specs)
    {
        suspendProcessing (true);

        if (auto oldBuild = build.load())
        {
            oldBuild->isReplaced = true;

            if (oldBuild->numUsers > 0)
                ++numMisuses;
        }

        builds.push_back (std::make_unique<Build>());
        build = builds.back().get();
        params.clear();

        for (auto& spec : specs)
            params.push_back (std::make_shared<Param> (*this, spec.id, spec.value, spec.maxValue));
    }

    void finishRebuild()    { suspendProcessing (false); }

    ReplaceableParameterList getReplaceableParameters (const std::vector<ReplaceableParameter::Ptr>& current) override
    {
        if (params.empty())
            return { current, false, stateID };

        return { { params.begin(), params.end() }, true, stateID };
    }

    using juce::AudioProcessor::processBlock;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override
    {
        if (! isSuspended())
            build.load()->use (numMisuses);
    }

    Param* getParam (const juce::String& paramID) const
    {
        for (auto& p : params)
            if (p->pid == paramID)
                return p.get();

        return {};
    }

    uint64_t stateID = 0;
    std::atomic<int> numMisuses { 0 }, numValuesFromAudioThread { 0 };

private:
    std::vector<std::unique_ptr<Build>> builds;
    std::atomic<Build*> build { nullptr };
    std::vector<std::shared_ptr<Param>> params;
};

/** Holds an Edit with an ExternalPlugin using a ReplaceableParameterTestPlugin. */
struct ReplaceableParameterTestContext
{
    ReplaceableParameterTestContext()
    {
        pluginManager.createPluginInstance = [] (const juce::PluginDescription&, double, int, juce::String&) -> std::unique_ptr<juce::AudioPluginInstance>
                                             {
                                                 return std::make_unique<ReplaceableParameterTestPlugin>();
                                             };
        pluginManager.knownPluginList.addType (desc);
        plugin = dynamic_cast<ExternalPlugin*> (getAudioTracks (*edit)[0]->pluginList.insertPlugin (ExternalPlugin::create (engine, desc), 0).get());

        if (plugin != nullptr)
            instance = dynamic_cast<ReplaceableParameterTestPlugin*> (plugin->getAudioPluginInstance());
    }

    ~ReplaceableParameterTestContext()
    {
        plugin = nullptr;
        edit.reset();
        pluginManager.knownPluginList.removeType (desc);
        pluginManager.createPluginInstance = previousCallback;
    }

    void rebuild (const std::vector<ReplaceableParameterTestPlugin::Spec>& specs)
    {
        instance->rebuild (specs);
        plugin->forceFullReinitialise();
        instance->finishRebuild();
    }

    AutomatableParameter::Ptr getParam (const juce::String& paramID) const     { return plugin->getAutomatableParameterByID (paramID); }

    Engine& engine { *Engine::getEngines()[0] };
    PluginManager& pluginManager { engine.getPluginManager() };
    decltype (PluginManager::createPluginInstance) previousCallback { pluginManager.createPluginInstance };
    juce::PluginDescription desc { SidechainTestPlugin().getPluginDescription() };
    std::unique_ptr<Edit> edit { test_utilities::createTestEdit (engine) };
    juce::ReferenceCountedObjectPtr<ExternalPlugin> plugin;
    ReplaceableParameterTestPlugin* instance = nullptr;
};

//==============================================================================
TEST_SUITE ("tracktion_engine")
{
    TEST_CASE ("ExternalPlugin: sidechain does not inflate track channels")
    {
        // Verify the test plugin has the expected bus layout
        SidechainTestPlugin testProc;

        // Total channels include sidechain buses
        CHECK_EQ (testProc.getTotalNumInputChannels(), 3);   // stereo main + mono sidechain
        CHECK_EQ (testProc.getTotalNumOutputChannels(), 3);  // stereo main + mono SC monitor

        // Main bus channels exclude sidechain
        CHECK_EQ (testProc.getMainBusNumInputChannels(), 2);
        CHECK_EQ (testProc.getMainBusNumOutputChannels(), 2);

        // Set up the engine with a custom createPluginInstance callback
        auto& engine = *Engine::getEngines()[0];
        auto& pm = engine.getPluginManager();
        auto prevCallback = pm.createPluginInstance;

        pm.createPluginInstance =
            [&] (const juce::PluginDescription& d, double, int, juce::String&)
            -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.name == "SidechainTestPlugin")
                    return std::make_unique<SidechainTestPlugin>();

                return nullptr;
            };

        // Register the test plugin in the known plugin list so ExternalPlugin can find it
        auto pluginDesc = testProc.getPluginDescription();
        pm.knownPluginList.addType (pluginDesc);

        auto edit = test_utilities::createTestEdit (engine);
        auto track = getAudioTracks (*edit)[0];

        // Create ExternalPlugin wrapping our test processor
        auto pluginState = ExternalPlugin::create (engine, pluginDesc);
        auto pluginRef = track->pluginList.insertPlugin (pluginState, 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        // Fully initialise so the AudioPluginInstance is created
        externalPlugin->initialiseFully();
        REQUIRE (externalPlugin->getAudioPluginInstance() != nullptr);

        SUBCASE ("getNumOutputChannelsGivenInputs returns main bus outputs only")
        {
            // Should return 2 (main bus stereo), not 3 (total including SC monitor)
            CHECK_EQ (externalPlugin->getNumOutputChannelsGivenInputs (2), 2);
        }

        SUBCASE ("getBusses() reports all input buses including sidechain")
        {
            auto busses = externalPlugin->getBusses();
            CHECK_EQ (busses.inputs.size(), 2u);                              // main + sidechain
            CHECK_EQ (busses.inputs.front().getNumChannels(), 2);             // main stereo
        }

        SUBCASE ("getBusses() reports all output buses including SC monitor")
        {
            auto busses = externalPlugin->getBusses();
            CHECK_EQ (busses.outputs.size(), 2u);                             // main + SC monitor
            CHECK_EQ (busses.outputs.front().getNumChannels(), 2);            // main stereo
        }

        SUBCASE ("canSidechain still detects the sidechain bus")
        {
            CHECK (externalPlugin->canSidechain());
        }

        // Restore previous state
        pm.knownPluginList.removeType (pluginDesc);
        pm.createPluginInstance = prevCallback;
    }

    //==============================================================================
    TEST_CASE ("PluginNode: sidechain channels do not propagate to downstream nodes")
    {
        // When a plugin with a sidechain is on a track, downstream nodes (e.g. a
        // level meter inserted after the plugin) must see only the plugin's
        // main-bus output channels — not main + sidechain.
        auto& engine = *Engine::getEngines()[0];
        auto& pm = engine.getPluginManager();
        auto prevCallback = pm.createPluginInstance;

        SidechainTestPlugin testProc;

        pm.createPluginInstance =
            [&] (const juce::PluginDescription& d, double, int, juce::String&)
            -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.name == "SidechainTestPlugin")
                    return std::make_unique<SidechainTestPlugin>();

                return nullptr;
            };

        auto pluginDesc = testProc.getPluginDescription();
        pm.knownPluginList.addType (pluginDesc);

        auto edit = test_utilities::createTestEdit (engine);
        edit->ensureNumberOfAudioTracks (2);
        auto pluginTrack = getAudioTracks (*edit)[0];
        auto sidechainSourceTrack = getAudioTracks (*edit)[1];

        auto pluginState = ExternalPlugin::create (engine, pluginDesc);
        auto pluginRef = pluginTrack->pluginList.insertPlugin (pluginState, 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        externalPlugin->initialiseFully();
        REQUIRE (externalPlugin->getAudioPluginInstance() != nullptr);

        // Connect the sidechain source so the plugin reports it has a valid sidechain
        externalPlugin->setSidechainSourceID (sidechainSourceTrack->itemID);
        REQUIRE (externalPlugin->getSidechainSourceID().isValid());

        // Build the playback graph
        tracktion::graph::PlayHead playHead;
        tracktion::graph::PlayHeadState playHeadState { playHead };
        ProcessState processState { playHeadState, edit->tempoSequence };
        CreateNodeParams params { processState };
        params.sampleRate = 44100.0;
        params.blockSize = 256;
        params.forRendering = true;

        auto rootNode = createNodeForEdit (*edit, params);
        REQUIRE (rootNode != nullptr);

        // Find the PluginNode wrapping our SidechainTestPlugin, then locate the
        // node directly downstream of it (its parent in the graph). Downstream
        // consumers see that parent's channel count — that is what the bug
        // reported as 3 (main + sidechain) instead of 2 (main only).
        PluginNode* matchingPluginNode = nullptr;
        tracktion::graph::Node* downstreamOfPlugin = nullptr;

        tracktion::graph::visitNodes (*rootNode,
                                      [&] (tracktion::graph::Node& n)
                                      {
                                          if (auto pn = dynamic_cast<PluginNode*> (&n))
                                              if (&pn->getPlugin() == externalPlugin)
                                                  matchingPluginNode = pn;
                                      },
                                      true);

        REQUIRE (matchingPluginNode != nullptr);

        tracktion::graph::visitNodes (*rootNode,
                                      [&] (tracktion::graph::Node& n)
                                      {
                                          for (auto* in : n.getDirectInputNodes())
                                              if (in == matchingPluginNode)
                                                  downstreamOfPlugin = &n;
                                      },
                                      true);

        REQUIRE (downstreamOfPlugin != nullptr);

        // The plugin's main output bus is stereo; the sidechain monitor bus
        // (mono) must NOT appear in the channel count downstream.
        CHECK_EQ (downstreamOfPlugin->getNodeProperties().numberOfChannels, 2);

        // Restore previous state
        pm.knownPluginList.removeType (pluginDesc);
        pm.createPluginInstance = prevCallback;
    }

    //==============================================================================
    TEST_CASE ("PluginNode: a mono track feeding a sidechained plugin doesn't leak into the sidechain")
    {
        // A mono track into a stereo-main plugin needs a mono->stereo conversion, which
        // duplicates the source channel across both destinations. That has to happen
        // before the sidechain is summed in - run afterwards it converts the combined
        // buffer instead, overwriting the sidechain channel with a copy of the track.
        // Both orderings produce the same channel count, so only the content shows it.
        constexpr double sampleRate = 44100.0;
        constexpr int blockSize = 256;
        constexpr double durationInSeconds = 0.5;

        auto& engine = *Engine::getEngines()[0];
        auto& pm = engine.getPluginManager();
        auto prevCallback = pm.createPluginInstance;

        SidechainTestPlugin testProc;
        SidechainTestPlugin* createdInstance = nullptr;

        pm.createPluginInstance =
            [&] (const juce::PluginDescription& d, double, int, juce::String&)
            -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.name != "SidechainTestPlugin")
                    return nullptr;

                auto instance = std::make_unique<SidechainTestPlugin>();
                createdInstance = instance.get();

                return instance;
            };

        auto pluginDesc = testProc.getPluginDescription();
        pm.knownPluginList.addType (pluginDesc);

        auto edit = test_utilities::createTestEdit (engine, 2);
        auto pluginTrack = getAudioTracks (*edit)[0];
        auto sidechainSourceTrack = getAudioTracks (*edit)[1];

        // A track's channel count comes from its clips, so a mono clip makes the track
        // node mono and forces the conversion this test is about
        auto monoFile = graph::test_utilities::getSinFile<juce::WavAudioFormat> (sampleRate, durationInSeconds, 1, 220.0f);
        insertWaveClip (*pluginTrack, {}, monoFile->getFile(),
                        { .time = { 0_tp, TimePosition::fromSeconds (durationInSeconds) } },
                        DeleteExistingClips::no);
        REQUIRE_EQ (pluginTrack->getChannelConfiguration().getNumChannels(), 1);

        // The sidechain source needs audio of its own: a silent one can't tell a
        // preserved sidechain channel apart from one the conversion dropped
        auto sidechainFile = graph::test_utilities::getSinFile<juce::WavAudioFormat> (sampleRate, durationInSeconds, 2, 440.0f);
        insertWaveClip (*sidechainSourceTrack, {}, sidechainFile->getFile(),
                        { .time = { 0_tp, TimePosition::fromSeconds (durationInSeconds) } },
                        DeleteExistingClips::no);

        auto pluginState = ExternalPlugin::create (engine, pluginDesc);
        auto pluginRef = pluginTrack->pluginList.insertPlugin (pluginState, 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        externalPlugin->initialiseFully();
        REQUIRE (externalPlugin->getAudioPluginInstance() != nullptr);
        REQUIRE (createdInstance != nullptr);

        // setSidechainSourceID on its own leaves the plugin with no wires, which makes
        // createSidechainInputNodeForPlugin bail out. Going through the by-name setter
        // is what the sidechain editor does, and it fills in the default routing
        externalPlugin->setSidechainSourceByName ("2. " + sidechainSourceTrack->getName());
        REQUIRE (externalPlugin->getSidechainSourceID().isValid());
        REQUIRE (externalPlugin->getNumWires() > 0);

        tracktion::graph::PlayHead playHead;
        tracktion::graph::PlayHeadState playHeadState { playHead };
        ProcessState processState { playHeadState, edit->tempoSequence };
        CreateNodeParams params { processState };
        params.sampleRate = sampleRate;
        params.blockSize = blockSize;
        params.forRendering = true;

        auto rootNode = createNodeForEdit (*edit, params);
        REQUIRE (rootNode != nullptr);

        graph::test_utilities::TestSetup ts;
        ts.sampleRate = sampleRate;
        ts.blockSize = blockSize;

        graph::test_utilities::TestProcess<TracktionNodePlayer> testContext (
            std::make_unique<TracktionNodePlayer> (std::move (rootNode), processState,
                                                   sampleRate, blockSize,
                                                   tracktion::graph::getPoolCreatorFunction (tracktion::graph::ThreadPoolStrategy::realTime)),
            ts, 2, durationInSeconds, true);

        testContext.getNodePlayer().setNumThreads (0);
        testContext.setPlayHead (&playHeadState.playHead);
        playHeadState.playHead.playSyncedToRange ({});
        testContext.processAll();

        // The default routing wires the track to plugin channels 0 and 1 and the
        // sidechain source to channel 2
        REQUIRE_EQ (createdInstance->numInputChannelsSeen, 3);

        // The mono track, duplicated across the stereo main bus
        CHECK (createdInstance->inputPeaks[0] > 0.1f);
        CHECK (createdInstance->inputPeaks[1] > 0.1f);

        // The sidechain source. Converting after the sidechain is summed in remaps only
        // the track's own channel onto the main bus and drops this one, so it reads 0
        CHECK (createdInstance->inputPeaks[2] > 0.1f);

        pm.knownPluginList.removeType (pluginDesc);
        pm.createPluginInstance = prevCallback;
    }

    //==============================================================================
    TEST_CASE ("ExternalPlugin: restoring layout with more buses than plugin supports")
    {
        // SidechainTestPlugin has fixed bus count (no addBus support).
        // Simulates a saved edit where the plugin previously had extra buses
        // (e.g. plugin version changed, or format changed between VST3/AU).
        SidechainTestPlugin testProc;

        auto& engine = *Engine::getEngines()[0];
        auto& pm = engine.getPluginManager();
        auto prevCallback = pm.createPluginInstance;

        pm.createPluginInstance =
            [&] (const juce::PluginDescription& d, double, int, juce::String&)
            -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.name == "SidechainTestPlugin")
                    return std::make_unique<SidechainTestPlugin>();

                return nullptr;
            };

        auto pluginDesc = testProc.getPluginDescription();
        pm.knownPluginList.addType (pluginDesc);

        auto edit = test_utilities::createTestEdit (engine);
        auto track = getAudioTracks (*edit)[0];

        auto pluginState = ExternalPlugin::create (engine, pluginDesc);

        // Fabricate a saved layout with 4 input buses — the plugin only has 2.
        // This happens when an edit was saved with a plugin version that supported
        // more buses, or when the plugin format changed.
        juce::ValueTree layoutTree (IDs::LAYOUT);

        juce::ValueTree inputs (IDs::INPUTS);

        for (int i = 0; i < 4; ++i)
            inputs.addChild (createValueTree (IDs::BUS, IDs::index, i, IDs::layout, "stereo"), -1, nullptr);

        juce::ValueTree outputs (IDs::OUTPUTS);

        for (int i = 0; i < 4; ++i)
            outputs.addChild (createValueTree (IDs::BUS, IDs::index, i, IDs::layout, "stereo"), -1, nullptr);

        layoutTree.addChild (inputs, -1, nullptr);
        layoutTree.addChild (outputs, -1, nullptr);

        juce::MemoryBlock mb;
        {
            juce::MemoryOutputStream os (mb, false);
            layoutTree.writeToStream (os);
        }

        pluginState.setProperty (IDs::layout, mb, nullptr);

        // Without the fix, readBusLayout populates targetBuses for bus indices
        // that addBus failed to create, causing a size mismatch in setBusesLayout.
        auto pluginRef = track->pluginList.insertPlugin (pluginState, 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        externalPlugin->initialiseFully();
        CHECK (externalPlugin->getAudioPluginInstance() != nullptr);

        // Plugin should keep its original bus count since addBus isn't supported
        if (auto pi = externalPlugin->getAudioPluginInstance())
        {
            CHECK_EQ (pi->getBusCount (true), 2);
            CHECK_EQ (pi->getBusCount (false), 2);
        }

        pm.knownPluginList.removeType (pluginDesc);
        pm.createPluginInstance = prevCallback;
    }

    TEST_CASE ("ExternalPlugin: restoring layout with fewer buses than plugin default")
    {
        // SidechainTestPlugin defaults to 2 input + 2 output buses.
        // Saved state only lists 1 of each — the plugin can't remove the extras
        // because canRemoveBus returns false by default.
        SidechainTestPlugin testProc;
        CHECK_EQ (testProc.getBusCount (true), 2);
        CHECK_EQ (testProc.getBusCount (false), 2);

        auto& engine = *Engine::getEngines()[0];
        auto& pm = engine.getPluginManager();
        auto prevCallback = pm.createPluginInstance;

        pm.createPluginInstance =
            [&] (const juce::PluginDescription& d, double, int, juce::String&)
            -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.name == "SidechainTestPlugin")
                    return std::make_unique<SidechainTestPlugin>();

                return nullptr;
            };

        auto pluginDesc = testProc.getPluginDescription();
        pm.knownPluginList.addType (pluginDesc);

        auto edit = test_utilities::createTestEdit (engine);
        auto track = getAudioTracks (*edit)[0];

        auto pluginState = ExternalPlugin::create (engine, pluginDesc);

        // Saved layout with only 1 input + 1 output bus (plugin defaults to 2 each)
        juce::ValueTree layoutTree (IDs::LAYOUT);

        juce::ValueTree inputs (IDs::INPUTS);
        inputs.addChild (createValueTree (IDs::BUS, IDs::index, 0, IDs::layout, "stereo"), -1, nullptr);

        juce::ValueTree outputs (IDs::OUTPUTS);
        outputs.addChild (createValueTree (IDs::BUS, IDs::index, 0, IDs::layout, "stereo"), -1, nullptr);

        layoutTree.addChild (inputs, -1, nullptr);
        layoutTree.addChild (outputs, -1, nullptr);

        juce::MemoryBlock mb;
        {
            juce::MemoryOutputStream os (mb, false);
            layoutTree.writeToStream (os);
        }

        pluginState.setProperty (IDs::layout, mb, nullptr);

        // Without the fix, targetBuses has 1 entry but plugin has 2 buses → assertion
        auto pluginRef = track->pluginList.insertPlugin (pluginState, 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        externalPlugin->initialiseFully();
        CHECK (externalPlugin->getAudioPluginInstance() != nullptr);

        pm.knownPluginList.removeType (pluginDesc);
        pm.createPluginInstance = prevCallback;
    }

    TEST_CASE ("ExternalPlugin: an unknown identifier is resolved by the host with the plugin's Edit")
    {
        // A host can resolve a stale identifier against the Edit's own project (e.g. a
        // plugin resource copied along with a project folder), so the lookup has to be
        // handed the Edit the plugin is loading into.
        struct ResolvingBehaviour : public EngineBehaviour
        {
            Edit* editAskedAbout = nullptr;
            juce::String idAskedAbout;

            bool autoInitialiseDeviceManager() override     { return false; }

            std::unique_ptr<juce::PluginDescription> findDescriptionForFileOrIDInEdit (Edit& e, const juce::String& fileOrID) override
            {
                editAskedAbout = &e;
                idAskedAbout = fileOrID;

                auto d = SidechainTestPlugin().getPluginDescription();
                d.fileOrIdentifier = "resolved-in-edit";
                return std::make_unique<juce::PluginDescription> (d);
            }
        };

        auto behaviour = std::make_unique<ResolvingBehaviour>();
        auto* behaviourPtr = behaviour.get();

        // NB: this temporarily becomes Engine::instance; safe here because the engine
        // TestRunner never calls Engine::getInstance() and other tests use getEngines().
        Engine engine { juce::String ("tracktion_externalplugin_resolve_test"), nullptr, std::move (behaviour) };

        engine.getPluginManager().createPluginInstance =
            [] (const juce::PluginDescription& d, double, int, juce::String&) -> std::unique_ptr<juce::AudioPluginInstance>
            {
                if (d.fileOrIdentifier == "resolved-in-edit")
                    return std::make_unique<SidechainTestPlugin>();

                return nullptr;
            };

        juce::PluginDescription staleDesc;
        staleDesc.name = "Stale";
        staleDesc.pluginFormatName = "Test";
        staleDesc.fileOrIdentifier = "stale-id";

        auto edit = test_utilities::createTestEdit (engine);
        auto pluginRef = getAudioTracks (*edit)[0]->pluginList.insertPlugin (ExternalPlugin::create (engine, staleDesc), 0);
        auto externalPlugin = dynamic_cast<ExternalPlugin*> (pluginRef.get());
        REQUIRE (externalPlugin != nullptr);

        externalPlugin->initialiseFully();

        CHECK (behaviourPtr->editAskedAbout == edit.get());
        CHECK (behaviourPtr->idAskedAbout == "stale-id");
        CHECK (externalPlugin->desc.fileOrIdentifier == "resolved-in-edit");
        CHECK (externalPlugin->getAudioPluginInstance() != nullptr);
    }

    TEST_CASE ("ExternalPlugin: replaced parameters are re-used if their ID is unchanged")
    {
        ReplaceableParameterTestContext c;
        REQUIRE (c.instance != nullptr);

        auto a = c.getParam ("a"), b = c.getParam ("b");
        REQUIRE (a != nullptr);
        REQUIRE (b != nullptr);

        a->setParameter (0.25f, juce::sendNotification);
        CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.25f);

        b->getCurve().addPoint (0_tp, 0.5f, 0.0f, nullptr);
        b->getCurve().addPoint (1_tp, 1.0f, 0.0f, nullptr);
        c.plugin->updateStreamIterators();
        CHECK (c.plugin->isActiveParameter (*b));

        c.plugin->state.setProperty (IDs::quickParamName, "a", nullptr);
        CHECK (c.plugin->getQuickControlParameter() == a);

        SUBCASE ("Adding and reordering")
        {
            c.rebuild ({ { "new", 0.7f }, { "b" }, { "a" } });

            CHECK (c.getParam ("a") == a);
            CHECK (c.getParam ("b") == b);
            REQUIRE (c.getParam ("new") != nullptr);
            CHECK_EQ (c.getParam ("new")->getCurrentValue(), 0.7f);

            // The host's value is kept and is used by the new parameter
            CHECK_EQ (a->getCurrentValue(), 0.25f);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.25f);

            // The parameter works in both directions and so does its automation
            a->setParameter (0.4f, juce::sendNotification);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.4f);

            CHECK (c.plugin->isActiveParameter (*b));
            c.plugin->updateParameterStreams (1_tp);
            CHECK_EQ (c.instance->getParam ("b")->getValue(), doctest::Approx (1.0f));

            // The order is the plugin's
            auto flattened = c.plugin->getFlattenedParameterTree();
            REQUIRE_EQ (flattened.size(), 5); // including dry/wet
            CHECK_EQ (flattened[2]->paramID, "new");
            CHECK (flattened[3] == b.get());
            CHECK (flattened[4] == a.get());
        }

        SUBCASE ("Removing and bringing back")
        {
            c.rebuild ({ { "a" } });
            CHECK (c.getParam ("b") == nullptr);
            CHECK (! c.plugin->isActiveParameter (*b));

            // Anything still holding the removed parameter can use it safely
            b->setParameter (0.3f, juce::sendNotification);
            CHECK_EQ (b->getCurrentValue(), 0.3f);

            c.rebuild ({ { "a" }, { "b" } });
            CHECK (c.getParam ("b") == b);
            CHECK (c.plugin->isActiveParameter (*b));
            c.plugin->updateParameterStreams (1_tp);
            CHECK_EQ (c.instance->getParam ("b")->getValue(), doctest::Approx (1.0f));
        }

        SUBCASE ("A failed build keeps the parameters")
        {
            c.rebuild ({ { "a" } });
            c.rebuild ({});
            CHECK (c.getParam ("a") == a);
            CHECK (c.getParam ("b") == nullptr); // i.e. not those from before the last build

            a->setParameter (0.6f, juce::sendNotification);
            c.rebuild ({ { "a" }, { "b" } });
            CHECK (c.getParam ("a") == a);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.6f);
        }

        SUBCASE ("A change of range keeps the real value")
        {
            c.rebuild ({ { "a", 0.0f, 2.0f } });
            CHECK_EQ (a->getCurrentValue(), 0.125f);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.125f);
        }

        SUBCASE ("Loading a state uses the plugin's values")
        {
            c.instance->stateID = 1;
            c.rebuild ({ { "a", 0.9f }, { "b" } });
            CHECK (c.getParam ("a") == a);
            CHECK_EQ (a->getCurrentValue(), 0.9f);

            // But the next rebuild without a new state doesn't
            c.rebuild ({ { "a", 0.1f }, { "b" } });
            CHECK_EQ (a->getCurrentValue(), 0.9f);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.9f);
        }

        SUBCASE ("A change from the plugin's UI just before a rebuild isn't lost")
        {
            c.instance->getParam ("a")->setFromPluginUI (0.8f);
            c.rebuild ({ { "a" }, { "b" } });
            CHECK_EQ (a->getCurrentValue(), 0.8f);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), 0.8f);
        }

        SUBCASE ("Modified parameters keep their base value")
        {
            auto macro = c.plugin->getMacroParameterListForWriting().createMacroParameter();
            a->addModifier (*macro, 0.5f);
            macro->setParameter (1.0f, juce::sendNotification);
            c.plugin->updateParameterStreams (0_tp);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), doctest::Approx (0.75f));

            c.rebuild ({ { "a" }, { "b" } });
            CHECK_EQ (a->getCurrentExplicitValue(), 0.25f);
            CHECK_EQ (c.instance->getParam ("a")->getValue(), doctest::Approx (0.75f));
        }
    }

    TEST_CASE ("ExternalPlugin: automation sent whilst parameters are being replaced isn't lost")
    {
        ReplaceableParameterTestContext c;
        REQUIRE (c.instance != nullptr);

        auto a = c.getParam ("a");
        a->getCurve().addPoint (0_tp, 0.5f, 0.0f, nullptr);
        a->getCurve().addPoint (1_tp, 1.0f, 0.0f, nullptr);
        c.plugin->updateStreamIterators();

        c.instance->rebuild ({ { "a" }, { "b" } });
        c.plugin->updateParameterStreams (1_tp); // Still has the old parameter and is suspended

        c.plugin->forceFullReinitialise();
        c.instance->finishRebuild();
        CHECK_EQ (c.instance->getParam ("a")->getValue(), doctest::Approx (1.0f));
    }

    TEST_CASE ("ExternalPlugin: a rebuild can't replace anything the audio thread is using")
    {
        ReplaceableParameterTestContext c;
        REQUIRE (c.instance != nullptr);

        auto a = c.getParam ("a");
        a->getCurve().addPoint (0_tp, 0.0f, 0.0f, nullptr);
        a->getCurve().addPoint (1_tp, 1.0f, 0.0f, nullptr);
        c.plugin->updateStreamIterators();

        c.plugin->baseClassInitialise ({ 0_tp, 44100.0, 256 });

        std::atomic<bool> shouldStop { false };
        std::atomic<int> numBlocks { 0 };

        std::thread audioThread ([&]
        {
            juce::AudioBuffer<float> buffer (3, 256);
            MidiMessageArray midi;

            while (! shouldStop)
            {
                // Alternate the time so there's always a new value to send
                c.plugin->updateParameterStreams (numBlocks % 2 == 0 ? 0_tp : 1_tp);
                c.plugin->applyToBuffer (PluginRenderContext (&buffer, 0, 256,
                                                              &midi, 0.0, {}, true, false, false, true));
                ++numBlocks;
            }
        });

        // N.B. This doesn't use a playback context so isn't stopped by the rebuild
        for (int i = 0; i < 500; ++i)
        {
            const auto blockToWaitFor = numBlocks + 2;

            while (numBlocks < blockToWaitFor)
                std::this_thread::yield();

            c.rebuild (i % 2 == 0 ? std::vector<ReplaceableParameterTestPlugin::Spec> { { "a" }, { "b" }, { "c" } }
                                  : std::vector<ReplaceableParameterTestPlugin::Spec> { { "a" }, { "b" } });
        }

        shouldStop = true;
        audioThread.join();

        CHECK_EQ (c.instance->numMisuses, 0);
        CHECK_GT (c.instance->numValuesFromAudioThread, 0);
        CHECK (c.getParam ("a") == a);
        c.plugin->baseClassDeinitialise();
    }
}

#endif // ENGINE_UNIT_TESTS_EXTERNALPLUGIN

} // namespace tracktion::inline engine

#endif // TRACKTION_UNIT_TESTS
