/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

ModifierManager::BuiltInType::BuiltInType (const juce::Identifier& t) : type (t) {}
ModifierManager::BuiltInType::~BuiltInType() {}

//==============================================================================
ModifierManager::ModifierManager() {}
ModifierManager::~ModifierManager() {}

void ModifierManager::initialise()
{
    createBuiltInType<LFOModifier> (IDs::LFO);
    createBuiltInType<BreakpointOscillatorModifier> (IDs::BREAKPOINTOSCILLATOR);
    createBuiltInType<StepModifier> (IDs::STEP);
    createBuiltInType<EnvelopeFollowerModifier> (IDs::ENVELOPEFOLLOWER);
    createBuiltInType<RandomModifier> (IDs::RANDOM);
    createBuiltInType<MIDITrackerModifier> (IDs::MIDITRACKER);
}

void ModifierManager::registerBuiltInType (std::unique_ptr<BuiltInType> t)
{
    if (isModifierType (t->type))
        return;

    builtInTypes.add (t.release());
}

bool ModifierManager::isModifierType (const juce::Identifier& type) const
{
    for (auto builtIn : builtInTypes)
        if (builtIn->type == type)
            return true;

    return false;
}

Modifier::Ptr ModifierManager::createModifier (Edit& edit, const juce::ValueTree& v) const
{
    for (auto builtIn : builtInTypes)
    {
        if (builtIn->type != v.getType())
            continue;

        auto m = builtIn->create (edit, v);

        // A parameter's assignment to a Modifier is stored with the type of the
        // Modifier's state, so a Modifier has to use the state it was created for
        if (m == nullptr || m->state != v)
        {
            jassertfalse;
            return {};
        }

        return m;
    }

    return {};
}

} // namespace tracktion::inline engine
