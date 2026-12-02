/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

//==============================================================================
juce::String getCmajorPatchPluginFormatName()
{
    return "Cmajor";
}

bool isCmajorPatchPluginFormat (const juce::String& formatName)
{
    return formatName == getCmajorPatchPluginFormatName();
}

bool isCmajorPatchPluginFormat (const juce::PluginDescription& pd)
{
    return isCmajorPatchPluginFormat (pd.pluginFormatName);
}

//==============================================================================
#if TRACKTION_ENABLE_CMAJOR

} // namespace tracktion::inline engine

// N.B. cmajor's cmaj_JUCEPlugin.h guards on JUCE_MAJOR_VERSION == 8, so on JUCE 9 it
// falls back to the deprecated Font constructors. The vendored repo can't be patched,
// so the deprecation warning is suppressed for this header only.
JUCE_BEGIN_IGNORE_DEPRECATION_WARNINGS
#include "cmajor/helpers/cmaj_JUCEPluginFormat.h"
JUCE_END_IGNORE_DEPRECATION_WARNINGS
#include "cmajor/helpers/cmaj_FileBasedCacheDatabase.h"

namespace tracktion::inline engine {

std::string getCmajorVersion() { return cmaj::Library::getVersion(); }

cmaj::CacheDatabaseInterface::Ptr createCompilerCache (tracktion::Engine& engine)
{
    auto cacheFolder = engine.getTemporaryFileManager().getTempDirectory().getChildFile ("cmajor_patch_cache");

    if (cacheFolder.createDirectory())
        return choc::com::create<cmaj::FileBasedCacheDatabase> (cacheFolder.getFullPathName().toStdString(), 100u);

    return {};
}

//==============================================================================
/** Uses one of a patch's own parameters, rather than the hosted ones created by
    SinglePatchJITPlugin, as those can't be added to when the patch is rebuilt.

    N.B. The patch parameter only has a weak reference to the renderer it's for, so using
    one that has been replaced is safe but does nothing.
*/
class CmajorPatchParameter  : public ReplaceableParameter
{
public:
    CmajorPatchParameter (cmaj::PatchParameterPtr p)
        : patchParam (std::move (p))
    {
        // N.B. There's only one of each callback so this takes them from the hosted parameter
        patchParam->valueChanged = [this] (float v)     { sendValueChangedMessageToListeners (patchParam->properties.convertTo0to1 (v)); };
        patchParam->gestureStart = [this]               { sendGestureChange (true); };
        patchParam->gestureEnd   = [this]               { sendGestureChange (false); };
    }

    ~CmajorPatchParameter() override
    {
        patchParam->valueChanged = {};
        patchParam->gestureStart = {};
        patchParam->gestureEnd = {};
    }

    float convertValueFrom (const ReplaceableParameter& previous, float normalisedValue) const override
    {
        auto& newProps = patchParam->properties;
        auto& oldProps = static_cast<const CmajorPatchParameter&> (previous).patchParam->properties;

        if (newProps.minValue == oldProps.minValue && newProps.maxValue == oldProps.maxValue)
            return normalisedValue;

        return newProps.convertTo0to1 (oldProps.convertFrom0to1 (normalisedValue));
    }

    juce::String getParameterID() const override                { return juce::String (patchParam->properties.endpointID); }
    juce::String getName (int maxLength) const override         { return juce::String (patchParam->properties.name).substring (0, maxLength); }
    juce::String getLabel() const override                      { return juce::String (patchParam->properties.unit); }
    bool isDiscrete() const override                            { return patchParam->properties.discrete; }
    bool isBoolean() const override                             { return patchParam->properties.boolean; }
    float getDefaultValue() const override                      { return patchParam->properties.convertTo0to1 (patchParam->properties.defaultValue); }
    float getValue() const override                             { return patchParam->properties.convertTo0to1 (patchParam->currentValue); }
    void setValue (float newValue) override                     { patchParam->setValue (patchParam->properties.convertFrom0to1 (newValue), false, -1, 0); }

    juce::String getText (float value, int maxLength) const override
    {
        juce::String text (patchParam->properties.getValueAsString (patchParam->properties.convertFrom0to1 (value)));
        return maxLength > 0 ? text.substring (0, maxLength) : text;
    }

    float getValueForText (const juce::String& text) const override
    {
        auto value = patchParam->properties.getStringAsValue (text.toStdString());
        return patchParam->properties.convertTo0to1 (value.value_or (patchParam->properties.defaultValue));
    }

