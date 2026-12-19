/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

/** A parameter of a plugin that can replace its parameters while it's loaded, e.g. a
    Cmajor patch, which creates a new set of them each time it's rebuilt.

    These are held by the ExternalAutomatableParameter that uses them, rather than being
    found by index in the instance, so one that has been replaced is inert but never dangles.
*/
struct ReplaceableParameter  : public juce::HostedAudioProcessorParameter
{
    using Ptr = std::shared_ptr<ReplaceableParameter>;

    /** Converts a normalised value of the parameter this is replacing to one of this
        parameter. Implement this if the range can differ between the two.
    */
    virtual float convertValueFrom (const ReplaceableParameter& /*previous*/, float normalisedValue) const     { return normalisedValue; }

    /** Called on the message thread when the plugin's UI starts or ends a gesture.
        N.B. juce's gesture methods can't be used as these aren't owned by a processor.
    */
    std::function<void (bool isStarting)> gestureChanged;
};

/** The automatable parameters of a plugin which uses ReplaceableParameters. */
struct ReplaceableParameterList
{
    std::vector<ReplaceableParameter::Ptr> parameters;

    /** False if the plugin is still loading or failed to, so its values aren't final. */
    bool isComplete = false;

    /** Identifies the last state given to the plugin with setStateInformation().
        If this changes, the plugin's values replace the host's, otherwise the host's are kept.
    */
    uint64_t stateID = 0;
};

/** Implemented by an AudioPluginInstance which uses ReplaceableParameters. */
struct ReplaceableParameterSource
{
    virtual ~ReplaceableParameterSource() = default;

    /** Returns the plugin's automatable parameters.
        This must re-use the objects in the current list that are still in use and, if the plugin
        has no parameters to show at the moment (e.g. it failed to load), return the current list.
    */
    virtual ReplaceableParameterList getReplaceableParameters (const std::vector<ReplaceableParameter::Ptr>& current) = 0;
};

/** As above but for a Cmajor patch. Returns a nullopt if the instance isn't one. */
std::optional<ReplaceableParameterList> getCmajorPatchParameters (juce::AudioPluginInstance&,
                                                                  const std::vector<ReplaceableParameter::Ptr>& current);

