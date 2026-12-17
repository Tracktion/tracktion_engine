/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

// Defined in ExternalPlugin.cpp
extern void cleanUpDanglingPlugins();
extern void waitForPluginDeletion (std::function<void()> onComplete);

static Engine* instance = nullptr;
static juce::Array<Engine*> engines;

Engine::Engine (std::unique_ptr<PropertyStorage> ps, std::unique_ptr<UIBehaviour> ub, std::unique_ptr<EngineBehaviour> eb)
{
    instance = this;
    engines.add (this);

    jassert (ps != nullptr);
    propertyStorage = std::move (ps);

    if (ub == nullptr)
        uiBehaviour = std::make_unique<UIBehaviour>();
    else
        uiBehaviour = std::move (ub);

    if (! eb)
        engineBehaviour = std::make_unique<EngineBehaviour>();
    else
        engineBehaviour = std::move (eb);

    initialise();
}

Engine::Engine (juce::String applicationName, std::unique_ptr<UIBehaviour> ub, std::unique_ptr<EngineBehaviour> eb)
    : Engine (std::make_unique<PropertyStorage> (applicationName), std::move (ub), std::move (eb))
{
}

Engine::Engine (juce::String applicationName)  : Engine (applicationName, nullptr, nullptr)
{
}

void Engine::initialise()
{
    Selectable::initialise();
    AudioScratchBuffer::initialise();

    projectManager             = std::make_unique<ProjectManager> (*this);
    activeEdits                = std::unique_ptr<ActiveEdits> (new ActiveEdits());
    temporaryFileManager       = std::make_unique<TemporaryFileManager> (*this);
    recordingThumbnailManager  = std::make_unique<RecordingThumbnailManager> (*this);
    waveInputRecordingThread   = std::make_unique<WaveInputRecordingThread> (*this);
    editDeleter                = std::unique_ptr<EditDeleter> (new EditDeleter());
    audioFileFormatManager     = std::make_unique<AudioFileFormatManager>();
    midiLearnState             = std::make_unique<MidiLearnState> (*this);
    renderManager              = std::make_unique<RenderManager> (*this);
    audioFileManager           = std::make_unique<AudioFileManager> (*this);
    deviceManager              = std::unique_ptr<DeviceManager> (new DeviceManager (*this));
    midiProgramManager         = std::make_unique<MidiProgramManager> (*this);
    externalControllerManager  = std::unique_ptr<ExternalControllerManager> (new ExternalControllerManager (*this));
    backgroundJobManager       = std::make_unique<BackgroundJobManager>();
    pluginManager              = std::make_unique<PluginManager> (*this);
    modifierManager            = std::make_unique<ModifierManager>();

    if (engineBehaviour->autoInitialiseDeviceManager())
    {
        deviceManager->initialise (getEngineBehaviour().shouldOpenAudioInputByDefault()
                                        ? DeviceManager::defaultNumChannelsToOpen : 0,
                                   DeviceManager::defaultNumChannelsToOpen);
    }

    pluginManager->initialise();
    modifierManager->initialise();
    getProjectManager().initialise();

    externalControllerManager->initialise();
}

void Engine::prepareForShutdown (std::function<void()> onReadyToDestroy)
{
    editDeleter.reset();

    getProjectManager().saveList();
    getExternalControllerManager().shutdown();
    getDeviceManager().closeDevices();
    getBackgroundJobs().stopAndDeleteAllRunningJobs();
    temporaryFileManager->cleanUp();
    getRenderManager().cleanUp();

    waitForPluginDeletion (std::move (onReadyToDestroy));
}

Engine::~Engine()
{
    // If prepareForShutdown wasn't called, do synchronous cleanup
    if (editDeleter)
    {
        editDeleter.reset();

        getProjectManager().saveList();
        getExternalControllerManager().shutdown();
        getDeviceManager().closeDevices();
        getBackgroundJobs().stopAndDeleteAllRunningJobs();
        temporaryFileManager->cleanUp();
        getRenderManager().cleanUp();
    }

    backgroundJobManager.reset();
    deviceManager.reset();
    midiProgramManager.reset();

    // Any queued plugin instance deletions must complete before ARA is uninitialised
    // and its modules are released - some of those instances may be ARA-bound
    cleanUpDanglingPlugins();
    ARAFileReader::cleanUpOnShutdown();
    pluginManager.reset();
    modifierManager.reset();

    temporaryFileManager.reset();
    projectManager.reset();

    renderManager.reset();
    externalControllerManager.reset();
    propertyStorage.reset();
    uiBehaviour.reset();
    engineBehaviour.reset();
    audioFileManager.reset();
    midiLearnState.reset();
    audioFileFormatManager.reset();
    backToArrangerUpdateTimer.reset();
    bufferedAudioFileManager.reset();

    instance = nullptr;
    engines.removeFirstMatchingValue (this);
}