    int getNumSteps() const override
    {
        if (auto numOptions = patchParam->properties.getNumDiscreteOptions())
            return static_cast<int> (numOptions);

        return juce::AudioProcessor::getDefaultNumParameterSteps();
    }

    const cmaj::PatchParameterPtr patchParam;

private:
    void sendGestureChange (bool isStarting)
    {
        if (gestureChanged)
            gestureChanged (isStarting);
    }
};

/** Returns the hash of the last state a patch plugin was given. */
static uint64_t getLastLoadedStateHash (const cmaj::plugin::SinglePatchJITPlugin& plugin)
{
    struct Accessor  : public cmaj::plugin::SinglePatchJITPlugin
    {
        static uint64_t get (const cmaj::plugin::SinglePatchJITPlugin& p)   { return p.*(&Accessor::lastLoadedStateHash); }
    };

    return Accessor::get (plugin);
}

std::optional<ReplaceableParameterList> getCmajorPatchParameters (juce::AudioPluginInstance& pi,
                                                                  const std::vector<ReplaceableParameter::Ptr>& current)
{
    auto plugin = dynamic_cast<cmaj::plugin::SinglePatchJITPlugin*> (&pi);

    if (plugin == nullptr)
        return {};

    ReplaceableParameterList list;
    list.isComplete = plugin->patch->isPlayable();
    list.stateID = getLastLoadedStateHash (*plugin);

    for (auto& patchParam : plugin->patch->getParameterList())
    {
        if (! patchParam->properties.automatable)
            continue;

        auto existing = std::find_if (current.begin(), current.end(),
                                      [&] (auto& p) { return static_cast<CmajorPatchParameter&> (*p).patchParam == patchParam; });

        list.parameters.push_back (existing != current.end() ? *existing
                                                             : std::make_shared<CmajorPatchParameter> (patchParam));
    }

    // A patch that has failed to build has no parameters but they'll be back when it's fixed
    if (list.parameters.empty() && ! list.isComplete)
        list.parameters = current;

    return list;
}

//==============================================================================
std::unique_ptr<juce::AudioPluginFormat> createCmajorPatchPluginFormat (tracktion::Engine& engine)
{
    TRACKTION_LOG ("Cmajor plugin format enabled");

    jassert (getCmajorPatchPluginFormatName() == cmaj::plugin::JUCEPluginFormat::pluginFormatName);

    auto onPatchChange = [&engine] (cmaj::plugin::SinglePatchJITPlugin& plugin)
    {
        // This is also called with nothing loaded, just before a new build is swapped in
        if (! plugin.patch->isLoaded())
            return;

        for (auto& edit : engine.getActiveEdits().getEdits())
        {
            if (auto p = edit->getPluginCache().getPluginFor (plugin))
            {
                if (! p->isInitialising())
                {
                    if (auto ex = dynamic_cast<ExternalPlugin*> (p.get()))
                    {
                        // N.B. The patch is already suspended whilst it swaps in a new build and
                        // will resume itself once that's ready so it must be left as it was found
                        const bool wasSuspended = plugin.isSuspended();
                        plugin.suspendProcessing (true);
                        plugin.fillInPluginDescription (ex->desc);
                        ex->forceFullReinitialise();
                        plugin.suspendProcessing (wasSuspended);
                    }
                    else
                    {
                        jassertfalse;
                    }
                }

                return;
            }
        }
    };

    return std::make_unique<cmaj::plugin::JUCEPluginFormat> (createCompilerCache (engine),
                                                             std::move (onPatchChange),
                                                             engine.getPropertyStorage().getApplicationVersion().toStdString());
}

juce::String getCmajorPatchCompileError (Plugin& p)
{
    if (auto ex = dynamic_cast<ExternalPlugin*> (&p))
        if (auto plugin = dynamic_cast<cmaj::plugin::SinglePatchJITPlugin*> (ex->getAudioPluginInstance()))
            if (plugin->isStatusMessageError)
                return plugin->statusMessage;

    return {};
}

#else

//==============================================================================
std::string getCmajorVersion() { return {}; }
juce::String getCmajorPatchCompileError (Plugin&) { return {}; }
std::optional<ReplaceableParameterList> getCmajorPatchParameters (juce::AudioPluginInstance&, const std::vector<ReplaceableParameter::Ptr>&) { return {}; }
std::unique_ptr<juce::AudioPluginFormat> createCmajorPatchPluginFormat (tracktion::Engine&)  { return {}; }

#endif

} // namespace tracktion::inline engine