//==============================================================================
class ExternalAutomatableParameter   : public AutomatableParameter,
                                       private juce::AudioProcessorParameter::Listener,
                                       private juce::AsyncUpdater
{
public:
    ExternalAutomatableParameter (const juce::String& parameterID,
                                  const juce::String& name,
                                  ExternalPlugin& owner, int parameterIndex_,
                                  juce::Range<float> valueRangeToUse,
                                  ReplaceableParameter::Ptr replaceableParameter_ = {})
        : AutomatableParameter (parameterID, name, owner, valueRangeToUse),
          parameterIndex (parameterIndex_),
          isReplaceable (replaceableParameter_ != nullptr),
          replaceableParameter (std::move (replaceableParameter_))
    {
        if (auto vstXML = owner.getVSTXML())
        {
            param = vstXML->getParamForID (parameterIndex, nullptr);

            if (param != nullptr)
            {
                displayName = param->name;

                for (auto group = param->parent; group != nullptr; group = group->parent)
                    displayName = group->name + " >> " + displayName;

                valueType = vstXML->getValueType (param->type);
            }
        }

        registerAsListener();
    }

    ~ExternalAutomatableParameter() override
    {
        CRASH_TRACER
        cancelPendingUpdate();
        unregisterAsListener();
        notifyListenersOfDeletion();
    }

    void registerAsListener()
    {
        if (auto p = getParam())
            p->addListener (this);
        else
            jassertfalse;

        if (replaceableParameter != nullptr)
            replaceableParameter->gestureChanged = [this] (bool isStarting) { gestureChanged (isStarting); };
    }

    void unregisterAsListener()
    {
        if (auto p = getParam())
            p->removeListener (this);

        if (replaceableParameter != nullptr)
            replaceableParameter->gestureChanged = {};
    }

    /** Returns the parameter this uses, if it's from a plugin that can replace them. */
    const ReplaceableParameter::Ptr& getReplaceableParameter() const noexcept
    {
        return replaceableParameter;
    }

    /** Moves this on to the parameter that has replaced the one it was using, so that anything
        holding this (automation, modifiers, MIDI mappings, UI etc.) stays valid.

        If shouldKeepValue is true, the new parameter is given the value this already has,
        otherwise this takes the value of the new parameter.
    */
    void replaceParameter (ReplaceableParameter::Ptr newParameter, int newIndex, bool shouldKeepValue)
    {
        TRACKTION_ASSERT_MESSAGE_THREAD
        jassert (isReplaceable && newParameter != nullptr);

        parameterIndex = newIndex;

        if (newParameter == replaceableParameter)
            return;

        // Collect any change the plugin has made to the old parameter before it's lost
        handleUpdateNowIfNeeded();

        const auto oldValue = getCurrentExplicitValue();
        const auto newValue = newParameter->convertValueFrom (*replaceableParameter, oldValue);

        unregisterAsListener();

        {
            // The audio thread holds this whilst it uses the parameter so once it has been
            // swapped, the old one can't be in use and is safe to delete here
            std::optional<juce::ScopedLock> sl;

            if (auto pi = getPlugin())
                sl.emplace (pi->getCallbackLock());

            std::swap (replaceableParameter, newParameter);
        }

        registerAsListener();

        if (! shouldKeepValue)
        {
            valueChangedByPlugin();
            return;
        }

        if (newValue != oldValue)
            setParameter (newValue, juce::sendNotification);

        replaceableParameter->setValue (getCurrentValue());
    }

    std::optional<float> getDefaultValue() const override
    {
        if (auto p = getParam())
            return p->getDefaultValue();

        return {};
    }

    void parameterChanged (float newValue, bool byAutomation) override
    {
        if (isReplaceable && byAutomation)
        {
            auto pi = getPlugin();

            if (pi == nullptr)
                return;

            // The plugin suspends processing whilst it replaces its parameters, which takes this
            // lock, so holding it stops the parameter being replaced or deleted during this call
            const juce::ScopedLock sl (pi->getCallbackLock());

            if (pi->isSuspended())
            {
                valueNeedsSending = true;
                triggerAsyncUpdate();
            }
            else
            {
                sendValueToPlugin (newValue, byAutomation);
            }

            return;
        }

        sendValueToPlugin (newValue, byAutomation);
    }

    void sendValueToPlugin (float newValue, bool byAutomation)
    {
        if (auto p = getParam())
        {
            if (p->getValue() != newValue)
            {
                if (! byAutomation)
                    markAsChanged();

                p->setValue (newValue);
            }
        }
    }

    juce::String valueToString (float value) override
    {
        if (auto p = getParam())
            return p->getText (value, 16);

        return juce::String (value, 2);
    }

    float stringToValue (const juce::String& str) override
    {
        if (auto p = getParam())
            return p->getValueForText (str);

        return dbStringToDb (str);
    }

    juce::String getCurrentValueAsString() override
    {
        if (auto p = getParam())
            return p->getCurrentValueAsText();

        return {};
    }

    juce::String getLabel() override
    {
        if (auto p = getParam())
            return p->getLabel();

        return {};
    }

    void valueChangedByPlugin()
    {
        if (auto p = getParam())
            setParameter (p->getValue(), juce::sendNotification);
    }

    juce::String getParameterName() const override
    {
        if (displayName.isNotEmpty())
            return displayName;

        if (auto p = getParam())
        {
            auto name = p->getName (1024);
            if (name.isNotEmpty())
                return name;
        }

        return TRANS("Unnamed") + " " + juce::String (parameterIndex + 1);
    }

    int getParameterIndex() const noexcept
    {
        return parameterIndex;
    }

    juce::String getParameterShortName (int suggestedLength) const override
    {
        if (auto p = getParam())
            return p->getName (suggestedLength);

        return {};
    }

    void setDisplayName (const juce::String& str)
    {
        displayName = str;
    }

    bool isDiscrete() const override
    {
        return param != nullptr
                && (param->numberOfStates >= 2 || param->type == "switch");
    }

    int getNumberOfStates() const override
    {
        if (isDiscrete())
            return (param->numberOfStates >= 2) ? param->numberOfStates : 2;

        return 0;
    }

    float getValueForState (int state) const override
    {
        jassert (state >= 0 && state < getNumberOfStates());

        if (valueType != nullptr && valueType->entries.size() > 0)
            if (const VSTXML::Entry* e = valueType->entries[state])
                return (e->range.high + e->range.low) / 2.0f;

        return juce::jlimit (0.0f, 1.0f, 1.0f / float (getNumberOfStates() - 1) * float (state));
    }

    juce::String getLabelForValue (float val) const override
    {
        if (param != nullptr && param->type == "switch")
            return (val >= 0.0f && val < 0.5f) ? TRANS("Off")
                                               : TRANS("On");

        if (valueType != nullptr)
        {
            for (const auto& v : valueType->entries)
                if (v->range.contains (val))
                    return v->name;
        }

        return {};
    }

    juce::StringArray getAllLabels() const override
    {
        juce::StringArray labels;

        if (param->type == "switch")
        {
            labels.add (TRANS("Off"));
            labels.add (TRANS("On"));
        }
        else if (valueType && valueType->entries.size() > 0)
        {
            for (int i = 0; i < valueType->entries.size(); ++i)
                labels.add (valueType->entries[i]->name);

            labels.removeEmptyStrings();
        }

        return labels;
    }

    float snapToState (float val) const override
    {
        if (isDiscrete())
        {
            if (valueType != nullptr)
            {
                for (const auto& v : valueType->entries)
                    if (v->range.contains (val))
                        return (v->range.high + v->range.low) / 2;
            }

            int state = juce::jlimit (0, getNumberOfStates() - 1,
                                      (int) (val * float (getNumberOfStates())));
            return getValueForState (state);
        }

        return val;
    }

    bool hasLabels() const override
    {
        return (param != nullptr && param->type == "switch")
                 || (valueType != nullptr && valueType->entries.size() > 0
                      && valueType->entries[0]->name.isNotEmpty());
    }

    int getStateForValue (float val) const override
    {
        if (isDiscrete())
        {
            if (valueType != nullptr)
            {
                for (int i = 0; i < valueType->entries.size(); ++i)
                    if (valueType->entries.getUnchecked (i)->range.contains (val))
                        return i;
            }

            return juce::roundToInt (std::floor (val * float (getNumberOfStates())));
        }

        return 0;
    }

private:
    int parameterIndex;
    juce::String displayName;

    const bool isReplaceable;
    ReplaceableParameter::Ptr replaceableParameter;
    std::atomic<bool> valueNeedsSending { false };

    const VSTXML::Param* param = nullptr;
    const VSTXML::ValueType* valueType = nullptr;

    juce::AudioPluginInstance* getPlugin() const noexcept
    {
        jassert (plugin != nullptr);
        return static_cast<ExternalPlugin&> (*plugin).getAudioPluginInstance();
    }

    juce::AudioProcessorParameter* getParam() const noexcept
    {
        if (isReplaceable)
            return replaceableParameter.get();

        if (auto pi = getPlugin())
            return pi->getParameters()[parameterIndex];

        return {};
    }

    void markAsChanged() const noexcept
    {
        getEdit().pluginChanged (*plugin);
    }

    void parameterValueChanged (int index, float /*newValue*/) override
    {
        // N.B. Replaceable parameters aren't owned by a processor so don't have an index
        if (isReplaceable || parameterIndex == index)
            triggerAsyncUpdate();
        else
            jassertfalse;
    }

    void parameterGestureChanged (int index, bool gestureIsStarting) override
    {
        if (! juce::MessageManager::existsAndIsCurrentThread())
            return;

        if (parameterIndex == index)
            gestureChanged (gestureIsStarting);
        else
            jassertfalse;
    }

    void gestureChanged (bool gestureIsStarting)
    {
        if (gestureIsStarting)
        {
            parameterChangeGestureBegin();
        }
        else
        {
            parameterChangeGestureEnd();
            markAsChanged();
        }
    }

    void handleAsyncUpdate() override
    {
        if (valueNeedsSending.exchange (false))
            if (auto p = getParam())
                p->setValue (getCurrentValue());

        // The instance doesn't know about these so can't tell the Edit they've changed
        if (isReplaceable && ! automatableEditElement.edit.isLoading())
            markAsChanged();

        // Some plugins send spurious parameter value changes (e.g. when their UI is opened)
        // which can reset modifier base values so disable these from coming through if there
        // are active modifiers etc.
        // It would be nice to be able to rely on the begin/end gestures to figure out if the user
        // is actively changing the parameter but as this isn't mandated by the plguin APIs, we can't
        // do this and we just have to disable control from the plugin UI when there are active Modifiers
        if (automatableEditElement.edit.isLoading() || hasActiveModifierAssignments())
            return;

        valueChangedByPlugin();
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ExternalAutomatableParameter)
};

} // namespace tracktion::inline engine