juce::String Engine::getVersion()
{
    return "Tracktion Engine v3.1.0";
}

juce::Array<Engine*> Engine::getEngines()
{
    return engines;
}

#if TRACKTION_ENABLE_SINGLETONS
Engine& Engine::getInstance()
{
    jassert (instance != nullptr);
    return *instance;
}
#endif

ProjectManager& Engine::getProjectManager() const
{
    jassert (projectManager != nullptr);
    return *projectManager;
}

AudioFileFormatManager& Engine::getAudioFileFormatManager() const
{
    jassert (audioFileFormatManager != nullptr);
    return *audioFileFormatManager;
}

DeviceManager& Engine::getDeviceManager() const
{
    jassert (deviceManager != nullptr);
    return *deviceManager;
}

MidiProgramManager& Engine::getMidiProgramManager() const
{
    jassert (midiProgramManager);
    return *midiProgramManager;
}

ExternalControllerManager& Engine::getExternalControllerManager() const
{
    jassert (externalControllerManager != nullptr);
    return *externalControllerManager;
}

RenderManager& Engine::getRenderManager() const
{
    jassert (renderManager != nullptr);
    return *renderManager;
}

BackgroundJobManager& Engine::getBackgroundJobs() const
{
    jassert (backgroundJobManager != nullptr);
    return *backgroundJobManager;
}

PropertyStorage& Engine::getPropertyStorage() const
{
    jassert (propertyStorage != nullptr);
    return *propertyStorage;
}

UIBehaviour& Engine::getUIBehaviour() const
{
    jassert (uiBehaviour != nullptr);
    return *uiBehaviour;
}

EngineBehaviour& Engine::getEngineBehaviour() const
{
    jassert (engineBehaviour != nullptr);
    return *engineBehaviour;
}

AudioFileManager& Engine::getAudioFileManager() const
{
    jassert (audioFileManager != nullptr);
    return *audioFileManager;
}

MidiLearnState& Engine::getMidiLearnState() const
{
    jassert (midiLearnState != nullptr);
    return *midiLearnState;
}

PluginManager& Engine::getPluginManager() const
{
    jassert (pluginManager != nullptr);
    return *pluginManager;
}

ModifierManager& Engine::getModifierManager() const
{
    jassert (modifierManager != nullptr);
    return *modifierManager;
}

EditDeleter& Engine::getEditDeleter() const
{
    jassert (editDeleter != nullptr);
    return *editDeleter;
}

TemporaryFileManager& Engine::getTemporaryFileManager() const
{
    jassert (temporaryFileManager != nullptr);
    return *temporaryFileManager;
}

RecordingThumbnailManager& Engine::getRecordingThumbnailManager() const
{
    jassert (recordingThumbnailManager != nullptr);
    return *recordingThumbnailManager;
}

WaveInputRecordingThread& Engine::getWaveInputRecordingThread() const
{
    jassert (waveInputRecordingThread != nullptr);
    return *waveInputRecordingThread;
}

ActiveEdits& Engine::getActiveEdits() const noexcept
{
    jassert (activeEdits != nullptr);
    return *activeEdits;
}

GrooveTemplateManager& Engine::getGrooveTemplateManager()
{
    if (! grooveTemplateManager)
        grooveTemplateManager = std::make_unique<GrooveTemplateManager> (*this);

    return *grooveTemplateManager;
}

CompFactory& Engine::getCompFactory() const
{
    if (! compFactory)
        compFactory = std::make_unique<CompFactory>();

    return *compFactory;
}

WarpTimeFactory& Engine::getWarpTimeFactory() const
{
    if (! warpTimeFactory)
        warpTimeFactory = std::make_unique<WarpTimeFactory>();

    return *warpTimeFactory;
}

SharedTimer& Engine::getBackToArrangerUpdateTimer() const
{
    if (! backToArrangerUpdateTimer)
        backToArrangerUpdateTimer = std::make_unique<SharedTimer> (HertzTag_t, 10);

    return *backToArrangerUpdateTimer;
}

BufferedAudioFileManager& Engine::getBufferedAudioFileManager()
{
    if (! bufferedAudioFileManager)
        bufferedAudioFileManager = std::make_unique<BufferedAudioFileManager> (*this);

    return *bufferedAudioFileManager;
}

bool EngineBehaviour::shouldLoadPlugin (ExternalPlugin& p)
{
    return p.edit.shouldLoadPlugins();
}

} // namespace tracktion::inline engine
